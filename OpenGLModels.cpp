// ============================================================================
// OpenGLModels.cpp — OpenGL model resource implementation
//
// Implements OpenGLModelUtils helpers and OpenGLModelBuffers methods.
// Texture loading uses stb_image (header-only; included inline below).
// ============================================================================

#include "Includes.h"

#if defined(__USE_OPENGL__)

#include "OpenGLModels.h"
#include "Models.h"
#include "Debug.h"
#include "Configuration.h"

extern Debug debug;

// ---------------------------------------------------------------------------
// stb_image — single-file image loader used for texture loading.
// Define STB_IMAGE_IMPLEMENTATION in exactly one .cpp file.
// ---------------------------------------------------------------------------
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO          // use memory interface only — we do our own file I/O
#pragma warning(push)
#pragma warning(disable: 4244 4267 4996)
#if __has_include(<stb_image.h>)
    #include <stb_image.h>
#elif __has_include("stb_image.h")
    #include "stb_image.h"
#else
    // stb_image not found — WIC is used as a fallback on Windows.
    #define STBI_NOT_AVAILABLE
#endif
#pragma warning(pop)

// Windows Imaging Component (WIC) — used as fallback decoder when stb_image is unavailable.
#if defined(STBI_NOT_AVAILABLE) && defined(PLATFORM_WINDOWS)
    #include <wincodec.h>
    #pragma comment(lib, "windowscodecs.lib")
    #define OGL_USE_WIC_FALLBACK
#endif

#include <fstream>
#include <sstream>
#include <filesystem>
#include <vector>

// ============================================================================
// OpenGLModelUtils implementation
// ============================================================================
namespace OpenGLModelUtils
{
    GLuint CreateGLTexture(uint32_t width, uint32_t height,
                           const uint8_t* rgbaPixels, bool generateMipmaps)
    {
        if (!rgbaPixels || width == 0 || height == 0)
            return 0;

        GLuint texID = 0;
        glGenTextures(1, &texID);
        glBindTexture(GL_TEXTURE_2D, texID);

        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
                     (GLsizei)width, (GLsizei)height,
                     0, GL_RGBA, GL_UNSIGNED_BYTE, rgbaPixels);

        if (generateMipmaps)
            glGenerateMipmap(GL_TEXTURE_2D);

        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                        generateMipmaps ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

        glBindTexture(GL_TEXTURE_2D, 0);
        return texID;
    }

    GLuint LoadGLTextureFromFile(const std::wstring& path)
    {
#if defined(OGL_USE_WIC_FALLBACK)
        // Decode via WIC on Windows when stb_image is unavailable.
        if (!std::filesystem::exists(path))
            return 0;
        IWICImagingFactory*    wicFac  = nullptr;
        IWICBitmapDecoder*     decoder = nullptr;
        IWICBitmapFrameDecode* frame   = nullptr;
        IWICFormatConverter*   conv    = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFac));
        if (SUCCEEDED(hr) && wicFac)
            hr = wicFac->CreateDecoderFromFilename(path.c_str(), nullptr,
                     GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
        if (SUCCEEDED(hr) && decoder) hr = decoder->GetFrame(0, &frame);
        if (SUCCEEDED(hr) && frame)   hr = wicFac->CreateFormatConverter(&conv);
        if (SUCCEEDED(hr) && conv)
            hr = conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA,
                                  WICBitmapDitherTypeNone, nullptr, 0.0,
                                  WICBitmapPaletteTypeCustom);
        UINT w = 0, h = 0;
        if (SUCCEEDED(hr)) conv->GetSize(&w, &h);
        std::vector<uint8_t> px;
        if (SUCCEEDED(hr) && w > 0 && h > 0) {
            px.resize((static_cast<size_t>(w) * h) << 2);                          // 4 bytes a pixel: * 4 -> << 2
            hr = conv->CopyPixels(nullptr, w << 2, static_cast<UINT>(px.size()), px.data());
        }
        if (conv)    conv->Release();
        if (frame)   frame->Release();
        if (decoder) decoder->Release();
        if (wicFac)  wicFac->Release();
        if (FAILED(hr) || px.empty()) return 0;
        return CreateGLTexture(w, h, px.data(), true);
#elif defined(STBI_NOT_AVAILABLE)
        (void)path;
        return 0;
#else
        // Convert wstring path to narrow string for stb_image.
        std::string narrowPath(path.begin(), path.end());

        // Load file into memory first (avoids stb stdio dependency).
        std::ifstream file(narrowPath, std::ios::binary | std::ios::ate);
        if (!file.is_open())
        {
            debug.logDebugMessage(LogLevel::LOG_WARNING,
                L"[OpenGLModels] Cannot open texture file: %ls", path.c_str());
            return 0;
        }
        size_t fileSize = (size_t)file.tellg();
        file.seekg(0);
        std::vector<uint8_t> buffer(fileSize);
        file.read(reinterpret_cast<char*>(buffer.data()), (std::streamsize)fileSize);
        file.close();

        return LoadGLTextureFromMemory(buffer.data(), buffer.size());
#endif
    }

    GLuint LoadGLTextureFromMemory(const uint8_t* data, size_t size)
    {
#if defined(OGL_USE_WIC_FALLBACK)
        // Decode via WIC on Windows when stb_image is unavailable.
        IWICImagingFactory*    wicFac  = nullptr;
        IWICStream*            strm    = nullptr;
        IWICBitmapDecoder*     decoder = nullptr;
        IWICBitmapFrameDecode* frame   = nullptr;
        IWICFormatConverter*   conv    = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFac));
        if (SUCCEEDED(hr) && wicFac) hr = wicFac->CreateStream(&strm);
        if (SUCCEEDED(hr) && strm)
            hr = strm->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size));
        if (SUCCEEDED(hr))
            hr = wicFac->CreateDecoderFromStream(strm, nullptr,
                     WICDecodeMetadataCacheOnLoad, &decoder);
        if (SUCCEEDED(hr) && decoder) hr = decoder->GetFrame(0, &frame);
        if (SUCCEEDED(hr) && frame)   hr = wicFac->CreateFormatConverter(&conv);
        if (SUCCEEDED(hr) && conv)
            hr = conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA,
                                  WICBitmapDitherTypeNone, nullptr, 0.0,
                                  WICBitmapPaletteTypeCustom);
        UINT w = 0, h = 0;
        if (SUCCEEDED(hr)) conv->GetSize(&w, &h);
        std::vector<uint8_t> px;
        if (SUCCEEDED(hr) && w > 0 && h > 0) {
            px.resize((static_cast<size_t>(w) * h) << 2);                          // 4 bytes a pixel: * 4 -> << 2
            hr = conv->CopyPixels(nullptr, w << 2, static_cast<UINT>(px.size()), px.data());
        }
        if (conv)    conv->Release();
        if (frame)   frame->Release();
        if (decoder) decoder->Release();
        if (strm)    strm->Release();
        if (wicFac)  wicFac->Release();
        if (FAILED(hr) || px.empty()) return 0;
        return CreateGLTexture(w, h, px.data(), true);
#elif defined(STBI_NOT_AVAILABLE)
        (void)data; (void)size;
        return 0;
#else
        int w = 0, h = 0, channels = 0;
        uint8_t* pixels = stbi_load_from_memory(
            data, (int)size, &w, &h, &channels, STBI_rgb_alpha);

        if (!pixels)
        {
            debug.logDebugMessage(LogLevel::LOG_WARNING,
                L"[OpenGLModels] stb_image failed: %hs", stbi_failure_reason());
            return 0;
        }

        GLuint texID = CreateGLTexture((uint32_t)w, (uint32_t)h, pixels, true);
        stbi_image_free(pixels);
        return texID;
#endif
    }

    GLuint CreateSolidColourTexture(const Vector4& colour)
    {
        uint8_t rgba[4] = {
            (uint8_t)(colour.x * 255.0f),
            (uint8_t)(colour.y * 255.0f),
            (uint8_t)(colour.z * 255.0f),
            (uint8_t)(colour.w * 255.0f)
        };
        return CreateGLTexture(1, 1, rgba, false);
    }

    void DeleteGLTexture(GLuint& textureID)
    {
        if (textureID != 0)
        {
            glDeleteTextures(1, &textureID);
            textureID = 0;
        }
    }

    static GLuint CompileShaderStage(const std::string& src, GLenum type)
    {
        GLuint shader = glCreateShader(type);
        const char* srcPtr = src.c_str();
        glShaderSource(shader, 1, &srcPtr, nullptr);
        glCompileShader(shader);

        GLint ok = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok)
        {
            GLint len = 0;
            glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
            std::string log(len, '\0');
            glGetShaderInfoLog(shader, len, nullptr, log.data());
            // Build the wstring directly: the printf-style logger has a fixed 2048
            // buffer and asserts ("Buffer too small") on long GLSL info logs.
            debug.logLevelMessage(LogLevel::LOG_ERROR,
                L"[OpenGLModels] Shader compile error: " +
                std::wstring(log.c_str(), log.c_str() + strlen(log.c_str())));
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    }

    GLuint CreateShaderProgram(const std::string& vertSrc, const std::string& fragSrc)
    {
        GLuint vert = CompileShaderStage(vertSrc, GL_VERTEX_SHADER);
        GLuint frag = CompileShaderStage(fragSrc, GL_FRAGMENT_SHADER);
        if (!vert || !frag)
        {
            glDeleteShader(vert);
            glDeleteShader(frag);
            return 0;
        }

        GLuint prog = glCreateProgram();
        glAttachShader(prog, vert);
        glAttachShader(prog, frag);
        glLinkProgram(prog);

        GLint ok = GL_FALSE;
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok)
        {
            GLint len = 0;
            glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &len);
            std::string log(len, '\0');
            glGetProgramInfoLog(prog, len, nullptr, log.data());
            debug.logLevelMessage(LogLevel::LOG_ERROR,
                L"[OpenGLModels] Program link error: " +
                std::wstring(log.c_str(), log.c_str() + strlen(log.c_str())));
            glDeleteProgram(prog);
            prog = 0;
        }

        glDetachShader(prog, vert);
        glDetachShader(prog, frag);
        glDeleteShader(vert);
        glDeleteShader(frag);
        return prog;
    }

    GLuint CompileShaderFromFile(const std::wstring& filePath, GLenum shaderType)
    {
        std::string narrow(filePath.begin(), filePath.end());
        std::ifstream file(narrow);
        if (!file.is_open())
        {
            debug.logDebugMessage(LogLevel::LOG_ERROR,
                L"[OpenGLModels] Cannot open shader file: %ls", filePath.c_str());
            return 0;
        }
        std::ostringstream ss;
        ss << file.rdbuf();
        return CompileShaderStage(ss.str(), shaderType);
    }
}

// ============================================================================
// OpenGLModelBuffers implementation
// ============================================================================

bool OpenGLModelBuffers::Upload(const void* vertexData, size_t vertexBytes,
                                 const uint32_t* indices, size_t indexCount)
{
    // Clean up any previous allocation.
    Destroy();

    // Upload vertex data to a VBO and index data to an EBO.
    // Buffer objects (VBO/EBO) ARE shared between GL contexts, so this is safe
    // to call from the loader thread.
    // VAO creation is intentionally deferred to the render thread — VAOs are
    // NOT shared between contexts and must be created in the context that will
    // use them (see lazy creation in RenderGamePlay / OpenGLRenderFrame.cpp).
    glGenBuffers(1, &VBO);
    glBindBuffer(GL_ARRAY_BUFFER, VBO);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)vertexBytes, vertexData, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    glGenBuffers(1, &EBO);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, EBO);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 (GLsizeiptr)(indexCount * sizeof(uint32_t)), indices, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    // This runs on the loader's shared context, whose error queue nobody else reads: an allocation
    // failure here would otherwise only surface as GL_OUT_OF_MEMORY on the render thread's draw call.
    bool allocOK = true;
    {
        GLenum err = glGetError();
        GLint vboSize = 0, eboSize = 0;
        glBindBuffer(GL_ARRAY_BUFFER, VBO);
        glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &vboSize);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, EBO);
        glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_SIZE, &eboSize);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

        if (err != GL_NO_ERROR || static_cast<size_t>(vboSize) != vertexBytes ||
            static_cast<size_t>(eboSize) != indexCount * sizeof(uint32_t))
        {
            allocOK = false;
            Debug::logDiagMessage(LogLevel::LOG_WARNING,
                L"[OpenGLModels] Buffer upload FAILED: GL error 0x%04X, VBO %d of %zu bytes, EBO %d of %zu bytes",
                static_cast<unsigned>(err), vboSize, vertexBytes, eboSize, indexCount * sizeof(uint32_t));
        }
        else
        {
            Debug::logDiagMessage(LogLevel::LOG_WARNING,
                L"[OpenGLModels] Buffer upload OK: VBO %zu bytes, EBO %zu indices", vertexBytes, indexCount);
        }
    }

    // Make the finished buffers visible to the render context (shared-object rule: complete the
    // work on the creating context before the other context uses the objects).
    glFinish();

    VAO = 0; // Created lazily on the render thread
    return allocOK && (VBO != 0 && EBO != 0);
}

void OpenGLModelBuffers::Destroy()
{
    if (EBO) { glDeleteBuffers(1, &EBO); EBO = 0; }
    if (VBO) { glDeleteBuffers(1, &VBO); VBO = 0; }
    if (VAO) { glDeleteVertexArrays(1, &VAO); VAO = 0; }
    if (shaderProgram) { glDeleteProgram(shaderProgram); shaderProgram = 0; }

    for (GLuint& t : diffuseTextures) { OpenGLModelUtils::DeleteGLTexture(t); }
    for (GLuint& t : normalMaps)      { OpenGLModelUtils::DeleteGLTexture(t); }
    diffuseTextures.clear();
    normalMaps.clear();
    OpenGLModelUtils::DeleteGLTexture(metallicTex);
    OpenGLModelUtils::DeleteGLTexture(roughnessTex);
    OpenGLModelUtils::DeleteGLTexture(aoTex);
    OpenGLModelUtils::DeleteGLTexture(envTex);

    if (uboTransform) { glDeleteBuffers(1, &uboTransform); uboTransform = 0; }
    if (uboLights)    { glDeleteBuffers(1, &uboLights);    uboLights    = 0; }
    if (uboMaterial)  { glDeleteBuffers(1, &uboMaterial);  uboMaterial  = 0; }
    if (uboEnv)       { glDeleteBuffers(1, &uboEnv);       uboEnv       = 0; }
}

// ============================================================================
// Model::RefreshOpenGLTextures() — rebuild GL texture handles from m_materials.
//
// OpenGL's analogue of Model::RefreshDX12Textures.  BindGLTFMaterialTexturesToModel
// creates Texture objects (which carry the GL handle internally) and Material
// entries, but never writes the handles into ModelInfo — that is done here.
// Called from SetupModelForRendering (first load, Models.cpp) and from the
// SceneManager cache-restore rebind (Step 4), where the previous behaviour left
// textureIDs empty and the model rendered untextured on every scene revisit.
// ============================================================================
void Model::RefreshOpenGLTextures()
{
    // Start from a clean slate — the rebind path clears these before calling,
    // but the first-load path may carry stale handles copied from models[].
    m_modelInfo.textureIDs.clear();
    m_modelInfo.normalMapIDs.clear();
    m_modelInfo.metallicTexID  = 0;
    m_modelInfo.roughnessTexID = 0;
    m_modelInfo.aoTexID        = 0;
    m_modelInfo.glossTexID     = 0;
    m_modelInfo.emissiveTexID  = 0;

    for (auto& [matName, mat] : m_materials)
    {
        // Diffuse (t0): prefer the already-loaded Texture object, fall back to disk.
        if (mat.diffuseTexture && mat.diffuseTexture->GetTextureID() != 0) {
            m_modelInfo.textureIDs.push_back(mat.diffuseTexture->GetTextureID());
        } else if (!mat.diffuseMapPath.empty() && mat.diffuseMapPath != "SOLID_COLOR" &&
                   mat.diffuseMapPath != "(embedded)") {
            GLuint tid = OpenGLModelUtils::LoadGLTextureFromFile(
                std::wstring(mat.diffuseMapPath.begin(), mat.diffuseMapPath.end()));
            if (tid != 0)
                m_modelInfo.textureIDs.push_back(tid);
        }

        // Normal map (t1)
        if (mat.normalMap && mat.normalMap->GetTextureID() != 0) {
            m_modelInfo.normalMapIDs.push_back(mat.normalMap->GetTextureID());
        } else if (!mat.normalMapPath.empty() && mat.normalMapPath != "(embedded)") {
            GLuint nid = OpenGLModelUtils::LoadGLTextureFromFile(
                std::wstring(mat.normalMapPath.begin(), mat.normalMapPath.end()));
            if (nid != 0)
                m_modelInfo.normalMapIDs.push_back(nid);
        }

        // PBR maps (t2 metallic / t3 roughness / t4 AO / t6 gloss / t7 emissive).
        // GLTF packs metallic+roughness into one ORM image — both point at the
        // same Texture, which is fine: the shader samples B for metallic and G
        // for roughness from whichever handle is bound.
        if (m_modelInfo.metallicTexID  == 0 && mat.metallicMap  && mat.metallicMap->GetTextureID()  != 0)
            m_modelInfo.metallicTexID  = mat.metallicMap->GetTextureID();
        if (m_modelInfo.roughnessTexID == 0 && mat.roughnessMap && mat.roughnessMap->GetTextureID() != 0)
            m_modelInfo.roughnessTexID = mat.roughnessMap->GetTextureID();
        if (m_modelInfo.aoTexID        == 0 && mat.aoMap        && mat.aoMap->GetTextureID()        != 0)
            m_modelInfo.aoTexID        = mat.aoMap->GetTextureID();
        if (m_modelInfo.glossTexID     == 0 && mat.glossMap     && mat.glossMap->GetTextureID()     != 0)
            m_modelInfo.glossTexID     = mat.glossMap->GetTextureID();
        if (m_modelInfo.emissiveTexID  == 0 && mat.emissiveMap  && mat.emissiveMap->GetTextureID()  != 0)
            m_modelInfo.emissiveTexID  = mat.emissiveMap->GetTextureID();
    }

    // Fallback: create a 1x1 white texture if no diffuse was loaded so the
    // shader always has a valid t0 (the material Kd supplies the colour).
    if (m_modelInfo.textureIDs.empty()) {
        GLuint fallback = OpenGLModelUtils::CreateSolidColourTexture(Vector4(1, 1, 1, 1));
        m_modelInfo.textureIDs.push_back(fallback);
    }

    // UV settings: apply the importer's wrap modes (GLTF sampler wrapS/wrapT,
    // FBX WrapModeU/V) to the diffuse textures.  0=REPEAT 1=CLAMP 2=MIRROR.
    // Runs on the loader thread, which holds the shared GL context.
    {
        auto glWrap = [](int wrapMode) -> GLint {
            if (wrapMode == 1) return GL_CLAMP_TO_EDGE;
            if (wrapMode == 2) return GL_MIRRORED_REPEAT;
            return GL_REPEAT;
        };
        for (GLuint texID : m_modelInfo.textureIDs)
        {
            if (texID == 0) continue;
            glBindTexture(GL_TEXTURE_2D, texID);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, glWrap(m_modelInfo.uvWrapU));
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, glWrap(m_modelInfo.uvWrapV));
        }
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    #if defined(_DEBUG_SCENEMANAGER_) || defined(_DEBUG_MODEL_)
        debug.logDebugMessage(LogLevel::LOG_DEBUG,
            L"[Model] RefreshOpenGLTextures: model %d '%ls' diffuse=%zu normal=%zu orm=%u/%u ao=%u",
            m_modelInfo.ID, m_modelInfo.name.c_str(),
            m_modelInfo.textureIDs.size(), m_modelInfo.normalMapIDs.size(),
            m_modelInfo.metallicTexID, m_modelInfo.roughnessTexID, m_modelInfo.aoTexID);
    #endif
}

// ============================================================================
// OpenGLMaterialUniforms
// ============================================================================
void OpenGLMaterialUniforms::Apply(GLuint program, const Material& mat)
{
    auto setVec3 = [program](const char* name, float x, float y, float z) {
        GLint loc = glGetUniformLocation(program, name);
        if (loc >= 0) glUniform3f(loc, x, y, z);
    };
    auto setFloat = [program](const char* name, float v) {
        GLint loc = glGetUniformLocation(program, name);
        if (loc >= 0) glUniform1f(loc, v);
    };

    setVec3 ("uKa",               mat.Ka.x, mat.Ka.y, mat.Ka.z);
    setVec3 ("uKd",               mat.Kd.x, mat.Kd.y, mat.Kd.z);
    setVec3 ("uKs",               mat.Ks.x, mat.Ks.y, mat.Ks.z);
    setFloat("uNs",               mat.Ns);
    setFloat("uMetallic",         mat.Metallic);
    setFloat("uRoughness",        mat.Roughness);
    setFloat("uNormalScale",      mat.normalScale);
    setVec3 ("uEmissiveFactor",   mat.emissiveFactor.x, mat.emissiveFactor.y, mat.emissiveFactor.z);
    setFloat("uEmissiveStrength", mat.emissiveStrength * config.myConfig.EmissionScale());
}

void OpenGLMaterialUniforms::ApplyTransform(GLuint program,
                                             const Matrix4x4& world,
                                             const Matrix4x4& view,
                                             const Matrix4x4& proj,
                                             const Vector3&   cameraPos,
                                             const Vector3&   modelScale)
{
    auto setMat4 = [program](const char* name, const Matrix4x4& m) {
        GLint loc = glGetUniformLocation(program, name);
        if (loc >= 0)
            glUniformMatrix4fv(loc, 1, GL_FALSE, &m.m[0][0]);
    };
    auto setVec3 = [program](const char* name, float x, float y, float z) {
        GLint loc = glGetUniformLocation(program, name);
        if (loc >= 0) glUniform3f(loc, x, y, z);
    };

    setMat4("uWorld",       world);
    setMat4("uView",        view);
    setMat4("uProjection",  proj);
    setVec3("uCameraPos",   cameraPos.x, cameraPos.y, cameraPos.z);
    setVec3("uModelScale",  modelScale.x, modelScale.y, modelScale.z);
}

#endif // __USE_OPENGL__
