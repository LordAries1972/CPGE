// ---------------------------------------------------------------------------------------------------------------
// METAL_RenderFrame.cpp  —  Metal Render Loop & Scene Rendering
// ---------------------------------------------------------------------------------------------------------------
// Implements MetalRenderer::RenderFrame() and the scene-specific rendering
// functions RenderGamePlay() and RenderIntroMovie().  Mirrors the Vulkan
// frame file (VULKAN_RenderFrame.cpp) and DXRenderFrame.cpp in order:
//
//   1) Safety guards, acquire exclusive lock
//   2) Acquire the next CAMetalDrawable, begin a command buffer
//   3) CPU overlay draw — main overlay (HUD, GUI, cursor) into the main CPU
//      bitmap; SCENE_GAMETITLE starfield into a separate bg CPU bitmap
//   4) Upload both overlays to Metal textures (replaceRegion, Shared)
//   5) Pre-passes (outside the main render pass): shadow, planar, capture
//   6) Begin the main render pass: background image quad
//   7) bg overlay composite (starfield behind 3D models — matches DX11)
//   8) 3D scene rendering per scene type (RenderGamePlay)
//   9) Main overlay composite (GUI/HUD always in front of 3D models)
//  10) FX fullscreen effects (ColorFader/fades — always on top)
//  11) End encoding, present the drawable, commit
//
// Metal differences from Vulkan:
//   - No swapchain acquire / presentResult: nextDrawable() never fails
//     with "out of date" — a resize is just drawableSize on the layer.
//   - No render-pass recreation: the same MTL::RenderPassDescriptor shape
//     is built fresh every frame from the current drawable.
//   - No fences: in-flight limiting is the layer's maximumDrawableCount
//     (3) plus the triple-buffered per-frame uniform buffers.
//   - The reflection probe cube and the capture cube are MTL::Texture*
//     with mip chains; the probe is uploaded with replaceRegion (CPU side),
//     the capture face sky-fill uses a blit encoder from a Shared staging
//     buffer, and mip regeneration is generateMipmapsForTexture().
//   - The frame loop runs on the renderer thread (RENDERER_IS_THREAD),
//     paced by the shared FramePacer — NEVER driven from CVDisplayLink
//     or CADisplayLink (see METALRenderer.h header comment).
//
// Recording: the 60 fps gate lives at the call site after commit() below
// (METAL_DESIGN.md §8 — RecordingGate::Update once per frame, gate check at
// the RECORDING GATE site).  Apple has no recording backend at this HEAD, so
// no drawable is captured here yet; the gate is in place for a future backend.
//
// Platform guards: this file is compiled only under __USE_METAL__
// (Metal/CMakeLists.txt).  macOS / iOS differences live in the
// per-platform render files (macos-metal-render.cpp / ios-metal-render.cpp).
// ---------------------------------------------------------------------------------------------------------------
#include "Includes.h"
#include "CriticalAlert.h"
#include "KeyboardHandler.h"
#include "FramePacer.h"
#include "VectorAA.h"

#if defined(__USE_METAL__)

#include "METALRenderer.h"
#include "Debug.h"
#include "ExceptionHandler.h"
#include "Configuration.h"
#include "FXManager.h"
#include "GUIManager.h"
#include "Models.h"
#include "Lights.h"
#include "SceneManager.h"
#include "ShaderManager.h"
#include "MoviePlayer.h"
#include "ScreenRecorder.h"
#include "RecordingGate.h"
#include "ThreadManager.h"
#include "ThreadLockHelper.h"
#include "Metal/Metal.hpp"
#include <MetalFX/MetalFX.hpp>
#include "QuartzCore/CAMetalLayer.hpp"

#include <algorithm>
#include <cstring>

// The scene instance — the same extern every renderer TU uses
// (DX11Renderer.cpp:44, DX12Renderer.cpp:63).
extern SceneManager scene;

// ---------------------------------------------------------------------------------------------------------------
// MetalShadowWorldMatrix — the world matrix RenderGamePlay() uploads for model `m`, as a row-major
// (row-vector) float[16].  MUST stay in step with the transform-UBO world build in DrawModelsMetal so shadow
// casters line up with what the main pass draws (scale is baked into the world matrix on Metal, exactly as on
// non-Windows Vulkan: ModelInfo::worldMatrix is the portable row-major Matrix4x4, so a raw byte copy is the
// transpose the column-vector MSL shader expects — same convention as the Vulkan GLSL path).
// ---------------------------------------------------------------------------------------------------------------
static void MetalShadowWorldMatrix(Model& m, float out[16])
{
    // GetWorldMatrix() — the same accessor the draw path uses — so the
    // shadow casters line up with what the main pass draws (scale is baked
    // into the world matrix).  Non-Windows Vulkan reads
    // m_modelInfo.worldMatrix directly here; GetWorldMatrix() returns that
    // matrix when bHasBaseLocalTRS is set and rebuilds it from the TRS
    // otherwise, so this is the same value in the common case and correct
    // in the TRS case too.
    Matrix4x4 worldMat = m.GetWorldMatrix();
    std::memcpy(out, &worldMat.m[0][0], sizeof(float) * 16);
}

// ---------------------------------------------------------------------------------------------------------------
// CreateReflectionProbeTextureMetal — scene reflection probe cube (see "Scene Reflections" in Lights.h).
// Created at init size (ReflectionProbeSizeFromConfig: 64 / 128 / 256 from config reflectionQuality) with the
// full mip chain; the CPU sky cube is uploaded by UpdateReflectionProbeMetal() when its version changes.
// On failure a 1x1 white cube is created instead, so the fragment shader's texturecube(8) binding is NEVER
// left unbound (an unbound cube texture is a Metal validation error).  Returns false only if even the
// fallback could not be created.
// ---------------------------------------------------------------------------------------------------------------
bool MetalRenderer::CreateReflectionProbeTextureMetal()
{
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device) return false;

    m_reflSize = ReflectionProbeSizeFromConfig();
    m_reflMips = 0;
    for (int s = m_reflSize; s > 0; s >>= 1) ++m_reflMips;      // 64->7, 128->8, 256->9 (REFLECTION_MAX_MIPS)
    if (m_reflMips > REFLECTION_MAX_MIPS) m_reflMips = REFLECTION_MAX_MIPS;

    // Vendored metal-cpp has only the 3-arg textureCubeDescriptor
    // (pixelFormat, size, mipmapped) — the mip count is set on the
    // descriptor afterwards.  mipmapped=true + setMipmapLevelCount
    // preserves the old 4-arg call's intent (full chain, m_reflMips
    // levels, uploaded per-mip below).
    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::textureCubeDescriptor(
        MTL::PixelFormatRGBA8Unorm, static_cast<NS::UInteger>(m_reflSize), true);
    desc->setMipmapLevelCount(static_cast<NS::UInteger>(m_reflMips));
    desc->setUsage(MTL::TextureUsageShaderRead);
    desc->setStorageMode(MTL::StorageModeShared);       // CPU-updated by replaceRegion
    m_reflTexture = device->newTexture(desc);
    desc->release();

    if (!m_reflTexture)
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING,
            L"[MetalRenderer] Reflection probe cube failed — using 1x1 white fallback cube");
        MTL::TextureDescriptor* fb = MTL::TextureDescriptor::textureCubeDescriptor(
            MTL::PixelFormatRGBA8Unorm, 1, false);
        fb->setUsage(MTL::TextureUsageShaderRead);
        fb->setStorageMode(MTL::StorageModeShared);
        m_reflTexture = device->newTexture(fb);
        fb->release();
        if (!m_reflTexture) return false;
        // Fill the fallback white so a probe sample returns (1,1,1,1).
        uint32_t white = 0xFFFFFFFFu;
        MTL::Texture* cube = static_cast<MTL::Texture*>(m_reflTexture);
        for (NS::UInteger face = 0; face < 6; ++face)
            cube->replaceRegion(MTL::Region::Make2D(0, 0, 1, 1), 0, face, &white, 4, 4);
        m_reflSize = 1;
        m_reflMips = 1;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// UpdateReflectionProbeMetal — scene reflection probe (see "Scene Reflections" in Lights.h).
// Rebuilds the CPU sky cube when the lighting changed and uploads it into the cube texture with
// replaceRegion (CPU side — no encoder needed; the cube is Shared storage).  MUST be called outside a
// render pass, before the main pass begins.  The texture rests in ShaderRead state; the upload happens
// before any fragment read in the same command buffer, so no barrier is needed.
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::UpdateReflectionProbeMetal(void* commandBuffer, float deltaTime)
{
    (void)commandBuffer;    // upload is CPU-side (replaceRegion); the command buffer is not touched
    if (!m_reflTexture)
    {
        ReflectionFrameSet(m_reflProbe, false);
        return;
    }

    const std::vector<LightStruct> lights = lightsManager.GetAllLights();
    ReflectionProbeUpdate(lights, deltaTime, m_reflProbe);

    if (m_reflProbe.size == m_reflSize && m_reflUploadedVersion != m_reflProbe.version)
    {
        MTL::Texture* cube = static_cast<MTL::Texture*>(m_reflTexture);
        for (int face = 0; face < 6; ++face)
        {
            for (int mip = 0; mip < m_reflMips; ++mip)
            {
                const std::vector<uint8_t>& px = m_reflProbe.data[face][mip];
                if (px.empty()) continue;
                const uint32_t mipSize = static_cast<uint32_t>(ReflectionMipSize(m_reflSize, mip));
                cube->replaceRegion(MTL::Region::Make2D(0, 0, mipSize, mipSize),
                                    static_cast<NS::UInteger>(mip), static_cast<NS::UInteger>(face),
                                    px.data(), mipSize * 4, mipSize * mipSize * 4);
            }
        }
        m_reflUploadedVersion = m_reflProbe.version;
    }

    ReflectionFrameSet(m_reflProbe, m_reflProbe.size > 0);
}

// ---------------------------------------------------------------------------------------------------------------
// RenderGamePlay — 3D scene rendering for SCENE_GAMETITLE / SCENE_GAMEPLAY (mirrors DX11 / Vulkan).
// Binds the main 3D pipeline, animates the lights, uploads the per-frame
// GlobalLightBuffer, then draws every scene-instanced model.  The ShadowBuffer
// UBO for this frame was written by RenderShadowPassMetal() before the render
// pass began.  The current encoder is m_currentEncoder (set by RenderFrame).
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::RenderGamePlay(float deltaTime)
{
    if (!bIsInitialized.load()) return;
    if (!m_3dPipeline || !m_currentEncoder) return;

    MTL::RenderCommandEncoder* enc = static_cast<MTL::RenderCommandEncoder*>(m_currentEncoder);
    enc->setRenderPipelineState(static_cast<MTL::RenderPipelineState*>(Main3DPipeline()));
    enc->setDepthStencilState(static_cast<MTL::DepthStencilState*>(m_depthStencilState));
    enc->setCullMode(MTL::CullModeNone);                    // double-sided materials (DX11 / Vulkan parity)
    enc->setFrontFacingWinding(MTL::WindingCounterClockwise);

    // Camera matrices — METALCamera returns GLM types on all platforms.
    // View:       METALCamera uses glm::lookAtLH (LH Y-up world).
    // Projection: the camera's pre-computed Metal LH ZO matrix built by
    //             SetupDefaultCamera().  That matrix already incorporates
    //             FOV, near/far, and aspect ratio from GameConfig.cfg.
    //             NO Y-flip: Metal NDC is Y-up like DX (unlike Vulkan).
    glm::vec3 camPos = myCamera.GetPosition();
    glm::mat4 view   = myCamera.GetViewMatrix();
    glm::mat4 proj   = myCamera.GetProjectionMatrix();

    if (!threadManager.threadVars.bLoaderTaskFinished.load()) return;

    // Animate lights (pulse / flicker / strobe) each frame before uploading
    // the light buffer — mirrors the DX11 and OpenGL render paths.
    lightsManager.AnimateLights(deltaTime);

    // ---- Per-frame lighting (fragment buffer 0 = GlobalLightBuffer) ----
    MetalFrameData& fd = m_frames[m_currentFrame];
    if (!fd.lightBufferMapped) return;                      // light UBO is required by the 3D pipeline
    {
        const std::vector<LightStruct> lights = lightsManager.GetAllLights();
        GlobalLightBuffer glb{};
        glb.numLights = std::min(static_cast<int>(lights.size()), MAX_GLOBAL_LIGHTS);
        for (int li = 0; li < glb.numLights; ++li)
            glb.lights[li] = lights[li];
        std::memcpy(fd.lightBufferMapped, &glb, GlobalLightBytes(glb.numLights));
    }

    // ---- Render each scene-instanced model (mirrors DX11: scene.scene_models[]) ----
    DrawModelsMetal(enc, view, proj, camPos, -1);
}

// ---------------------------------------------------------------------------------------------------------------
// DrawModelsMetal — draws every scene-instanced model with the 3D pipeline.
//
// mirrorPlane: -1 = main pass; 0..MAX_PLANAR_PLANES-1 = planar mirror pass
// (reflector models skipped); MAX_PLANAR_PLANES..MAX_PLANAR_PLANES+5 = live
// reflection capture face (sky probe bound, planar switched off).
// The UBO slot is (1 + mirrorPlane) so each pass has its own transform UBOs.
//
// Binding model (matches ModelVertex.metal / ModelPixel.metal):
//   vertex   buffer(0) = vertex data (descriptor) | buffer(1) = TransformUBO (224 B) | buffer(2) = MaterialUBO (96 B)
//   fragment buffer(0) = GlobalLightBuffer | buffer(1) = ShadowBufferData (2368 B)
//            buffer(2) = TransformUBO (camPos.w = receiveShadows) | buffer(3) = MaterialUBO
//            — vertex and fragment [[buffer]] indices are separate tables on
//            Metal, so the TransformUBO / MaterialUBO are bound in BOTH.
//   fragment texture(0..5) = diffuse / normal / ORM / AO / gloss / emissive
//   fragment texture(6) = dir shadow (compare) | (7) = local shadow array (compare)
//   fragment texture(8) = scene probe cube (live capture when ready) | (9) = planar map
//   fragment sampler(0) = linear | sampler(1) = shadow compare | sampler(2) = probe (mip linear)
// The world matrix is the raw byte copy of ModelInfo::worldMatrix (row-major
// Matrix4x4) — the transpose the column-vector MSL shader expects, exactly as
// on the Vulkan GLSL path (see MetalShadowWorldMatrix above).
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::DrawModelsMetal(void* encoder, const glm::mat4& view, const glm::mat4& proj,
                                    const glm::vec3& camPos, int mirrorPlane)
{
    if (!encoder) return;
    MTL::RenderCommandEncoder* enc = static_cast<MTL::RenderCommandEncoder*>(encoder);

    const bool mirrorPass    = mirrorPlane >= 0;
    const bool planarPass    = mirrorPass && mirrorPlane < MAX_PLANAR_PLANES;
    const bool capturePass   = mirrorPass && !planarPass;
    const bool skipReflect   = planarPass;                  // reflectors are not drawn into their own mirror

    MetalFrameData& fd = m_frames[m_currentFrame];
    const size_t uboOffset = mirrorPass
        ? (static_cast<size_t>(1) + static_cast<size_t>(mirrorPlane)) * 256u
        : 0u;

    // Fragment bindings that are the same for every model this pass.
    // The shadow UBO is the mirror variant (planarParams[0] = 0) during
    // mirror / capture passes, so reflectors never sample the planar array
    // inside their own mirror render.  The TransformUBO / MaterialUBO are
    // bound in the fragment table too (indices 2/3) — the fragment stage
    // reads ubo.camPos.w (receiveShadows) and the material fields; vertex
    // and fragment [[buffer]] indices are separate tables on Metal.
    enc->setFragmentBuffer(static_cast<MTL::Buffer*>(fd.lightBuffer), 0, 0);
    enc->setFragmentBuffer(static_cast<MTL::Buffer*>(mirrorPass ? fd.shadowBufferMirror : fd.shadowBuffer), 0, 1);
    enc->setFragmentTexture(static_cast<MTL::Texture*>(m_shadowDirTexture), 6);
    enc->setFragmentTexture(static_cast<MTL::Texture*>(m_shadowLocalTexture), 7);
    enc->setFragmentSamplerState(static_cast<MTL::SamplerState*>(m_samplerShadow), 1);
    if (m_reflSampler) enc->setFragmentSamplerState(static_cast<MTL::SamplerState*>(m_reflSampler), 2);

    // Scene probe: the live capture cube once a full cycle completed, else
    // the sky probe cube (always valid — CreateReflectionProbeTextureMetal
    // guarantees a fallback cube).  While a face is being captured the SKY
    // cube is bound instead, so the capture target is never sampled and
    // written at once.
    void* probeTex = nullptr;
    if (capturePass) probeTex = m_reflTexture;
    else if (g_reflectionCapture.ready && config.myConfig.reflectionLive && m_capTexture) probeTex = m_capTexture;
    else probeTex = m_reflTexture;
    if (probeTex) enc->setFragmentTexture(static_cast<MTL::Texture*>(probeTex), 8);
    if (m_planarTexture) enc->setFragmentTexture(static_cast<MTL::Texture*>(m_planarTexture), 9);
    enc->setFragmentSamplerState(static_cast<MTL::SamplerState*>(m_samplerLinear), 0);

    // Draw every model loaded by the scene (mirrors DX11 RenderGamePlay).
    for (int i = 0; i < MAX_SCENE_MODELS; ++i)
    {
        Model& m = scene.scene_models[i];

        // Skip unloaded slots and transform-hierarchy nodes that carry no geometry
        if (!m.m_isLoaded) continue;
        if (m.m_modelInfo.bIsTransformProxy || m.m_modelInfo.bIsTransformOnly) continue;
        if (skipReflect && ModelIsPlanarReflector(m.m_modelInfo)) continue;   // a reflector never reflects itself

        m.m_modelInfo.fxActive = false;                 // mirrors DX11 RenderGamePlay

        if (!EnsureMetalModelBuffers(m)) continue;          // side table: vertex/index/uniform/material buffers
        const MetalModelBuffers& mb = m_metalModelBuffers[&m];
        if (!mb.uploaded || !mb.vertexBuffer || !mb.indexBuffer || !mb.materialBuffer) continue;
        if (m.m_modelInfo.indices.empty()) continue;
        UploadMetalModelTextures(m);    // missing maps fall back to the 1x1 defaults — never skips the draw

        // ---- Transform UBO (224 B) ----
        // Matrix4x4 is row-major float m[4][4] with the same layout as
        // XMFLOAT4X4 (Includes.h), so copy the raw bytes — the byte layout
        // is the transpose MSL expects, so do NOT transpose here.
        MetalCameraUBO ubo{};
        Matrix4x4 worldMat = m.GetWorldMatrix();
        std::memcpy(ubo.model, &worldMat.m[0][0], sizeof(ubo.model));
        std::memcpy(ubo.view,  glm::value_ptr(view), sizeof(ubo.view));
        std::memcpy(ubo.proj,  glm::value_ptr(proj), sizeof(ubo.proj));
        ubo.camPos[0] = camPos.x; ubo.camPos[1] = camPos.y; ubo.camPos[2] = camPos.z;
        ubo.camPos[3] = m.m_modelInfo.receiveShadows ? 1.0f : 0.0f;    // w = receiveShadows flag (fragment shader)
        // Scale is baked into the world matrix for GLTF nodes; supply (1,1,1) so the
        // vertex shader's "scaledPos = inPos * ubo.scale.xyz" has no extra effect.
        ubo.scale[0] = 1.0f; ubo.scale[1] = 1.0f; ubo.scale[2] = 1.0f; ubo.scale[3] = 0.0f;
        std::memcpy(static_cast<uint8_t*>(fd.uniformBufferMapped) + uboOffset, &ubo, sizeof(MetalCameraUBO));

        // ---- Material UBO (96 B, Vulkan GLSL layout) ----
        // The use* flags are derived from the Material's shared_ptr<Texture>
        // presence (the importer creates them when a map is authored) — NOT
        // from ModelInfo::use*Map, which is set by the per-renderer
        // SetupModelForRendering arm and has no Metal arm yet.  The texture
        // pixels themselves are uploaded from the *Path strings by
        // UploadMetalModelTextures() (METALModels.cpp), because
        // Texture::LoadFromFile has no Metal arm.
        MetalMaterialUBO mat{};
        if (!m.m_materials.empty())
        {
            const Material& material = m.m_materials.begin()->second;
            mat.Kd[0] = material.Kd.x; mat.Kd[1] = material.Kd.y; mat.Kd[2] = material.Kd.z;
            mat.Ka[0] = material.Ka.x; mat.Ka[1] = material.Ka.y; mat.Ka[2] = material.Ka.z;
            mat.emissive[0] = material.emissiveFactor.x; mat.emissive[1] = material.emissiveFactor.y; mat.emissive[2] = material.emissiveFactor.z;
            mat.metallic    = material.Metallic;
            mat.roughness   = material.Roughness;
            mat.normalScale = material.normalScale;
            mat.useNormal   = material.normalMap     ? 1.0f : 0.0f;
            mat.useORM      = (material.metallicMap || material.roughnessMap) ? 1.0f : 0.0f;
            mat.useAO       = material.aoMap         ? 1.0f : 0.0f;
            mat.useDiffuseMap  = material.diffuseTexture ? 1.0f : 0.0f;
            mat.useGlossMap    = material.glossMap      ? 1.0f : 0.0f;
            mat.useEmissiveMap = material.emissiveMap   ? 1.0f : 0.0f;
            // Emission setting: material UBO float 11 == emissiveStrength.
            // Rewrite authored * EmissionScale() every frame (live Video-settings changes).
            mat.emissiveStrength = material.emissiveStrength * config.myConfig.EmissionScale();
        }
        else
        {
            mat.Kd[0] = 1.0f; mat.Kd[1] = 1.0f; mat.Kd[2] = 1.0f;
            mat.Ka[0] = 0.2f; mat.Ka[1] = 0.2f; mat.Ka[2] = 0.2f;
            mat.metallic = 0.0f; mat.roughness = 1.0f; mat.normalScale = 1.0f;
            mat.useDiffuseMap = 0.0f; mat.useNormal = 0.0f; mat.useORM = 0.0f;
            mat.useAO = 0.0f; mat.useGlossMap = 0.0f; mat.useEmissiveMap = 0.0f;
        }
        // Planar reflection mix + plane layer for this model (material UBO floats 19 / 20 == planarStrength / planarIndex).
        // Written in the main pass only; the mirror pass never draws reflectors, so the value is unused there.
        if (!mirrorPass)
        {
            const bool planarOn = g_planarFrame.active && m.m_modelInfo.planarPlaneIndex >= 0 &&
                                  ModelIsPlanarReflector(m.m_modelInfo);
            mat.planarStrength = planarOn ? std::clamp(m.m_modelInfo.planarStrength, 0.0f, 1.0f) : 0.0f;
            mat.planarIndex = planarOn ? static_cast<float>(m.m_modelInfo.planarPlaneIndex) : 0.0f;
        }
        if (mb.materialBufferMapped)
            std::memcpy(mb.materialBufferMapped, &mat, sizeof(MetalMaterialUBO));

        // ---- Bind and draw ----
        enc->setVertexBuffer(static_cast<MTL::Buffer*>(mb.vertexBuffer), 0, 0);
        enc->setVertexBuffer(static_cast<MTL::Buffer*>(fd.uniformBuffer), uboOffset, 1);
        enc->setVertexBuffer(static_cast<MTL::Buffer*>(mb.materialBuffer), 0, 2);
        enc->setFragmentBuffer(static_cast<MTL::Buffer*>(fd.uniformBuffer), uboOffset, 2);
        enc->setFragmentBuffer(static_cast<MTL::Buffer*>(mb.materialBuffer), 0, 3);

        // Texture bindings (0..5): diffuse / normal / ORM / AO / gloss / emissive,
        // with the 1x1 fallbacks when a map is missing (same order as DX11).
        enc->setFragmentTexture(static_cast<MTL::Texture*>(mb.textures[0].texture ? mb.textures[0].texture : m_defaultDiffuse.texture), 0);
        enc->setFragmentTexture(static_cast<MTL::Texture*>(mb.textures[1].texture ? mb.textures[1].texture : m_defaultNormal.texture), 1);
        enc->setFragmentTexture(static_cast<MTL::Texture*>(mb.textures[2].texture ? mb.textures[2].texture : m_defaultOrm.texture), 2);
        enc->setFragmentTexture(static_cast<MTL::Texture*>(mb.textures[3].texture ? mb.textures[3].texture : m_defaultAo.texture), 3);
        enc->setFragmentTexture(static_cast<MTL::Texture*>(mb.textures[4].texture ? mb.textures[4].texture : m_defaultDiffuse.texture), 4);
        enc->setFragmentTexture(static_cast<MTL::Texture*>(mb.textures[5].texture ? mb.textures[5].texture : m_defaultDiffuse.texture), 5);

        enc->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, static_cast<NS::UInteger>(m.m_modelInfo.indices.size()),
                                   MTL::IndexTypeUInt32, static_cast<MTL::Buffer*>(mb.indexBuffer), 0);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// MetalDrawFullscreenQuad — file-static helper: draws one fullscreen
// 2D quad (background image / overlay composite) with the 2D pipeline.
// The unit quad (0..1 positions) is mapped by the 7-float push constants
// (screenSize / position / size / opacity) — the same layout as the
// Vulkan 2D pipeline, so the queued-blit path shares this shape.
// ---------------------------------------------------------------------------------------------------------------
static void MetalDrawFullscreenQuad(MTL::RenderCommandEncoder* enc,
                                    MTL::RenderPipelineState* pipeline,
                                    MTL::Buffer* quadVB, MTL::Texture* tex,
                                    MTL::SamplerState* sampler,
                                    float screenW, float screenH)
{
    if (!enc || !pipeline || !quadVB || !tex) return;
    enc->setRenderPipelineState(pipeline);
    enc->setDepthStencilState(nullptr);
    enc->setVertexBuffer(quadVB, 0, 0);
    const float push[7] = { screenW, screenH, 0.0f, 0.0f, screenW, screenH, 1.0f };
    enc->setVertexBytes(push, sizeof(push), 1);
    enc->setFragmentTexture(tex, 0);
    if (sampler) enc->setFragmentSamplerState(sampler, 0);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4));
}

// ---------------------------------------------------------------------------------------------------------------
// RenderFrame  —  main render loop (mirrors DXRenderFrame.cpp / VULKAN_RenderFrame.cpp structure)
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::RenderFrame()
{
    if (g_cpgeRenderHalt.load()) { std::this_thread::sleep_for(std::chrono::milliseconds(4)); return; }   // the critical error alert owns the screen
    moviePlayer.ProcessMovieRequest();
    // ---- Safety guards ----
    if (m_bHasCleanedUp || !m_device || !m_metalLayer)
        return;

    if (threadManager.threadVars.bIsShuttingDown.load() ||
        bIsMinimized.load()                             ||
        threadManager.threadVars.bIsResizing.load()     ||
        !bIsInitialized.load())
        return;

    ThreadLockHelper exclusiveLock(threadManager, m_renderFrameLockName, 50);
    if (!exclusiveLock.IsLocked()) return;

    if (threadManager.threadVars.bIsRendering.load()) return;

    try
    {
        exceptionHandler.RecordFunctionCall("MetalRenderer::RenderFrame");
        threadManager.threadVars.bIsRendering.store(true);

#ifdef RENDERER_IS_THREAD
        ThreadStatus status = threadManager.GetThreadStatus(THREAD_RENDERER);
        while (((status == ThreadStatus::Running) || (status == ThreadStatus::Paused)) &&
               (!threadManager.threadVars.bIsShuttingDown.load()))
        {
            status = threadManager.GetThreadStatus(THREAD_RENDERER);
            if (status == ThreadStatus::Paused) {
                threadManager.threadVars.bIsRendering.store(false);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if (threadManager.threadVars.bIsResizing.load() || bIsMinimized.load()) {
                threadManager.threadVars.bIsRendering.store(false);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            threadManager.threadVars.bIsRendering.store(true);
#endif

            // One shared pacing policy on every backend, independent of quality and VSync.
            // This waits only for unused time since the preceding frame, never another
            // full interval after rendering. Native present waits remain authoritative.
            m_pacer.Wait(config.myConfig.vectorTargetFps);

            // ---- Delta time ----
            auto   now            = std::chrono::steady_clock::now();
            float  rawDelta       = std::chrono::duration<float>(now - lastFrameTime).count();
            float  deltaTime      = m_deltaTimeSmoothing.ProcessDelta(rawDelta, static_cast<float>((std::clamp)(config.myConfig.vectorTargetFps, 20, 240)));
            deltaTime             = std::clamp(deltaTime, 0.001f, 0.1f);
            lastFrameTime         = now;

            // 60 fps recording gate (METAL_DESIGN.md §8): publish this frame's
            // smoothed delta to the lock-free gate state once per frame.  The
            // gate maintains the start/stop sustain timers from it; the
            // RECORDING HOOK site below consumes a latched stop request.
            // Apple has no recording backend at this HEAD, so IsRecording()
            // is false here today — the gate still runs so a future backend
            // is gated from birth.
            RecordingGate::Update(deltaTime, config.myConfig.vectorTargetFps,
                                  screenRecorder.IsRecording());      // manual recorder only (the high-score archive is never gated)

            myCamera.UpdateJumpAnimation();

            #if defined(_DEBUG)
                const bool bCollectTiming = (scene.stSceneType == SceneType::SCENE_GAMETITLE) && IsTimingCaptureActive();
                const auto timingFrameStart = std::chrono::steady_clock::now();
                auto timingPhaseStart = timingFrameStart;
                Renderer::RenderTimingSample timingSample = {};
                timingSample.d2dAvailable = HasPlatformOverlayTarget();
                timingSample.screenRecorderActive = screenRecorder.IsRecording();
                auto timingMs = [](const std::chrono::steady_clock::time_point& start,
                                   const std::chrono::steady_clock::time_point& end) -> double {
                    return std::chrono::duration<double, std::milli>(end - start).count();
                };
            #endif

            // ---- Acquire the next drawable ----
            // No fence wait and no "out of date": the layer hands out a
            // drawable or null (window minimised / no display).  In-flight
            // limiting is the layer's maximumDrawableCount (3) plus the
            // triple-buffered per-frame uniform buffers.
            if (m_angle != RenderAngle::Mode()) ApplyRenderAngleChange();   // Render Angle chosen live in the Video tab (preview / Close restores)
            RenderAngle::SetShown(m_angle);                                // the angle on screen now: the pointer mapping follows it
            NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
            CA::MetalLayer* layer = static_cast<CA::MetalLayer*>(m_metalLayer);
            CA::MetalDrawable* drawable = layer->nextDrawable();
            if (!drawable)
            {
                pool->release();
                threadManager.threadVars.bIsRendering.store(false);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            #ifdef RENDERER_IS_THREAD
                continue;
            #else
                return;
            #endif
            }
            MTL::Texture* drawableTexture = drawable->texture();

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfterWait = std::chrono::steady_clock::now();
                    timingSample.waitPreviousMs = timingMs(timingPhaseStart, timingAfterWait);
                    timingPhaseStart = timingAfterWait;
                }
            #endif

            // ---- Begin command buffer ----
            MTL::Device* device = static_cast<MTL::Device*>(m_device);
            MTL::CommandQueue* queue = static_cast<MTL::CommandQueue*>(m_commandQueue);
            MTL::CommandBuffer* cmd = queue ? queue->commandBuffer() : nullptr;
            if (!cmd)
            {
                pool->release();
                threadManager.threadVars.bIsRendering.store(false);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            #ifdef RENDERER_IS_THREAD
                continue;
            #else
                return;
            #endif
            }
            (void)device;
            MetalFrameData& fd = m_frames[m_currentFrame];
            fd.commandBuffer = cmd;
            fd.drawable = drawable;

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfterReset = std::chrono::steady_clock::now();
                    timingSample.resetMs = timingMs(timingPhaseStart, timingAfterReset);
                    timingPhaseStart = timingAfterReset;
                }
            #endif

            // ---- Upload 2D overlay (CPU buffer -> Metal texture) ----
            BeginPlatformOverlayDraw();

            // Render background image to the CPU overlay buffer
            RenderBackgroundImage();

            // Scene-specific overlay content (movie frame, GUI, HUD, cursor)
            RenderPlatformOverlay();

            // Upload overlay textures to GPU (if dirty)
            UploadPlatformOverlays();

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfterOverlayUpload = std::chrono::steady_clock::now();
                    timingSample.d2dOverlayMs = timingMs(timingPhaseStart, timingAfterOverlayUpload);
                    timingPhaseStart = timingAfterOverlayUpload;
                }
            #endif

            // ---- 3D pre-pass: animation update + shadow / planar / capture ----
            // Must be recorded BEFORE the main render pass begins (render passes cannot nest).
            // UpdateAnimations runs here (CPU-only, same per-scene conditions) so the shadow
            // casters use THIS frame's world matrices.
            {
                const bool bLoaded = threadManager.threadVars.bLoaderTaskFinished.load();
                if (scene.stSceneType == SceneType::SCENE_GAMETITLE)
                {
                    if (bLoaded)
                        scene.modelAnimator.UpdateAnimations(deltaTime);
                    PlanarPlanMetal();
                    RenderShadowPassMetal(cmd, deltaTime);
                    RenderPlanarPassMetal(cmd, deltaTime);
                    RenderReflectionCaptureMetal(cmd, deltaTime);
                }
                else if (scene.stSceneType == SceneType::SCENE_GAMEPLAY)
                {
                    scene.modelAnimator.UpdateAnimations(deltaTime);
                    PlanarPlanMetal();
                    RenderShadowPassMetal(cmd, deltaTime);
                    RenderPlanarPassMetal(cmd, deltaTime);
                    RenderReflectionCaptureMetal(cmd, deltaTime);
                }
            }

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfterBackgroundPass = std::chrono::steady_clock::now();
                    timingSample.backgroundPrePassMs = timingMs(timingPhaseStart, timingAfterBackgroundPass);
                    timingSample.backgroundPrePass = true;
                    timingPhaseStart = timingAfterBackgroundPass;
                }
            #endif

            // ---- Begin render pass ----
            // Built fresh every frame from the current drawable — no
            // framebuffer / render-pass recreation on resize, only the
            // layer's drawableSize changes (ResizeMetalLayer).
            const float rtW = static_cast<float>(m_renderTargetWidth);
            const float rtH = static_cast<float>(m_renderTargetHeight);
            MTL::RenderPassDescriptor* rpd = MTL::RenderPassDescriptor::renderPassDescriptor();
            MTL::RenderPassColorAttachmentDescriptor* colorAtt = rpd->colorAttachments()->object(0);
            // Render Angle: the main pass targets the canvas; EncodeRenderAngle() copies it into the drawable rotated.
            MTL::Texture* mainTarget = (m_angle != 0 && m_angleCanvas) ? static_cast<MTL::Texture*>(m_angleCanvas) : drawableTexture;
            if (m_msaaSamples > 1 && m_msaaColorTexture)
            {
                colorAtt->setTexture(static_cast<MTL::Texture*>(m_msaaColorTexture));
                colorAtt->setResolveTexture(mainTarget);
                colorAtt->setStoreAction(MTL::StoreActionMultisampleResolve);
            }
            else
            {
                colorAtt->setTexture(mainTarget);
                colorAtt->setStoreAction(MTL::StoreActionStore);
            }
            colorAtt->setLoadAction(MTL::LoadActionClear);
            colorAtt->setClearColor(MTL::ClearColor::Make(0.0, 0.0, 0.0, 1.0));
            MTL::RenderPassDepthAttachmentDescriptor* depthAtt = rpd->depthAttachment();
            depthAtt->setTexture(static_cast<MTL::Texture*>(m_depthTexture));
            depthAtt->setLoadAction(MTL::LoadActionClear);
            depthAtt->setClearDepth(1.0);
            depthAtt->setStoreAction(MTL::StoreActionDontCare);

            MTL::RenderCommandEncoder* enc = cmd->renderCommandEncoder(rpd);
            m_currentEncoder = enc;
            fd.renderPassDescriptor = rpd;

            // Dynamic viewport and scissor
            enc->setViewport(MTL::Viewport{ 0.0, 0.0, static_cast<double>(rtW), static_cast<double>(rtH), 0.0, 1.0 });
            enc->setScissorRect(MTL::ScissorRect{ 0, 0, static_cast<NS::UInteger>(rtW), static_cast<NS::UInteger>(rtH) });

            // ---- Scene background: rendered BEFORE 3D models so geometry appears in front ----
            // In DX11 the render order is: D2D overlay first, then 3D geometry draws OVER it.
            // In Metal the overlay composites AFTER 3D, so a fullscreen background blit
            // via the overlay would hide the models.  Fix: draw the background GPU texture as the first
            // quad in the render pass via the 2D pipeline, then let the 3D pipeline render on top.
            if (m_2dPipeline)
            {
                int bgIdx = -1;
                if (scene.stSceneType == SceneType::SCENE_GAMETITLE &&
                    threadManager.threadVars.bLoaderTaskFinished.load())
                    bgIdx = static_cast<int>(BlitObj2DIndexType::IMG_GAMEINTRO1);

                // Skip GPU blit when zoom is active — the bg-overlay path handles it instead
                bool bBgZoomActive = (bgIdx >= 0 && fxManager.IsImageZoomActive(bgIdx));
                if (bgIdx >= 0 && bgIdx < MAX_TEXTURE_BUFFERS && m_textures2D[bgIdx].isValid && !bBgZoomActive)
                {
                    MetalDrawFullscreenQuad(enc, static_cast<MTL::RenderPipelineState*>(m_2dPipeline),
                                            static_cast<MTL::Buffer*>(m_quadVertexBuffer),
                                            static_cast<MTL::Texture*>(m_textures2D[bgIdx].texture),
                                            static_cast<MTL::SamplerState*>(m_samplerLinear), rtW, rtH);
                }
            }

            // ---- Queued native 2D blits, background queue ----
            // Replayed here, before 3D, so background blits (e.g. the zoomed
            // IMG_GAMEINTRO1, which the plain bg blit above skips while zoom
            // is active) land under the 3D models.
            ReplayQueued2DBlits(enc, true);

            // ---- Background overlay composite (starfield) — BEFORE 3D models ----
            // Composited here so starfield dots appear behind 3D scene geometry on SCENE_GAMETITLE,
            // matching the DX11 draw order where D2D writes to the backbuffer before 3D renders over it.
            CompositePlatformBackgroundOverlay(enc);

            // ---- 3D scene rendering (RenderGamePlay) ----
            // Rendered after the background GPU-texture blit and starfield overlay but BEFORE the
            // main overlay composite, so the UI overlay (GUI, console, cursor, HUD) always
            // appears in front of 3D scene geometry — matching the visual intent for SCENE_GAMETITLE
            // and SCENE_GAMEPLAY where the console (F8) must not be occluded by 3D models.
            // UpdateAnimations runs in the 3D pre-pass above (before the shadow depth passes) so
            // GLTF hierarchy world matrices are always valid here (static base-pose and animated clips alike).
            switch (scene.stSceneType) {
                case SceneType::SCENE_GAMETITLE:
                    RenderGamePlay(deltaTime);
                    break;
                case SceneType::SCENE_GAMEPLAY:
                    RenderGamePlay(deltaTime);
                    break;
                default: break;
            }

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfter3D = std::chrono::steady_clock::now();
                    timingSample.commandRecordMs = timingMs(timingPhaseStart, timingAfter3D);
                    timingPhaseStart = timingAfter3D;
                }
            #endif

            // ---- 2D overlay composite — drawn AFTER 3D models so UI is always in front ----
            // The overlay (transparent canvas) carries: starfield dots, tunnel dots, FPS HUD,
            // loading ring, loading text, GUI windows, F8 console window, custom cursor, REC badge.
            // Compositing AFTER RenderGamePlay guarantees all UI elements appear on top of 3D
            // geometry.  The background image (IMG_GAMEINTRO1) is handled separately above via a
            // dedicated GPU-texture blit that executes before 3D.
            if (m_2dPipeline && m_overlayTexture.isValid)
            {
                MetalDrawFullscreenQuad(enc, static_cast<MTL::RenderPipelineState*>(m_2dPipeline),
                                        static_cast<MTL::Buffer*>(m_quadVertexBuffer),
                                        static_cast<MTL::Texture*>(m_overlayTexture.texture),
                                        static_cast<MTL::SamplerState*>(m_samplerLinear), rtW, rtH);
            }

            // ---- Queued native 2D blits, overlay queue ----
            // Replayed after the overlay composite and before the fullscreen
            // fade, preserving the Windows order where Render2D blits sit in
            // the overlay composited after 3D.
            ReplayQueued2DBlits(enc, false);

            // ---- FX fullscreen effects (fades, etc.) — drawn last so they overlay everything ----
            try { fxManager.Render(); } catch (...) {} // intentional silent swallow (per-frame path)

            enc->endEncoding();
            m_currentEncoder = nullptr;
            EncodeRenderAngle(cmd, drawableTexture);                    // Render Angle: canvas -> drawable (no-op at 0 deg)

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfterCommandRecord = std::chrono::steady_clock::now();
                    timingSample.d2dOverlayMs += timingMs(timingPhaseStart, timingAfterCommandRecord);
                    timingPhaseStart = timingAfterCommandRecord;
                }
            #endif

            // ---- Submit + present ----
            // Submit and present share the queue mutex: the present queue is
            // the same MTL::CommandQueue handle as the graphics queue, so
            // presentDrawable races with loader-thread command-buffer commits
            // if not serialised together.
            {
                std::lock_guard<std::mutex> qlock(m_queueMutex);
                cmd->presentDrawable(drawable);
                cmd->commit();
            }

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfterSubmit = std::chrono::steady_clock::now();
                    timingSample.execute3DMs = timingMs(timingPhaseStart, timingAfterSubmit);
                    timingPhaseStart = timingAfterSubmit;
                }
            #endif

            // RECORDING GATE (METAL_DESIGN.md §8) — the 60 fps gate check lives
            // here, at the call site after commit().  Apple has no recording
            // backend at this HEAD (StartRecording returns false via the
            // no-backend fallback), so IsRecording() is false here today and
            // there is no Metal CaptureFrame overload in ScreenRecorder.h yet
            // — nothing is captured.  The gate check is in place anyway, so a
            // future Apple backend is gated from birth: if the render thread's
            // sustained frame time tripped the stop rule, finalise the file
            // now instead of capturing another frame.  Recording yields; the
            // game never drops a frame for the encoder.  One StopRecording()
            // per recorder, one-shot log; the menu label flips back via the
            // main loop's ConsumeStateChanged() poll.
            // The drawable stays valid until the layer reuses it (3 frames
            // later at maximumDrawableCount = 3), so a future capture must
            // waitUntilCompleted() and read drawableTexture here, before the
            // next nextDrawable() for this slot.
            // In this project only the MANUAL recorder (screenRecorder) is gated:
            // gameplayRecorder is the automatic high-score archive, which must
            // cover the whole run (same rule as the DX11 / DX12 / OpenGL /
            // Vulkan frames).
            if (RecordingGate::ConsumeStopRequest() && screenRecorder.IsRecording())
            {
                screenRecorder.StopRecording();
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"[REC] Frame budget exceeded while recording — recording stopped, file finalised.");
            }

            #if defined(_DEBUG)
                if (bCollectTiming)
                    timingPhaseStart = std::chrono::steady_clock::now();
            #endif

            // The transient per-frame pointers go stale once the pool drains
            // (the command buffer / drawable are autoreleased) — clear them
            // so nothing mistakes them for live objects next frame.
            fd.commandBuffer = nullptr;
            fd.drawable = nullptr;
            fd.renderPassDescriptor = nullptr;

            #if defined(_DEBUG)
                const auto timingAfterPresent = std::chrono::steady_clock::now();
                if (bCollectTiming)
                {
                    timingSample.presentMs = timingMs(timingPhaseStart, timingAfterPresent);
                    timingPhaseStart = timingAfterPresent;
                }
            #endif

            // Advance frame index
            m_currentFrame = (m_currentFrame + 1) % METAL_MAX_FRAMES_IN_FLIGHT;
            ++m_frameCounter;
            if ((m_frameCounter % 60) == 0)
                EvictStaleTextCache(m_frameCounter);
            if ((m_frameCounter % 600) == 0)
                PruneMetalModelBuffers();
            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingFrameEnd = std::chrono::steady_clock::now();
                    timingSample.moveNextMs = timingMs(timingPhaseStart, timingFrameEnd);
                    timingSample.totalMs = timingMs(timingFrameStart, timingFrameEnd);
                    timingSample.frameNumber = m_frameCounter;
                    RecordTimingSample(timingSample);
                }
            #endif
            threadManager.threadVars.bIsRendering.store(false);

            // Drain this iteration's autorelease pool AFTER commit (the
            // command buffer / drawable are retained by the queue until
            // they complete, so releasing the pool here is safe).
            pool->release();

#ifdef RENDERER_IS_THREAD
        } // while loop
#endif
    }
    catch (const std::exception& e)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR,
            L"[MetalRenderer::RenderFrame] Exception: " +
            std::wstring(e.what(), e.what() + std::strlen(e.what())));
        threadManager.threadVars.bIsRendering.store(false);
    }

    threadManager.threadVars.bIsRendering.store(false);
}

// (file continues below — #endif // __USE_METAL__ closes at the end of the file)

// ---------------------------------------------------------------------------------------------------------------
// Phase C native Metal 2D blits
//
// Blits are issued from RenderPlatformOverlay(), which runs BEFORE the main
// render pass begins, so they cannot draw immediately: each body below
// validates its arguments, resolves the texture index to the live
// MTL::Texture*, and appends one quad to a per-frame queue via
// EnqueueMetalBlit().  ReplayQueued2DBlits() draws the queue inside the
// pass.  Behaviour mirrors the Windows D2D reference and the Linux Vulkan
// reference (linux-vulkan-render.cpp): zoom clamped 0-0.75 with a float
// centre crop (never rounded, so the zoom glides without 1-pixel stutter);
// scrolling is a two-part wrapped split (the 2D sampler in
// CreateTextureFromRGBA is REPEAT, but the split is the safe path either
// way and matches Windows); atlas tiles are row-major with the out-of-range
// guard.  Positions stay unit-quad 0..1 in the vertex data, so the existing
// 2D vertex shader and 7-float push-constant layout work unchanged — the
// source sub-rect is baked into the per-vertex UVs.
//
// Draw cost note: the 2D pipeline is a triangle strip with per-quad push
// constants (dest rect), so each queued quad is its own drawPrimitives(4) —
// no descriptor sets on Metal, just a texture rebind per distinct texture.
// A single-draw batched triangle-list pipeline is a follow-up if draw-call
// overhead ever matters; the tilemap worst case (~8,540 quads at
// 1920x1080/16px) fits the queue cap.
// ---------------------------------------------------------------------------------------------------------------

// Lazily create the per-frame-in-flight dynamic vertex buffers for the
// queued blit quads (Shared storage, persistently mapped).  Called from the
// replay step, so no blit ever allocates per frame — the buffers grow on
// demand (4096 quads start, doubled when a frame needs more) and are never
// shrunk.
void MetalRenderer::EnsureMetalBlitBuffers()
{
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device) return;

    const uint32_t wantQuads = 4096;
    const size_t wantBytes = static_cast<size_t>(wantQuads) * 4 * sizeof(MetalQuadVertex);
    for (uint32_t f = 0; f < METAL_MAX_FRAMES_IN_FLIGHT; ++f)
    {
        MetalFrameData& fd = m_frames[f];
        if (fd.blitVertexBuffer && fd.blitVertexCapacity >= wantQuads * 4) continue;
        if (fd.blitVertexBuffer) { static_cast<MTL::Buffer*>(fd.blitVertexBuffer)->release(); fd.blitVertexBuffer = nullptr; fd.blitVertexBufferMapped = nullptr; }
        fd.blitVertexBuffer = device->newBuffer(wantBytes, MTL::ResourceStorageModeShared);
        fd.blitVertexBufferMapped = fd.blitVertexBuffer
            ? static_cast<MTL::Buffer*>(fd.blitVertexBuffer)->contents() : nullptr;
        fd.blitVertexCapacity = wantQuads * 4;
    }
}

// Perspective texture quad: a 4 x 4 grid of warped blits whose corners follow the projective map.
bool MetalRenderer::DrawTextureQuad(int textureId, const Vector2* quad, float u0, float v0, float u1, float v1)
{
    if (!quad || textureId < 0 || textureId >= MAX_TEXTURE_BUFFERS || !m_textures2D[textureId].texture) return false;
    std::vector<MetalBlitQuad>& queue = m_drawToBackground ? m_blitQueueBg : m_blitQueue;
    constexpr int kN = 4;
    if (queue.size() + kN * kN > kMetalBlitMaxQuads) return false;
    float m[8];
    QuadHomography(quad, m);
    for (int j = 0; j < kN; ++j)
        for (int i = 0; i < kN; ++i)
        {
            const float s0 = static_cast<float>(i) / kN, s1 = static_cast<float>(i + 1) / kN;
            const float t0 = static_cast<float>(j) / kN, t1 = static_cast<float>(j + 1) / kN;
            MetalBlitQuad q{};
            q.texture = m_textures2D[textureId].texture;
            q.dw = 1.0f; q.dh = 1.0f;
            q.u0 = u0 + (u1 - u0) * s0; q.u1 = u0 + (u1 - u0) * s1;
            q.v0 = v0 + (v1 - v0) * t0; q.v1 = v0 + (v1 - v0) * t1;
            q.background = m_drawToBackground;
            q.warped = true;
            const float cs[4] = { s0, s1, s0, s1 }, ct[4] = { t0, t0, t1, t1 };
            for (int k = 0; k < 4; ++k)
            {
                const float w = m[6] * cs[k] + m[7] * ct[k] + 1.0f;
                q.px[k] = (m[0] * cs[k] + m[1] * ct[k] + m[2]) / w;
                q.py[k] = (m[3] * cs[k] + m[4] * ct[k] + m[5]) / w;
            }
            queue.push_back(q);
        }
    return true;
}

bool MetalRenderer::LoadSlotImage(int slot, const std::wstring& assetName)
{
    return LoadTexture(slot, assetName, true);                      // Metal prefixes AssetsDir itself
}

void MetalRenderer::EnqueueMetalBlit(int texIndex, float dx, float dy, float dw, float dh,
                                     float u0, float v0, float u1, float v1,
                                     float r, float g, float b, float a)
{
    if (!m_device || dw <= 0.0f || dh <= 0.0f) return;
    if (texIndex < 0 || texIndex >= MAX_TEXTURE_BUFFERS) return;
    void* tex = m_textures2D[texIndex].texture;
    if (!tex) return;
    EnqueueMetalBlitTexture(tex, dx, dy, dw, dh, u0, v0, u1, v1, r, g, b, a);
}

void MetalRenderer::EnqueueMetalBlitTexture(void* texture, float dx, float dy, float dw, float dh,
                                            float u0, float v0, float u1, float v1,
                                            float r, float g, float b, float a)
{
    if (!m_device || !texture || dw <= 0.0f || dh <= 0.0f) return;
    std::vector<MetalBlitQuad>& queue = m_drawToBackground ? m_blitQueueBg : m_blitQueue;
    if (queue.size() >= kMetalBlitMaxQuads)
    {
        ++m_blitDropped;
        if (m_blitDropped == 1 || (m_blitDropped % 600) == 0)
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"[MetalRenderer] Blit queue full — dropping 2D blits (" +
                std::to_wstring(m_blitDropped) + L" dropped so far)");
        return;
    }
    MetalBlitQuad q{};
    q.texture = texture;
    q.dx = dx; q.dy = dy; q.dw = dw; q.dh = dh;
    q.u0 = u0; q.v0 = v0; q.u1 = u1; q.v1 = v1;
    q.r = r; q.g = g; q.b = b; q.a = a;
    q.background = m_drawToBackground;
    queue.push_back(q);
}

// Draw one queued queue inside the main render pass.  Uploads the quads as
// 4-vert triangle-strip quads into the current frame-in-flight dynamic
// vertex buffer, binds the 2D pipeline, and draws each quad with its own
// push constants (screen size, dest rect, opacity 1 — alpha travels in the
// vertex colour).  The background replay clears only the background queue;
// the overlay replay clears both, so no quad ever survives into the next
// frame.
void MetalRenderer::ReplayQueued2DBlits(void* encoder, bool background)
{
    std::vector<MetalBlitQuad>& queue = background ? m_blitQueueBg : m_blitQueue;
    if (queue.empty())
    {
        if (!background) m_blitQueueBg.clear();
        return;
    }
    if (!m_device || !m_2dPipeline || !encoder)
    {
        queue.clear();
        if (!background) m_blitQueueBg.clear();
        return;
    }
    EnsureMetalBlitBuffers();
    MetalFrameData& fd = m_frames[m_currentFrame];
    if (!fd.blitVertexBuffer || !fd.blitVertexBufferMapped)
    {
        queue.clear();
        if (!background) m_blitQueueBg.clear();
        return;
    }

    // Grow the per-frame blit vertex buffer if this frame needs more quads
    // than it holds (doubled capacity, recreated — rare; the 4096-quad
    // start covers the tilemap worst case).
    if (queue.size() * 4 > fd.blitVertexCapacity)
    {
        MTL::Device* device = static_cast<MTL::Device*>(m_device);
        const uint32_t wantVerts = static_cast<uint32_t>(queue.size()) * 4;
        const size_t wantBytes = static_cast<size_t>(wantVerts) * sizeof(MetalQuadVertex);
        static_cast<MTL::Buffer*>(fd.blitVertexBuffer)->release();
        fd.blitVertexBuffer = device->newBuffer(wantBytes, MTL::ResourceStorageModeShared);
        fd.blitVertexBufferMapped = fd.blitVertexBuffer
            ? static_cast<MTL::Buffer*>(fd.blitVertexBuffer)->contents() : nullptr;
        fd.blitVertexCapacity = wantVerts;
        if (!fd.blitVertexBufferMapped)
        {
            queue.clear();
            if (!background) m_blitQueueBg.clear();
            return;
        }
    }

    MetalQuadVertex* verts = static_cast<MetalQuadVertex*>(fd.blitVertexBufferMapped);
    for (size_t i = 0; i < queue.size(); ++i)
    {
        const MetalBlitQuad& q = queue[i];
        MetalQuadVertex* v = &verts[i * 4];
        // Unit-quad positions (0..1) with the source sub-rect baked into the
        // UVs — the vertex shader maps position through the push constants.
        v[0] = { 0.0f, 0.0f, q.u0, q.v0, q.r, q.g, q.b, q.a };
        v[1] = { 1.0f, 0.0f, q.u1, q.v0, q.r, q.g, q.b, q.a };
        v[2] = { 0.0f, 1.0f, q.u0, q.v1, q.r, q.g, q.b, q.a };
        v[3] = { 1.0f, 1.0f, q.u1, q.v1, q.r, q.g, q.b, q.a };
        if (q.warped)
            for (int k = 0; k < 4; ++k) { v[k].px = q.px[k]; v[k].py = q.py[k]; }
    }

    MTL::RenderCommandEncoder* enc = static_cast<MTL::RenderCommandEncoder*>(encoder);
    enc->setRenderPipelineState(static_cast<MTL::RenderPipelineState*>(m_2dPipeline));
    enc->setDepthStencilState(static_cast<MTL::DepthStencilState*>(m_depthStencilStateNoWrite));
    enc->setVertexBuffer(static_cast<MTL::Buffer*>(fd.blitVertexBuffer), 0, 0);
    if (m_samplerLinear) enc->setFragmentSamplerState(static_cast<MTL::SamplerState*>(m_samplerLinear), 0);

    // One texture bind per distinct texture in this replay, cached locally
    // (16 slots — more distinct textures fall back to rebinding per quad).
    void* bound[16] = {};
    uint32_t boundCount = 0;
    for (size_t i = 0; i < queue.size(); ++i)
    {
        const MetalBlitQuad& q = queue[i];
        bool alreadyBound = false;
        for (uint32_t b = 0; b < boundCount; ++b)
            if (bound[b] == q.texture) { alreadyBound = true; break; }
        if (!alreadyBound)
        {
            enc->setFragmentTexture(static_cast<MTL::Texture*>(q.texture), 0);
            if (boundCount < 16) bound[boundCount++] = q.texture;
        }
        // Push constants are the existing 7 floats; opacity stays 1.0 and
        // the quad alpha travels in the vertex colour (see MetalBlitQuad).
        const float pc[7] = {
            static_cast<float>(m_renderTargetWidth),
            static_cast<float>(m_renderTargetHeight),
            q.dx, q.dy, q.dw, q.dh,
            1.0f
        };
        enc->setVertexBytes(pc, sizeof(pc), 1);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(i * 4), NS::UInteger(4));
    }

    queue.clear();
    if (!background) m_blitQueueBg.clear();
}

// ---------------------------------------------------------------------------------------------------------------
// RenderIntroMovie — implemented in the core (not per-platform): the
// Apple movie backend (apple-movieplayer.mm) delivers RGBA frames through
// the shared MoviePlayer API, exactly like the Android MediaCodec backend.
//
// The frame is copied into the CPU overlay buffer (RGBA8, matching the
// Metal overlay texture) and uploaded by UploadPlatformOverlays() right
// after RenderPlatformOverlay() returns.  Called from the per-platform
// RenderPlatformOverlay() during SCENE_INTRO / SCENE_INTRO_MOVIE (and
// during paused gameplay playback).
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::RenderIntroMovie()
{
    if (!moviePlayer.IsPlaying() && !(gameplayPlaybackActive && moviePlayer.IsPaused())) return;

    // Advance the decoder and audio pipeline (mirrors Windows Vulkan /
    // OpenGL RenderIntroMovie). Without this the AVFoundation reader never
    // advances, never reaches EOF, IsPlaying() stays true forever, and the
    // main-loop transition out of SCENE_INTRO_MOVIE (main.cpp, requires
    // !moviePlayer.IsPlaying()) never fires.
    moviePlayer.UpdateFrame();

    uint32_t fw = 0, fh = 0;
    const uint8_t* frameData = moviePlayer.GetCurrentFrameRGBA(fw, fh);
    if (!frameData || fw == 0 || fh == 0) return;
    if (m_overlayWidth == 0 || m_overlayHeight == 0 || m_overlayCpu.empty()) return;

    // One-time diagnostic: the frame size the decoder actually delivers vs
    // the overlay size.  AVAssetReader does not scale, so the Apple backend
    // delivers the native video size and this function scales into the
    // overlay below (test1.mp4 is 1280x720 vs the 800x600 overlay).
    static bool s_movieSizeLogged = false;
    if (!s_movieSizeLogged)
    {
        s_movieSizeLogged = true;
        debug.logLevelMessage(LogLevel::LOG_INFO,
            L"[MetalRenderer] RenderIntroMovie: frame " + std::to_wstring(fw) + L"x" + std::to_wstring(fh) +
            L", overlay " + std::to_wstring(m_overlayWidth) + L"x" + std::to_wstring(m_overlayHeight));
    }

    if (fw == m_overlayWidth && fh == m_overlayHeight)
    {
        // Exact-match fast path — copy the RGBA frame as-is (the overlay
        // texture is RGBA8Unorm, matching the decoder's RGBA output).
        std::memcpy(m_overlayCpu.data(), frameData,
                    static_cast<size_t>(m_overlayWidth) * m_overlayHeight * 4);
    }
    else
    {
        // Dimension gate fix (Phase C, 25 Nov 2026): the old code uploaded
        // ONLY on an exact size match, so a 1280x720 movie on an 800x600
        // overlay dropped EVERY frame and the screen stayed black. Scale
        // the decoded RGBA frame into the overlay buffer instead
        // (nearest-neighbour: cheap, no extra dependency, fine for a
        // full-screen movie frame at these sizes).
        for (uint32_t y = 0; y < m_overlayHeight; ++y)
        {
            uint32_t sy = y * fh / m_overlayHeight;
            const uint8_t* srcRow = frameData + static_cast<size_t>(sy) * fw * 4;
            uint8_t* dstRow = m_overlayCpu.data() + static_cast<size_t>(y) * m_overlayWidth * 4;
            for (uint32_t x = 0; x < m_overlayWidth; ++x)
            {
                uint32_t sx = x * fw / m_overlayWidth;
                std::memcpy(dstRow + static_cast<size_t>(x) * 4, srcRow + static_cast<size_t>(sx) * 4, 4);
            }
        }
    }
    m_overlayDirty = true;

    // Company logo overlay at half size, bottom-left corner (mirrors
    // Windows Vulkan RenderIntroMovie) — now a queued blit, replayed
    // inside the pass with the overlay queue.
    if (!gameplayPlaybackActive)
    {
        int logoIdx = static_cast<int>(BlitObj2DIndexType::IMG_COMPANYLOGO);
        if (logoIdx >= 0 && logoIdx < MAX_TEXTURE_BUFFERS && m_textures2D[logoIdx].isValid)
        {
            int halfW = static_cast<int>(m_textures2D[logoIdx].width) / 2;
            int halfH = static_cast<int>(m_textures2D[logoIdx].height) / 2;
            // Metal has no Blit2DObjectToSize (DX11-only member): the
            // Metal equivalent is Blit2DObjectToSizeWithAlpha with
            // alpha 1.0 (opaque, same as the DX11 call it mirrors).
            Blit2DObjectToSizeWithAlpha(BlitObj2DIndexType::IMG_COMPANYLOGO, 0, iOrigHeight - halfH, halfW, halfH, 1.0f);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// PlanarPlanMetal - registers every reflector's plane for this frame and decides whether the planar array is
// active (see "Planar Reflections" in Lights.h).  Runs BEFORE RenderShadowPassMetal so the ShadowBuffer UBO
// written there already carries the planes.
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::PlanarPlanMetal()
{
    PlanarBeginPlan();

    if (config.myConfig.planarEnabled && m_planarTexture &&
        threadManager.threadVars.bLoaderTaskFinished.load())
    {
        const glm::vec3 cp = myCamera.GetPosition();
        const float camPos[3] = { cp.x, cp.y, cp.z };
        for (int i = 0; i < MAX_SCENE_MODELS; ++i)
        {
            Model& m = scene.scene_models[i];
            m.m_modelInfo.planarPlaneIndex = -1;
            if (!m.m_isLoaded || m.bIsDestroyed || m.m_modelInfo.bIsTransformProxy || m.m_modelInfo.bIsTransformOnly) continue;
            if (!ModelIsPlanarReflector(m.m_modelInfo)) continue;

            std::array<float, 16> w{};
            MetalShadowWorldMatrix(m, w.data());
            const float one[3] = { 1.0f, 1.0f, 1.0f };                          // scale already in world
            ModelPlanarRegister(m.m_modelInfo, w.data(), one, camPos);
        }
    }

    PlanarFrameBegin(m_planarTexture != nullptr,
                     static_cast<float>(m_renderTargetWidth), static_cast<float>(m_renderTargetHeight));
}

// ---------------------------------------------------------------------------------------------------------------
// RenderShadowPassMetal — shadow depth passes, recorded BEFORE the main render pass begins
// (Metal render passes cannot nest).  Plans against lightsManager.GetAllLights(): RenderGamePlay
// uploads the same map in the same order (AnimateLights changes values, not order), so
// lightShadowInfo[i] lines up with globalLights[i].  Always writes this frame's ShadowBuffer UBO.
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::RenderShadowPassMetal(void* commandBuffer, float deltaTime)
{
    MTL::CommandBuffer* cmd = static_cast<MTL::CommandBuffer*>(commandBuffer);

    // Scene reflection probe first: it uploads the CPU sky cube (CPU side,
    // outside any render pass) and publishes g_reflectionFrame, which
    // ShadowPackGPU copies into this frame's ShadowBuffer below.
    UpdateReflectionProbeMetal(cmd, deltaTime);

    m_shadowFrame.enabled = false;
    m_shadowFrame.views.clear();

    // Per-caster world matrices (same order as the local caster lists).
    std::vector<std::array<float, 16>> casterWorld;
    std::vector<ShadowCaster> shadowCasters;
    std::vector<int> shadowCasterModels;

    if (m_shadowResourcesReady && m_shadowPipeline &&
        threadManager.threadVars.bLoaderTaskFinished.load())
    {
        const std::vector<LightStruct> lights = lightsManager.GetAllLights();

        for (int i = 0; i < MAX_SCENE_MODELS; ++i)
        {
            Model& m = scene.scene_models[i];
            if (!m.m_isLoaded || m.bIsDestroyed) continue;
            ModelInfo& mi = m.m_modelInfo;
            if (mi.bIsTransformProxy || mi.bIsTransformOnly || !mi.castShadows) continue;
            if (!EnsureMetalModelBuffers(m)) continue;
            const MetalModelBuffers& mb = m_metalModelBuffers[&m];
            if (!mb.uploaded || !mb.vertexBuffer || !mb.indexBuffer || mi.indices.empty()) continue;
            if (!ModelComputeShadowBounds(mi)) continue;

            std::array<float, 16> w{};
            MetalShadowWorldMatrix(m, w.data());
            const float one[3] = { 1.0f, 1.0f, 1.0f };                         // scale already in world
            ShadowCaster c{};
            ShadowMakeWorldSphere(mi.shadowBoundsCenter, mi.shadowBoundsRadius, one, w.data(), c);
            shadowCasters.push_back(c);
            shadowCasterModels.push_back(i);
            casterWorld.push_back(w);
        }

        const glm::vec3 cp = myCamera.GetPosition();
        const float camPos[3] = { cp.x, cp.y, cp.z };
        BuildShadowFrame(lights, shadowCasters, camPos, m_shadowFrame);
    }

    if (m_shadowFrame.enabled && cmd)
    {
        struct ShadowPC { float worldLightVP[16]; float scale[4]; } pc{};
        pc.scale[0] = pc.scale[1] = pc.scale[2] = pc.scale[3] = 1.0f;

        for (const ShadowView& view : m_shadowFrame.views)
        {
            const bool isDir = (view.target == SHADOW_TARGET_DIRECTIONAL);
            MTL::Texture* depthTex = static_cast<MTL::Texture*>(isDir ? m_shadowDirTexture : m_shadowLocalTexture);
            const uint32_t size = static_cast<uint32_t>(isDir ? m_shadowDirSize : m_shadowLocalSize);
            if (!depthTex) continue;

            // Depth-only render pass into the directional texture (slice 0)
            // or one slice of the local array.
            MTL::RenderPassDescriptor* rpd = MTL::RenderPassDescriptor::renderPassDescriptor();
            MTL::RenderPassDepthAttachmentDescriptor* depthAtt = rpd->depthAttachment();
            depthAtt->setTexture(depthTex);
            if (!isDir) depthAtt->setSlice(static_cast<NS::UInteger>(view.target));
            depthAtt->setLoadAction(MTL::LoadActionClear);
            depthAtt->setClearDepth(1.0);
            depthAtt->setStoreAction(MTL::StoreActionStore);

            MTL::RenderCommandEncoder* enc = cmd->renderCommandEncoder(rpd);
            enc->setRenderPipelineState(static_cast<MTL::RenderPipelineState*>(m_shadowPipeline));
            enc->setDepthStencilState(static_cast<MTL::DepthStencilState*>(m_depthStencilStateShadow));
            enc->setCullMode(MTL::CullModeNone);                    // single-sided geometry still casts
            enc->setFrontFacingWinding(MTL::WindingCounterClockwise);
            enc->setViewport(MTL::Viewport{ 0.0, 0.0, static_cast<double>(size), static_cast<double>(size), 0.0, 1.0 });
            enc->setScissorRect(MTL::ScissorRect{ 0, 0, static_cast<NS::UInteger>(size), static_cast<NS::UInteger>(size) });

            for (size_t c = 0; c < shadowCasters.size(); ++c)
            {
                if (!ShadowViewAffectsCaster(view, shadowCasters[c])) continue;
                ModelInfo& mi = scene.scene_models[shadowCasterModels[c]].m_modelInfo;

                // Raw row-major push; MSL reads column-major = transpose = column-vector form.
                ShadowMat4Mul(casterWorld[c].data(), view.viewProj, pc.worldLightVP);
                enc->setVertexBytes(&pc, sizeof(pc), 1);

                const MetalModelBuffers& mb = m_metalModelBuffers[&scene.scene_models[shadowCasterModels[c]]];
                enc->setVertexBuffer(static_cast<MTL::Buffer*>(mb.vertexBuffer), 0, 0);
                enc->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, static_cast<NS::UInteger>(mi.indices.size()),
                                           MTL::IndexTypeUInt32, static_cast<MTL::Buffer*>(mb.indexBuffer), 0);
            }

            enc->endEncoding();
            // NOTE: rpd is autoreleased into RenderFrame's per-iteration
            // NS::AutoreleasePool — do NOT release it here.
        }
    }

    // This frame's ShadowBuffer UBO (fragment buffer 1) - raw row-major for MSL.
    MetalFrameData& fd = m_frames[m_currentFrame];
    if (fd.shadowBufferMapped)
    {
        ShadowBufferData sb;
        ShadowPackGPU(m_shadowFrame, false, sb);
        std::memcpy(fd.shadowBufferMapped, &sb, sizeof(ShadowBufferData));

        // Copy with planar reflections off for the mirror + capture passes.
        if (fd.shadowBufferMirrorMapped)
        {
            sb.planarParams[0] = 0.0f;
            std::memcpy(fd.shadowBufferMirrorMapped, &sb, sizeof(ShadowBufferData));
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// RenderPlanarPassMetal - planar reflection mirror renders (see "Planar Reflections" in Lights.h).
// Recorded BEFORE the main render pass.  For each plane: draws every non-reflector model through that plane's
// mirrored camera into its array layer with the main 3D pipeline.  The mirror pass binds the mirror copy of
// the ShadowBuffer (planarParams[0] = 0) — see DrawModelsMetal.  Runs after RenderShadowPassMetal
// (ShadowBuffer UBO + shadow maps ready).
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::RenderPlanarPassMetal(void* commandBuffer, float deltaTime)
{
    (void)deltaTime;
    MTL::CommandBuffer* cmd = static_cast<MTL::CommandBuffer*>(commandBuffer);
    if (!g_planarFrame.active || !g_planarFrame.renderThisFrame) return;
    if (!m_planarTexture || !m_3dPipeline || !cmd) return;

    const glm::vec3 camPos = myCamera.GetPosition();
    const glm::mat4 view   = myCamera.GetViewMatrix();
    const glm::mat4 proj   = myCamera.GetProjectionMatrix();
    const float camArr[3]  = { camPos.x, camPos.y, camPos.z };

    for (int plane = 0; plane < g_planarFrame.planeCount; ++plane)
    {
        // Mirrored camera (glm bytes == row-vector float[16]; Metal depth is [0,1]).
        float mv[16], mp[16], rcam[3];
        PlanarBuildCamera(glm::value_ptr(view), glm::value_ptr(proj), camArr,
                          g_planarFrame.planes[plane].n, g_planarFrame.planes[plane].d, true, mv, mp, rcam);
        glm::mat4 mirrorView, mirrorProj;
        std::memcpy(glm::value_ptr(mirrorView), mv, sizeof(mv));
        std::memcpy(glm::value_ptr(mirrorProj), mp, sizeof(mp));

        MTL::RenderPassDescriptor* rpd = MTL::RenderPassDescriptor::renderPassDescriptor();
        MTL::RenderPassColorAttachmentDescriptor* colorAtt = rpd->colorAttachments()->object(0);
        colorAtt->setTexture(static_cast<MTL::Texture*>(m_planarTexture));
        colorAtt->setSlice(static_cast<NS::UInteger>(plane));
        colorAtt->setLoadAction(MTL::LoadActionClear);
        colorAtt->setClearColor(MTL::ClearColor::Make(0.0, 0.0, 0.0, 1.0));
        colorAtt->setStoreAction(MTL::StoreActionStore);
        MTL::RenderPassDepthAttachmentDescriptor* depthAtt = rpd->depthAttachment();
        depthAtt->setTexture(static_cast<MTL::Texture*>(m_planarDepthTexture));
        depthAtt->setLoadAction(MTL::LoadActionClear);
        depthAtt->setClearDepth(1.0);
        depthAtt->setStoreAction(MTL::StoreActionDontCare);

        MTL::RenderCommandEncoder* enc = cmd->renderCommandEncoder(rpd);
        enc->setViewport(MTL::Viewport{ 0.0, 0.0, static_cast<double>(m_planarW), static_cast<double>(m_planarH), 0.0, 1.0 });
        enc->setScissorRect(MTL::ScissorRect{ 0, 0, static_cast<NS::UInteger>(m_planarW), static_cast<NS::UInteger>(m_planarH) });
        enc->setRenderPipelineState(static_cast<MTL::RenderPipelineState*>(Main3DPipeline()));
        enc->setDepthStencilState(static_cast<MTL::DepthStencilState*>(m_depthStencilState));
        enc->setCullMode(MTL::CullModeNone);
        enc->setFrontFacingWinding(MTL::WindingCounterClockwise);
        DrawModelsMetal(enc, mirrorView, mirrorProj, glm::vec3(rcam[0], rcam[1], rcam[2]), plane);

        enc->endEncoding();
        // NOTE: rpd is autoreleased into RenderFrame's per-iteration
        // NS::AutoreleasePool — do NOT release it here.
    }
    g_planarFrame.hasImage = true;
}

// ---------------------------------------------------------------------------------------------------------------
// RenderReflectionCaptureMetal - live scene capture (see "Live scene capture" in Lights.h).
// Captures ONE face of the capture cube per frame: the converted sky face is copied in as the background
// (staging buffer -> texture via a blit encoder), every model is drawn over it with a 90 degree camera at
// the capture point using the mirror ShadowBuffer (sky probe at texture 8, planar off), and after the
// sixth face the mip chain is rebuilt with generateMipmaps().  Recorded outside any render pass, after
// RenderShadowPassMetal + RenderPlanarPassMetal.
// ---------------------------------------------------------------------------------------------------------------
void MetalRenderer::RenderReflectionCaptureMetal(void* commandBuffer, float deltaTime)
{
    MTL::CommandBuffer* cmd = static_cast<MTL::CommandBuffer*>(commandBuffer);
    if (!g_reflectionFrame.active || !config.myConfig.reflectionLive || m_capFailed || !m_capTexture ||
        m_reflProbe.size != m_reflSize || m_reflUploadedVersion == 0 ||
        !m_capStagingMapped || !m_3dPipeline ||
        !threadManager.threadVars.bLoaderTaskFinished.load())
    {
        g_reflectionCapture.ready = false;
        return;
    }

    const glm::vec3 cp = myCamera.GetPosition();
    const float camPos[3] = { cp.x, cp.y, cp.z };
    int  face = 0;
    bool lastFace = false;
    if (!ReflectionCaptureNext(deltaTime, camPos, face, lastFace))
        return;

    const uint32_t size = static_cast<uint32_t>(m_capSize);
    const uint32_t mips = static_cast<uint32_t>(m_reflMips);

    // ---- Sky mip 0 converted to the swapchain format (channel order + sRGB encode), refreshed when the sky changed ----
    if (m_capSkyConvVersion != m_reflProbe.version)
    {
        static float s_srgbLut[256];
        static bool  s_srgbInit = false;
        if (!s_srgbInit)
        {
            for (int i = 0; i < 256; ++i)
            {
                const float c = i / 255.0f;
                const float e = (c <= 0.0031308f) ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
                s_srgbLut[i] = std::clamp(e, 0.0f, 1.0f) * 255.0f;
            }
            s_srgbInit = true;
        }
        for (int f = 0; f < 6; ++f)
        {
            const std::vector<uint8_t>& src = m_reflProbe.data[f][0];
            std::vector<uint8_t>& dst = m_capSkyConv[f];
            dst.resize(src.size());
            for (size_t px = 0; px + 3 < src.size(); px += 4)
            {
                uint8_t c[3] = { src[px], src[px + 1], src[px + 2] };
                if (m_capSRGB) for (int k = 0; k < 3; ++k) c[k] = static_cast<uint8_t>(s_srgbLut[c[k]] + 0.5f);
                dst[px]     = m_capBGR ? c[2] : c[0];
                dst[px + 1] = c[1];
                dst[px + 2] = m_capBGR ? c[0] : c[2];
                dst[px + 3] = 255;
            }
        }
        m_capSkyConvVersion = m_reflProbe.version;
    }
    const std::vector<uint8_t>& skyFace = m_capSkyConv[face];
    if (skyFace.size() < static_cast<size_t>(size) * size * 4u)
        return;
    std::memcpy(m_capStagingMapped, skyFace.data(), static_cast<size_t>(size) * size * 4u);

    // ---- 1. sky face -> capture face (mip 0) ----
    // Blit encoder: staging buffer -> cube face.  No layout barriers on
    // Metal — the blit encoder orders after the previous use of the face
    // in the same command buffer.
    if (cmd)
    {
        MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
        blit->copyFromBuffer(static_cast<MTL::Buffer*>(m_capStagingBuffer), 0,
                             static_cast<NS::UInteger>(size) * 4, static_cast<NS::UInteger>(size) * size * 4,
                             MTL::Size(size, size, 1), static_cast<MTL::Texture*>(m_capTexture),
                             static_cast<NS::UInteger>(face), 0, MTL::Origin(0, 0, 0));
        blit->endEncoding();
    }

    // ---- 2. models over it ----
    float v[16], p[16];
    const float nearZ = std::max(static_cast<float>(config.myConfig.nearPlane), 0.05f);
    const float farZ  = std::max(static_cast<float>(config.myConfig.farPlane), nearZ + 1.0f);
    // Metal depth is [0,1] (zeroToOne = true) and the render-target row
    // order matches the cube table's (flipY = true) — same as Vulkan.
    // Cull modes must be off while capturing (the face camera reverses
    // the winding) — the 3D pipeline is already cull-none.
    ReflectionCaptureFaceCamera(face, g_reflectionCapture.origin, nearZ, farZ, true, true, v, p);
    glm::mat4 capView, capProj;
    std::memcpy(glm::value_ptr(capView), v, sizeof(v));
    std::memcpy(glm::value_ptr(capProj), p, sizeof(p));

    if (cmd)
    {
        MTL::RenderPassDescriptor* rpd = MTL::RenderPassDescriptor::renderPassDescriptor();
        MTL::RenderPassColorAttachmentDescriptor* colorAtt = rpd->colorAttachments()->object(0);
        colorAtt->setTexture(static_cast<MTL::Texture*>(m_capTexture));
        colorAtt->setSlice(static_cast<NS::UInteger>(face));
        colorAtt->setLoadAction(MTL::LoadActionLoad);           // keep the sky face copied in above
        colorAtt->setStoreAction(MTL::StoreActionStore);
        MTL::RenderPassDepthAttachmentDescriptor* depthAtt = rpd->depthAttachment();
        depthAtt->setTexture(static_cast<MTL::Texture*>(m_capDepthTexture));
        depthAtt->setLoadAction(MTL::LoadActionClear);
        depthAtt->setClearDepth(1.0);
        depthAtt->setStoreAction(MTL::StoreActionDontCare);

        MTL::RenderCommandEncoder* enc = cmd->renderCommandEncoder(rpd);
        enc->setViewport(MTL::Viewport{ 0.0, 0.0, static_cast<double>(size), static_cast<double>(size), 0.0, 1.0 });
        enc->setScissorRect(MTL::ScissorRect{ 0, 0, static_cast<NS::UInteger>(size), static_cast<NS::UInteger>(size) });
        enc->setRenderPipelineState(static_cast<MTL::RenderPipelineState*>(Main3DPipeline()));
        enc->setDepthStencilState(static_cast<MTL::DepthStencilState*>(m_depthStencilState));
        enc->setCullMode(MTL::CullModeNone);
        enc->setFrontFacingWinding(MTL::WindingCounterClockwise);
        DrawModelsMetal(enc, capView, capProj,
                        glm::vec3(g_reflectionCapture.origin[0], g_reflectionCapture.origin[1], g_reflectionCapture.origin[2]),
                        MAX_PLANAR_PLANES + face);
        enc->endEncoding();
        // NOTE: rpd is autoreleased into RenderFrame's per-iteration
        // NS::AutoreleasePool — do NOT release it here.
    }

    // ---- 3. last face: rebuild mips 1.. from mip 0 ----
    if (lastFace)
    {
        if (mips > 1 && cmd)
        {
            MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
            blit->generateMipmaps(static_cast<MTL::Texture*>(m_capTexture));
            blit->endEncoding();
        }
        g_reflectionCapture.ready = true;
    }
}

#endif // __USE_METAL__
