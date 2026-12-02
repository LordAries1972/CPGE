// ---------------------------------------------------------------------------------------------------------------
// METALModels.cpp  —  Metal per-model GPU resources (the side table)
// ---------------------------------------------------------------------------------------------------------------
// Metal does NOT touch ModelInfo's per-renderer GPU members (no VkBuffer /
// GLuint arms on a Metal build) and does NOT modify Models.cpp /
// SceneManager.cpp: instead every loaded scene model gets one
// MetalModelBuffers entry in MetalRenderer::m_metalModelBuffers, keyed by
// the Model* (scene_models[] slots are fixed for the process lifetime, so
// the keys never dangle).  The entry is built lazily on first draw
// (EnsureMetalModelBuffers), validated every draw against the live CPU
// vertex / index pointer + size (a reload re-uploads), and pruned when the
// model is no longer loaded (PruneMetalModelBuffers, called periodically
// from RenderFrame).
//
// Textures: the Material's shared_ptr<Texture> objects are renderer
// handles (Texture::LoadFromFile has no Metal arm — it returns false), so
// the pixels are loaded from the Material's *Path strings with stb_image
// (UploadTexturePixels) and uploaded into MTL::Texture* slots.  The ORM
// slot follows the Vulkan convention: it is the metallic map's texture
// (the shader reads metallic / roughness from its channels), falling back
// to the 1x1 default ORM when no metallic map is authored.
//
// stb_image: STB_IMAGE_IMPLEMENTATION is defined in THIS file only — the
// Metal build does not compile OpenGLModels.cpp (where the implementation
// normally lives), and macos-metal-render.cpp / ios-metal-render.cpp
// include stb_image.h WITHOUT the implementation, so there is exactly one
// definition in the Metal link.  Do NOT add a second one.
// ---------------------------------------------------------------------------------------------------------------
#include "Includes.h"

#if defined(__USE_METAL__)

#include "METALRenderer.h"
#include "Models.h"
#include "Debug.h"
#include "Configuration.h"
#include "AppleApp.h"
#include "Metal/Metal.hpp"
#include <MetalFX/MetalFX.hpp>

#include <algorithm>
#include <cstring>
#include <filesystem>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

// ---------------------------------------------------------------------------------------------------------------
// MetalResolveTexturePath — finds a material map file on disk.
// Order: (1) the path as given, when absolute and readable; (2) under
// AssetsDir (the importer's paths are usually relative to Assets/);
// (3) under the app bundle's Resources/Assets (AppleApp bundle path).
// Returns an empty path when nothing resolves (caller falls back to the
// 1x1 default texture for that slot — never fatal).
// ---------------------------------------------------------------------------------------------------------------
static std::filesystem::path MetalResolveTexturePath(const std::string& path)
{
    if (path.empty()) return {};
    std::filesystem::path p(path);
    std::error_code ec;
    if (p.is_absolute() && std::filesystem::exists(p, ec)) return p;
    std::filesystem::path underAssets = AssetsDir / p;
    if (std::filesystem::exists(underAssets, ec)) return underAssets;
    std::filesystem::path bundlePath = AppleApp::GetBundleResourcePath() / "Assets" / p;
    if (std::filesystem::exists(bundlePath, ec)) return bundlePath;
    return {};
}

// ---------------------------------------------------------------------------------------------------------------
// MetalLoadImageFile — decodes an image file to RGBA8 with stb_image.
// Returns false when the file cannot be read or decoded (caller logs
// once and falls back to the default texture for that slot).
// ---------------------------------------------------------------------------------------------------------------
static bool MetalLoadImageFile(const std::filesystem::path& path,
                               std::vector<uint8_t>& outPixels, uint32_t& outW, uint32_t& outH)
{
    int w = 0, h = 0, channels = 0;
    uint8_t* pixels = stbi_load(path.string().c_str(), &w, &h, &channels, STBI_rgb_alpha);
    if (!pixels || w <= 0 || h <= 0)
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING,
            L"[MetalModels] stb_image failed for " + std::wstring(path.wstring()) +
            L": " + std::wstring(stbi_failure_reason(), stbi_failure_reason() + std::strlen(stbi_failure_reason())));
        return false;
    }
    outPixels.assign(pixels, pixels + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    stbi_image_free(pixels);
    outW = static_cast<uint32_t>(w);
    outH = static_cast<uint32_t>(h);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// UploadTexturePixels — creates a Shared-storage RGBA8 MTL::Texture* from
// decoded pixels and uploads them with replaceRegion (CPU side, no
// encoder).  No mipmaps in v1 (the 2D/3D samplers are NotMipmapped).
// ---------------------------------------------------------------------------------------------------------------
MetalTexture MetalRenderer::UploadTexturePixels(const uint8_t* pixels, uint32_t width, uint32_t height)
{
    MetalTexture out{};
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device || !pixels || width == 0 || height == 0) return out;

    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(
        MTL::PixelFormatRGBA8Unorm, width, height, false);
    desc->setUsage(MTL::TextureUsageShaderRead);
    desc->setStorageMode(MTL::StorageModeShared);
    MTL::Texture* tex = device->newTexture(desc);
    desc->release();
    if (!tex) return out;

    // 4-arg replaceRegion (region, level, pixels, bytesPerRow): the 5th
    // argument the old call passed was bytesPerImage, which only the
    // 6-arg (sliced) overload takes — a 2D texture has no slices, so it
    // is dropped, not moved.
    tex->replaceRegion(MTL::Region::Make2D(0, 0, width, height), 0, pixels,
                       static_cast<NS::UInteger>(width) * 4);
    out.texture = tex;
    out.width = width;
    out.height = height;
    out.isValid = true;
    return out;
}

// ---------------------------------------------------------------------------------------------------------------
// EnsureMetalModelBuffers — lazy per-model GPU upload (the side table).
// Converts the CPU Vertex array to MetalVertex3D (44 B: pos / normal /
// uv / tangent xyz — the tangent handedness w is dropped in v1; the MSL
// shader rebuilds the bitangent from the normal and tangent only) and
// uploads the vertex + index data into Shared MTL::Buffers, plus a 96 B
// per-model material staging buffer (written every frame by
// DrawModelsMetal).  The per-frame fd.uniformBuffer serves ALL models via
// dynamic offsets, so no per-model uniform buffer is created here.
//
// Validation: the live CPU vertex / index pointer + size are stored; a
// reload (new allocation or new size) re-uploads, and a model whose CPU
// geometry vanished releases its GPU buffers and returns false.
// ---------------------------------------------------------------------------------------------------------------
bool MetalRenderer::EnsureMetalModelBuffers(Model& model)
{
    if (!model.m_isLoaded) { ReleaseMetalModelBuffers(model); return false; }
    if (model.m_modelInfo.vertices.empty() || model.m_modelInfo.indices.empty())
    {
        ReleaseMetalModelBuffers(model);
        return false;
    }

    MetalModelBuffers& mb = m_metalModelBuffers[&model];
    const void* vertPtr = static_cast<const void*>(model.m_modelInfo.vertices.data());
    const size_t vertSize = model.m_modelInfo.vertices.size();
    const void* idxPtr = static_cast<const void*>(model.m_modelInfo.indices.data());
    const size_t idxSize = model.m_modelInfo.indices.size();

    // Still valid — the CPU geometry has not moved or changed size.
    if (mb.uploaded && mb.verticesPtr == vertPtr && mb.verticesSize == vertSize &&
        mb.indicesPtr == idxPtr && mb.indicesSize == idxSize)
        return true;

    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device) return false;

    // Convert to the Metal vertex layout (44 B, VkVertex3D-compatible).
    std::vector<MetalVertex3D> metalVerts;
    metalVerts.reserve(model.m_modelInfo.vertices.size());
    for (const Vertex& v : model.m_modelInfo.vertices)
    {
        MetalVertex3D mv{};
        mv.x = v.position[0]; mv.y = v.position[1]; mv.z = v.position[2];
        mv.nx = v.normal[0];  mv.ny = v.normal[1];  mv.nz = v.normal[2];
        mv.u = v.texCoord[0]; mv.v = v.texCoord[1];
        mv.tx = v.tangent[0]; mv.ty = v.tangent[1]; mv.tz = v.tangent[2];
        metalVerts.push_back(mv);
    }

    const size_t vertBytes = metalVerts.size() * sizeof(MetalVertex3D);
    const size_t idxBytes = model.m_modelInfo.indices.size() * sizeof(uint32_t);
    MTL::Buffer* vb = device->newBuffer(metalVerts.data(), vertBytes, MTL::ResourceStorageModeShared);
    MTL::Buffer* ib = device->newBuffer(model.m_modelInfo.indices.data(), idxBytes, MTL::ResourceStorageModeShared);
    MTL::Buffer* matBuf = device->newBuffer(MetalAlignUp(sizeof(MetalMaterialUBO), 256),
                                                       MTL::ResourceStorageModeShared);
    if (!vb || !ib || !matBuf)
    {
        if (vb) vb->release();
        if (ib) ib->release();
        if (matBuf) matBuf->release();
        ReleaseMetalModelBuffers(model);
        return false;
    }

    // Release any previous buffers (reload path) before adopting the new ones.
    if (mb.vertexBuffer) static_cast<MTL::Buffer*>(mb.vertexBuffer)->release();
    if (mb.indexBuffer) static_cast<MTL::Buffer*>(mb.indexBuffer)->release();
    if (mb.materialBuffer) static_cast<MTL::Buffer*>(mb.materialBuffer)->release();

    mb.vertexBuffer = vb;
    mb.indexBuffer = ib;
    mb.materialBuffer = matBuf;
    mb.materialBufferMapped = matBuf->contents();
    mb.verticesPtr = vertPtr;
    mb.verticesSize = vertSize;
    mb.indicesPtr = idxPtr;
    mb.indicesSize = idxSize;
    mb.texturesUploaded = false;            // geometry reload: re-resolve the textures too
    mb.uploaded = true;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// ReleaseMetalModelBuffers — frees one model's GPU buffers and drops its
// side-table entry (called when the model unloads or its geometry vanishes).
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::ReleaseMetalModelBuffers(Model& model)
{
    auto it = m_metalModelBuffers.find(&model);
    if (it == m_metalModelBuffers.end()) return;
    MetalModelBuffers& b = it->second;
    if (b.vertexBuffer) static_cast<MTL::Buffer*>(b.vertexBuffer)->release();
    if (b.indexBuffer) static_cast<MTL::Buffer*>(b.indexBuffer)->release();
    if (b.uniformBuffer) static_cast<MTL::Buffer*>(b.uniformBuffer)->release();
    if (b.materialBuffer) static_cast<MTL::Buffer*>(b.materialBuffer)->release();
    for (int i = 0; i < 6; ++i)
        if (b.textures[i].texture) static_cast<MTL::Texture*>(b.textures[i].texture)->release();
    m_metalModelBuffers.erase(it);
}

// ---------------------------------------------------------------------------------------------------------------
// PruneMetalModelBuffers — drops side-table entries for models that are no
// longer loaded (scene change / model destroy).  Called periodically from
// RenderFrame; scene_models[] slots persist for the process lifetime, so
// the keys stay valid pointers.
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::PruneMetalModelBuffers()
{
    for (auto it = m_metalModelBuffers.begin(); it != m_metalModelBuffers.end();)
    {
        const Model* m = it->first;
        if (!m || !m->m_isLoaded || m->bIsDestroyed)
        {
            MetalModelBuffers& b = it->second;
            if (b.vertexBuffer) static_cast<MTL::Buffer*>(b.vertexBuffer)->release();
            if (b.indexBuffer) static_cast<MTL::Buffer*>(b.indexBuffer)->release();
            if (b.uniformBuffer) static_cast<MTL::Buffer*>(b.uniformBuffer)->release();
            if (b.materialBuffer) static_cast<MTL::Buffer*>(b.materialBuffer)->release();
            for (int i = 0; i < 6; ++i)
                if (b.textures[i].texture) static_cast<MTL::Texture*>(b.textures[i].texture)->release();
            it = m_metalModelBuffers.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// UploadMetalModelTextures — resolves the model's material maps to Metal
// textures (one attempt per geometry upload; missing files fall back to
// the 1x1 defaults bound by DrawModelsMetal — never fatal).  Slot order
// matches the fragment shader: 0 diffuse, 1 normal, 2 ORM (= metallic
// map, Vulkan parity), 3 AO, 4 gloss, 5 emissive.  Returns true when the
// attempt ran (even when every map is missing — the draw still proceeds
// with fallbacks); false only when the model has no material at all.
// ---------------------------------------------------------------------------------------------------------------
bool MetalRenderer::UploadMetalModelTextures(Model& model)
{
    MetalModelBuffers& mb = m_metalModelBuffers[&model];
    if (mb.texturesUploaded) return true;
    if (model.m_materials.empty()) return false;

    const Material& mat = model.m_materials.begin()->second;
    const std::string paths[6] = {
        mat.diffuseMapPath,     // 0 diffuse
        mat.normalMapPath,      // 1 normal
        mat.metallicMapPath,    // 2 ORM (metallic map — Vulkan parity)
        mat.aoMapPath,          // 3 AO
        mat.glossMapPath,       // 4 gloss
        mat.emissiveMapPath,    // 5 emissive
    };
    static const char* slotNames[6] = { "diffuse", "normal", "ORM", "AO", "gloss", "emissive" };

    for (int slot = 0; slot < 6; ++slot)
    {
        if (mb.textures[slot].isValid) continue;
        if (paths[slot].empty()) continue;
        std::filesystem::path resolved = MetalResolveTexturePath(paths[slot]);
        if (resolved.empty())
        {
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"[MetalModels] Texture not found for model " + std::to_wstring(model.m_modelInfo.ID) +
                L" slot " + std::wstring(slotNames[slot], slotNames[slot] + std::strlen(slotNames[slot])) +
                L": " + std::wstring(paths[slot].begin(), paths[slot].end()));
            continue;
        }
        std::vector<uint8_t> pixels;
        uint32_t w = 0, h = 0;
        if (!MetalLoadImageFile(resolved, pixels, w, h)) continue;
        MetalTexture tex = UploadTexturePixels(pixels.data(), w, h);
        if (tex.isValid) mb.textures[slot] = tex;
    }

    mb.texturesUploaded = true;
    return true;
}

#endif // __USE_METAL__
