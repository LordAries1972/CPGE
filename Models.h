#pragma once

#include "Includes.h"
#include "Lights.h"

#if defined(__USE_OPENGL__) && defined(PLATFORM_LINUX)
    // GLuint/GLenum for the OpenGL-only members below: on Windows these arrive
    // via Includes.h (GLEW), but on Linux Includes.h includes no GL headers,
    // and this header is included by translation units that never see a
    // renderer header — so include GLEW here.
    #include <GL/glew.h>
#elif defined(__USE_OPENGL__) && defined(PLATFORM_ANDROID)
    // Android: no GLEW in the NDK — the GLES3 headers provide GLuint/GLenum
    // for the same OpenGL-only members.
    #include <GLES3/gl3.h>
#elif defined(__USE_METAL__)
    // Metal-only build: no GL headers are included anywhere on Apple (the
    // Apple build defines only __USE_METAL__), so the GL handle types the
    // shared OpenGL/Metal model arm below uses have no provider. The
    // handles are plain 32-bit ids — unsigned int is exactly the GL
    // typedef for GLuint, so the struct layout is identical.
    using GLuint = unsigned int;
#endif

#if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
    #include "ConstantBuffer.h"
    #include "DX11Renderer.h"
#endif

//==============================================================================
// Constant Declarations
//==============================================================================
const int MAX_MODELS = 8192;                                                        // Maximum number of unique models in the scene
const int MAX_MODEL_LIGHTS = MAX_LIGHTS;                                            // Maximum number of lights per model
const std::wstring ShipName = L"Ship1";
const std::wstring SplashShipName = L"SplashShip1";

//==============================================================================
// namespaces
//==============================================================================
#if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
    using namespace DirectX;
#endif

//==============================================================================
// Forward Declarations
//==============================================================================
class SceneManager;
class LightManager;

//==============================================================================
// Vertex Structure Declaration
//==============================================================================
// Holds position, normal, and texture coordinate information.
#if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
struct Vertex {
    XMFLOAT3 position  = { 0.0f, 0.0f, 0.0f };
    XMFLOAT3 normal    = { 0.0f, 0.0f, 0.0f };
    XMFLOAT2 texCoord  = { 0.0f, 0.0f };
    XMFLOAT3 tangent   = { 1.0f, 0.0f, 0.0f };                                      // Tangent XYZ
    float    tangentW  = 1.0f;                                                       // GLTF handedness sign (+1 or -1) for correct bitangent
};

#elif defined(__USE_OPENGL__) || defined(__USE_VULKAN__) || defined(__USE_METAL__)
struct Vertex {
    float position[3];
    float normal[3];
    float texCoord[2];
    float tangent[4] = {1.0f, 0.0f, 0.0f, 1.0f};                                   // xyz=tangent, w=handedness sign (+1/-1)
};
#endif

enum ModelID
{
    MODEL_NONE = 0,
    MODEL_CUBE1 = 1,
    MODEL_FLOOR1 = 2,
};

//==============================================================================
// Animation Data Structures for GLTF/GLB Animation Support
//==============================================================================

enum class AnimationInterpolation : int
{
    LINEAR = 0,
    STEP = 1,
    CUBICSPLINE = 2
};

enum class AnimationTargetPath : int
{
    TRANSLATION = 0,
    ROTATION = 1,
    SCALE = 2,
    WEIGHTS = 3
};

struct AnimationKeyframe
{
    float time;
    std::vector<float> values;

    AnimationKeyframe() : time(0.0f) {}
    AnimationKeyframe(float t, const std::vector<float>& v) : time(t), values(v) {}
};

struct AnimationSampler
{
    std::vector<AnimationKeyframe> keyframes;
    AnimationInterpolation interpolation;
    float minTime;
    float maxTime;

    AnimationSampler() : interpolation(AnimationInterpolation::LINEAR), minTime(0.0f), maxTime(0.0f) {}
};

struct AnimationChannel
{
    int samplerIndex;
    int targetNodeIndex;
    AnimationTargetPath targetPath;

    AnimationChannel() : samplerIndex(-1), targetNodeIndex(-1), targetPath(AnimationTargetPath::TRANSLATION) {}
};

struct GLTFAnimation
{
    std::wstring name;
    std::vector<AnimationSampler> samplers;
    std::vector<AnimationChannel> channels;
    float duration;

    GLTFAnimation() : name(L"Unnamed Animation"), duration(0.0f) {}
};

//==============================================================================
// AnimationDirection - Controls animation playback direction for an instance
//==============================================================================
enum class AnimationDirection : int
{
    NONE    = 0,    // No direction set; playback is unchanged
    FORWARD = 1,    // Play forward from current position until end is reached
    REVERSE = 2,    // Play in reverse from current position until start is reached
    BOUNCE  = 3     // Play forward to end, then reverse to start; repeats if looping
};

//==============================================================================
// ImportType -- identifies which importer produced a given model/scene entry.
// Used by ModelAnimator to dispatch animation calls to the correct animator.
//==============================================================================
enum class ImportType : int
{
    NONE = 0,   // Unknown or not yet assigned
    GLTF = 1,   // Imported from a GLTF or GLB file (uses GLTFAnimator)
    FBX  = 2,   // Imported from an FBX 7.x file   (uses FBXAnimator)
    // Future: OBJ = 3, USD = 4, etc.
};

struct AnimationInstance
{
    int animationIndex;
    float currentTime;
    float playbackSpeed;
    bool isPlaying;
    bool isLooping;
    int parentModelID;
    AnimationDirection direction;       // Current playback direction mode
    bool bounceGoingForward;            // Tracks forward/reverse phase for BOUNCE mode

    AnimationInstance() : animationIndex(-1), currentTime(0.0f), playbackSpeed(1.0f),
        isPlaying(false), isLooping(true), parentModelID(-1),
        direction(AnimationDirection::NONE), bounceGoingForward(true) {
    }
};

//==============================================================================
// Texture Class Declaration
// Platform-specific GPU texture resource wrapper.
//==============================================================================
class Texture {
public:
    Texture();
    Texture(const std::wstring& path);
    ~Texture();

    bool LoadFromFile(const std::wstring& path);
    bool LoadFromMemory(const uint8_t* data, size_t size);
    const std::wstring& GetPath() const { return texturePath; }

#if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
    ID3D11ShaderResourceView* GetSRV() const { return textureSRV; }
    bool CreateSolidColorTexture(uint32_t width, uint32_t height, const XMFLOAT4& color);
    #if defined(__USE_DIRECTX_12__)
        const std::vector<uint8_t>& GetDX12Pixels() const { return m_dx12PixelCache; }
        UINT GetDX12Width()  const { return m_dx12Width;  }
        UINT GetDX12Height() const { return m_dx12Height; }
        void ClearDX12Pixels() { m_dx12PixelCache.clear(); m_dx12Width = 0; m_dx12Height = 0; }
        ComPtr<ID3D12Resource>& GetDX12Resource() { return m_dx12Resource; }
        const ComPtr<ID3D12Resource>& GetDX12Resource() const { return m_dx12Resource; }
    #endif
#elif defined(__USE_OPENGL__)
    GLuint GetTextureID() const { return textureID; }
    bool CreateSolidColorTexture(uint32_t width, uint32_t height, const Vector4& color);
#elif defined(__USE_VULKAN__)
    VkImageView GetImageView() const { return imageView; }
    #if defined(PLATFORM_WINDOWS)
        bool CreateSolidColorTexture(uint32_t width, uint32_t height, const XMFLOAT4& color);
    #else
        bool CreateSolidColorTexture(uint32_t width, uint32_t height, const Vector4& color);
    #endif
#endif

private:
    std::wstring texturePath;
    bool bTextureDestroyed = false;

    #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
        ID3D11ShaderResourceView* textureSRV = nullptr;
        ID3D11Resource* textureResource = nullptr;
        bool IsValid() const { return textureSRV != nullptr; }
        #if defined(__USE_DIRECTX_12__)
            std::vector<uint8_t> m_dx12PixelCache;
            UINT m_dx12Width  = 0;
            UINT m_dx12Height = 0;
            ComPtr<ID3D12Resource> m_dx12Resource;  // cached GPU resource; reused across models sharing this Texture
        #endif
    #elif defined(__USE_OPENGL__)
        GLuint textureID = 0;
        bool IsValid() const { return textureID != 0; }
    #elif defined(__USE_VULKAN__)
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView imageView = VK_NULL_HANDLE;
        bool IsValid() const { return imageView != VK_NULL_HANDLE; }
    #endif

    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;
};

//==============================================================================
// Material Struct — cross-platform PBR material properties.
// XMFLOAT3 aliases to Vector3 on OpenGL/Vulkan via Includes.h.
//==============================================================================
struct Material {
    std::string name;
    std::string diffuseMapPath;
    std::string normalMapPath;
    std::wstring ambientMapPath;
    std::wstring specularMapPath;
    std::string metallicMapPath;
    std::string roughnessMapPath;
    std::string aoMapPath;
    std::string glossMapPath;                                                    // Gloss/smoothness map path
    std::string emissiveMapPath;                                                 // Emissive texture map path
    std::shared_ptr<Texture> diffuseTexture  = nullptr;
    std::shared_ptr<Texture> normalMap       = nullptr;
    std::shared_ptr<Texture> ambientTexture  = nullptr;
    std::shared_ptr<Texture> specularTexture = nullptr;
    std::shared_ptr<Texture> metallicMap     = nullptr;
    std::shared_ptr<Texture> roughnessMap    = nullptr;
    std::shared_ptr<Texture> aoMap           = nullptr;
    std::shared_ptr<Texture> glossMap        = nullptr;                         // Gloss/smoothness map (roughness = 1 - gloss.r)
    std::shared_ptr<Texture> emissiveMap     = nullptr;                         // Emissive texture (multiplied by emissiveFactor)

    float dissolve = 1.0f;
    int illumModel = 2;

    XMFLOAT3 Kd = { 1.0f, 1.0f, 1.0f };                                             // Diffuse reflection
    XMFLOAT3 Ka = { 0.1f, 0.1f, 0.1f };                                             // Ambient reflection
    XMFLOAT3 Ks = { 0.5f, 0.5f, 0.5f };                                             // Specular reflection
    float Ns = 32.0f;
    float Shiningness = 0.0f;
    float Reflection = 0.0f;
    float Metallic = 0.0f;
    float Roughness = 0.5f;
    float Transmission = 0.0f;
    float AlphaCutoff = 0.5f;
    XMFLOAT3 emissiveFactor = { 0.0f, 0.0f, 0.0f };
    float emissiveStrength = 1.0f;

    // --- UV settings (parsed from the importer) ---
    // FBX texture UV transform (translation/scaling/rotation) is baked into the
    // vertex UVs at import; wrap modes feed ModelInfo::uvWrapU/V for the
    // per-renderer diffuse sampler (0=REPEAT 1=CLAMP 2=MIRROR).
    float uvTranslationU = 0.0f;
    float uvTranslationV = 0.0f;
    float uvScalingU     = 1.0f;
    float uvScalingV     = 1.0f;
    float uvRotationDeg  = 0.0f;
    int   uvWrapU        = 0;
    int   uvWrapV        = 0;

    bool        doubleSided        = false;
    std::string alphaMode          = "OPAQUE";
    float       normalScale        = 1.0f;

    float       clearcoatFactor    = 0.0f;
    float       clearcoatRoughness = 0.0f;
    float       ior                = 1.5f;
    float       specularFactor     = 1.0f;
    XMFLOAT3    specularColorFactor = { 1.0f, 1.0f, 1.0f };
    XMFLOAT3    sheenColorFactor   = { 0.0f, 0.0f, 0.0f };
    float       sheenRoughness     = 0.0f;
};

//==============================================================================
// ModelInfo Structure Declaration
// CPU-side data for a model. GPU buffer members are platform-specific.
//==============================================================================
struct ModelInfo {
    int ID = 0;
    int iParentModelID = -1;
    int gltfNodeIndex = -1;                              // GLTF node index for channel targeting (-1 = not GLTF)
    ImportType importType    = ImportType::NONE;         // Source importer format (GLTF, FBX, etc.)
    int        fbxNodeIndex  = -1;                       // Index into FBXScene::models[] (-1 = not FBX)
    std::string fbxNodeName;                             // FBX model name for post-load rebinding / debug
    bool bIsTransformOnly = false;
    bool bIsTransformProxy = false;
    bool bHasBaseLocalTRS = false;
    std::wstring name;

    // --- Geometry pre-cache system ---
    // sourceSceneFile: the GLB/GLTF that produced this models[] entry.
    // bGpuReady:       GPU buffers and scene-level instance data are valid;
    //                  fast-path reloads can skip file I/O and GPU setup.
    // cachedInstanceIndex: the scene_models[] slot used when this was last instanced.
    std::wstring sourceSceneFile;
    bool bGpuReady           = false;
    int  cachedInstanceIndex = -1;

    // --- Common transform fields (XMFLOAT3 aliases to Vector3 on OpenGL/Vulkan) ---
    XMFLOAT3 position       = { 0.0f, 0.0f, 0.0f };
    XMFLOAT3 scale          = { 0.01f, 0.01f, 0.01f };
    XMFLOAT3 rotation       = { 0.0f, 0.0f, 0.0f };
    XMFLOAT3 cameraPosition = { 0.0f, 0.0f, 0.0f };

    // --- Common local TRS animation fields ---
    XMFLOAT3 baseLocalTranslation   = { 0.0f, 0.0f, 0.0f };
    XMFLOAT4 baseLocalRotationQuat  = { 0.0f, 0.0f, 0.0f, 1.0f };
    XMFLOAT3 baseLocalScale         = { 1.0f, 1.0f, 1.0f };
    XMFLOAT3 animLocalTranslation   = { 0.0f, 0.0f, 0.0f };
    XMFLOAT4 animLocalRotationQuat  = { 0.0f, 0.0f, 0.0f, 1.0f };
    XMFLOAT3 animLocalScale         = { 1.0f, 1.0f, 1.0f };

    // --- Platform-specific transformation matrices ---
    // Windows+Vulkan uses DirectXMath (same as DX11/DX12); other Vulkan/OpenGL/Metal use Matrix4x4.
    #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__) || (defined(__USE_VULKAN__) && defined(PLATFORM_WINDOWS))
        XMMATRIX worldMatrix;
        XMMATRIX viewMatrix;
        XMMATRIX projectionMatrix;
    #elif defined(__USE_OPENGL__) || defined(__USE_METAL__) || (defined(__USE_VULKAN__) && !defined(PLATFORM_WINDOWS))
        Matrix4x4 worldMatrix;
        Matrix4x4 viewMatrix;
        Matrix4x4 projectionMatrix;
    #endif

    // --- Common geometry ---
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<Vertex> animationVertices;
    std::vector<std::shared_ptr<Texture>> textures;
    std::vector<LightStruct> localLights;
    std::vector<uint8_t> gltfBinaryBuffer;

    bool fxActive = false;
    int  iAnimationIndex = -1;
    int  fxID = -1;

    // --- Shadow mapping (cross-platform) ---
    // Set by the importers: FBX CastShadow / ReceiveShadow properties; GLTF has no
    // shadow flags so GLTF models keep the defaults (cast + receive).
    bool castShadows    = true;                         // Rendered into shadow maps
    bool receiveShadows = true;                         // Lighting is attenuated by shadow maps

    // Local-space bounding sphere (before the vertex-shader scale and world matrix),
    // computed lazily by ModelComputeShadowBounds().  Keyed on the vertex array so a
    // slot that is re-filled with different geometry recomputes automatically.
    float        shadowBoundsMin[3]     = { 0.0f, 0.0f, 0.0f };   // Local AABB (same lazy refresh); used by the planar reflection plane
    float        shadowBoundsMax[3]     = { 0.0f, 0.0f, 0.0f };
    float        shadowBoundsCenter[3]  = { 0.0f, 0.0f, 0.0f };
    float        shadowBoundsRadius     = 0.0f;
    size_t       shadowBoundsVertCount  = 0;
    const void*  shadowBoundsVertData   = nullptr;

    // --- Planar reflection (cross-platform; see "Planar Reflections" in Lights.h) ---
    // A reflector (floor / water / mirror) shows the mirrored scene render.  Set the flag in code,
    // or tag the mesh name with _mirror / _water / _planar (checked once by ModelIsPlanarReflector).
    bool  planarReflector     = false;
    float planarStrength      = 0.75f;                  // Per-model mix of the reflection into the surface colour (0-1)
    float planarHeightOffset  = 0.0f;                   // Moves the reflection plane along its normal (world units)
    int   planarPlaneIndex    = -1;                     // Slice of the planar array this frame (-1 = none); set by ModelPlanarRegister
    // Reflecting surface in local space (dominant flat facing), cached by ModelComputePlanarLocalPlane().
    float        planarLocalN[3]       = { 0.0f, 1.0f, 0.0f };
    float        planarLocalP[3]       = { 0.0f, 0.0f, 0.0f };
    bool         planarLocalValid      = false;
    size_t       planarLocalVertCount  = 0;
    const void*  planarLocalVertData   = nullptr;
    int   planarTagState      = -1;                     // -1 = name not checked yet, 0 = no tag, 1 = tagged

    // --- UV sampler settings (cross-platform) ---
    // Parsed from the importer (GLTF sampler wrapS/wrapT, FBX WrapModeU/V) and
    // applied to the diffuse sampler on every renderer:
    //   0 = REPEAT (default), 1 = CLAMP_TO_EDGE, 2 = MIRRORED_REPEAT
    int uvWrapU = 0;
    int uvWrapV = 0;

    // --- Platform-specific GPU resources ---
    #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
        ComPtr<ID3D11Buffer> vertexBuffer;
        ComPtr<ID3D11Buffer> indexBuffer;
        ComPtr<ID3D11Buffer> constantBuffer;
        ComPtr<ID3D11Buffer> materialBuffer;
        ComPtr<ID3D11Buffer> debugConstantBuffer;
        ComPtr<ID3D11Buffer> lightConstantBuffer;

        ComPtr<ID3D11VertexShader> vertexShader;
        ComPtr<ID3D11PixelShader>  pixelShader;
        ComPtr<ID3DBlob> vertexShaderBlob;
        ComPtr<ID3DBlob> pixelShaderBlob;
        ComPtr<ID3D11InputLayout> inputLayout;

        std::vector<ComPtr<ID3D11ShaderResourceView>> textureSRVs;
        std::vector<ComPtr<ID3D11ShaderResourceView>> normalMapSRVs;
        ComPtr<ID3D11SamplerState> samplerState;

        std::vector<XMFLOAT3> tempPositions;
        std::vector<XMFLOAT3> tempNormals;
        std::vector<XMFLOAT2> tempTexCoords;
        std::vector<std::string> materials;

        float metallic          = 0.0f;
        float roughness         = 0.5f;
        float reflectionStrength= 1.0f;
        float envIntensity      = 1.0f;
        XMFLOAT3 envTint        = { 1.0f, 1.0f, 1.0f };
        float mipLODBias        = 0.0f;
        float fresnel0          = 0.04f;

        std::shared_ptr<Texture> metallicMap;
        std::shared_ptr<Texture> roughnessMap;
        std::shared_ptr<Texture> aoMap;

        ComPtr<ID3D11ShaderResourceView> metallicMapSRV;
        ComPtr<ID3D11ShaderResourceView> roughnessMapSRV;
        ComPtr<ID3D11ShaderResourceView> aoMapSRV;
        ComPtr<ID3D11ShaderResourceView> environmentMapSRV;
        ComPtr<ID3D11ShaderResourceView> glossMapSRV;                               // t6: gloss/smoothness map
        ComPtr<ID3D11ShaderResourceView> emissiveMapSRV;                            // t7: emissive texture map
        ComPtr<ID3D11ShaderResourceView> shadowMapSRV;                              // t8: shadow depth map (set externally by shadow pass)
        ComPtr<ID3D11Buffer>             environmentBuffer;
        ComPtr<ID3D11Buffer>             shadowBuffer;                              // b6: legacy per-model buffer (unused - b6 is bound per frame by the renderer)
        ComPtr<ID3D11SamplerState>       environmentSamplerState;
        ComPtr<ID3D11SamplerState>       shadowSamplerState;                        // s2: comparison sampler for PCF

        // Shared_ptr texture owners for new map types (SRVs above point into these)
        std::shared_ptr<Texture> glossMap;
        std::shared_ptr<Texture> emissiveMapTexture;

        bool useDiffuseMap      = false;                                            // true = sample t0 * Kd; false = use Kd directly
        bool useMetallicMap     = false;
        bool useRoughnessMap    = false;
        bool useAOMap           = false;
        bool useEnvironmentMap  = false;
        bool useGlossMap        = false;                                            // true = use t6 gloss map
        bool useEmissiveMap     = false;                                            // true = use t7 emissive texture

        #if defined(__USE_DIRECTX_12__)
            // Native DX12 upload-heap VB / IB / per-model CBs used by Model::RenderDX12().
            // Created alongside the D3D11 11on12 buffers in DX12Models::SetupModelForRendering().

            // Geometry buffers
            ComPtr<ID3D12Resource>   d3d12VertexBuffer;
            ComPtr<ID3D12Resource>   d3d12IndexBuffer;
            D3D12_VERTEX_BUFFER_VIEW d3d12VBView      = {};
            D3D12_INDEX_BUFFER_VIEW  d3d12IBView      = {};
            UINT                     d3d12IndexCount  = 0;

            // Per-model constant buffers (upload heap, persistently mapped, 256-byte aligned)
            ComPtr<ID3D12Resource>   d3d12ConstantBuffer;           // b0: world/view/proj
            void*                    d3d12CBMapped       = nullptr;
            ComPtr<ID3D12Resource>   d3d12LightBuffer;              // b1: per-model lights
            void*                    d3d12LightMapped    = nullptr;
            ComPtr<ID3D12Resource>   d3d12MaterialBuffer;           // b4: PBR material
            void*                    d3d12MaterialMapped = nullptr;
            ComPtr<ID3D12Resource>   d3d12DebugBuffer;              // b2: pixel shader debug mode
            void*                    d3d12DebugMapped    = nullptr;

            // Texture descriptor table for this model in the renderer's CBV/SRV/UAV heap.
            // Nine consecutive SRV slots (t0=diffuse t1=normal t2=metallic t3=roughness t4=AO t5=env t6=gloss t7=emissive t8=shadow)
            // are allocated in SetupModelForRendering and written by RegisterDX12Textures() on first render.
            D3D12_GPU_DESCRIPTOR_HANDLE d3d12TextureGPUHandle   = { 0 };
            UINT                        d3d12TextureHeapOffset  = 0;
            bool                        d3d12TexturesRegistered = false;
            ComPtr<ID3D12Resource>      d3d12TexResources[9];   // Underlying D3D12 resources [0..8] (t0-t8)
        #endif

    #elif defined(__USE_OPENGL__) || defined(__USE_METAL__)
        GLuint VAO          = 0;    // Vertex Array Object
        GLuint VBO          = 0;    // Vertex Buffer Object
        GLuint EBO          = 0;    // Element (Index) Buffer Object
        GLuint shaderProgram= 0;    // Linked shader program (vert + frag)
        std::vector<GLuint> textureIDs;     // Per-material diffuse texture handles
        std::vector<GLuint> normalMapIDs;   // Per-material normal map handles
        GLuint metallicTexID    = 0;
        GLuint roughnessTexID   = 0;
        GLuint aoTexID          = 0;
        GLuint envTexID         = 0;
        GLuint glossTexID       = 0;                                                // t6: gloss/smoothness map
        GLuint emissiveTexID    = 0;                                                // t7: emissive texture map
        GLuint shadowTexID      = 0;                                                // t8: shadow depth map
        std::vector<std::string> materials;

        float metallic          = 0.0f;
        float roughness         = 0.5f;
        float reflectionStrength= 1.0f;
        float envIntensity      = 1.0f;
        Vector3 envTint         = { 1.0f, 1.0f, 1.0f };
        float mipLODBias        = 0.0f;
        float fresnel0          = 0.04f;

        bool useDiffuseMap      = false;
        bool useMetallicMap     = false;
        bool useRoughnessMap    = false;
        bool useAOMap           = false;
        bool useEnvironmentMap  = false;
        bool useGlossMap        = false;
        bool useEmissiveMap     = false;

    #elif defined(__USE_VULKAN__)
        VkBuffer         vertexBuffer        = VK_NULL_HANDLE;
        VkDeviceMemory   vertexBufferMemory  = VK_NULL_HANDLE;
        VkBuffer         indexBuffer         = VK_NULL_HANDLE;
        VkDeviceMemory   indexBufferMemory   = VK_NULL_HANDLE;

        // Transform UBO (set=0 binding=0): model/view/proj/camPos/scale — updated every frame
        VkBuffer         uniformBuffer       = VK_NULL_HANDLE;
        VkDeviceMemory   uniformBufferMemory = VK_NULL_HANDLE;
        void*            uniformBufferMapped = nullptr;

        // Material UBO (set=0 binding=1): Kd/Ka/metallic/roughness/emissive/flags — set once per material
        VkBuffer         materialUniformBuffer       = VK_NULL_HANDLE;
        VkDeviceMemory   materialUniformBufferMemory = VK_NULL_HANDLE;
        void*            materialUniformBufferMapped = nullptr;

        // Shadow UBO (set=0 binding=2): lightViewProj/bias/strength/flags — updated per frame when shadow pass active
        VkBuffer         shadowUniformBuffer       = VK_NULL_HANDLE;
        VkDeviceMemory   shadowUniformBufferMemory = VK_NULL_HANDLE;
        void*            shadowUniformBufferMapped = nullptr;

        VkPipeline       pipeline            = VK_NULL_HANDLE;
        VkPipelineLayout pipelineLayout      = VK_NULL_HANDLE;
        VkDescriptorSet  descriptorSet       = VK_NULL_HANDLE; // set=0: transform UBO + material UBO + shadow UBO
        VkDescriptorSet  textureDescriptorSet= VK_NULL_HANDLE; // set=1: diffuse/normal/ORM/AO/gloss/emissive/shadow textures
        std::vector<std::string> materials;

        float metallic          = 0.0f;
        float roughness         = 0.5f;
        float reflectionStrength= 1.0f;
        float envIntensity      = 1.0f;
        Vector3 envTint         = { 1.0f, 1.0f, 1.0f };
        float mipLODBias        = 0.0f;
        float fresnel0          = 0.04f;

        bool useDiffuseMap      = false;
        bool useMetallicMap     = false;
        bool useRoughnessMap    = false;
        bool useAOMap           = false;
        bool useEnvironmentMap  = false;
        bool useGlossMap        = false;
        bool useEmissiveMap     = false;
    #endif
};

//==============================================================================
// Model Class Declaration
//==============================================================================
class Model {
public:
    Model();
    ~Model();

    bool m_isLoaded;
    bool bInitialized = false;
    bool bIsDestroyed = false;
    float m_animationTime;
    LightsManager lighting;
    ModelInfo m_modelInfo;

    // --- Common model operations ---
    bool LoadModel(const std::wstring& filename, int ID);
    bool LoadMTL(const std::wstring& mtlPath);
    void DestroyModel();
    bool LoadOBJ(const std::string& path);
    void UpdateConstantBuffer();
    void TriggerEffect(int effectID);
    bool SetupModelForRendering();
    bool SetupModelForRendering(int ID);
    void UpdateModelLighting();
    void ApplyDefaultLightingFromManager(LightsManager& myLightsManager);
    void CopyFrom(const Model& other);
    ModelInfo GetModelInfo() const { return m_modelInfo; }
    void DebugInfoForModel() const;

    bool IsActive()    const { return m_isLoaded && bInitialized && !bIsDestroyed; }
    bool HasGeometry() const { return !m_modelInfo.vertices.empty(); }

    // --- Positioning (cross-platform: XMFLOAT3 aliases to Vector3 on OpenGL/Vulkan) ---
    void SetPosition(XMFLOAT3 position);

    // --- Platform-specific render call ---
    #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
        void Render(ID3D11DeviceContext* deviceContext, float deltaTime);
        HRESULT CompileShaderFromFile(const std::wstring& filePath, const std::string& entryPoint,
                                    const std::string& shaderModel, ID3DBlob** blobOut);
    #elif defined(__USE_OPENGL__) || defined(__USE_VULKAN__) || defined(__USE_METAL__)
        void Render(float deltaTime);
    #endif

    #if defined(__USE_DIRECTX_12__)
        // Native DX12 draw: updates all per-model constant buffers (b0/b1/b2/b4), registers
        // texture SRVs on first call, then binds VB/IB and issues DrawIndexedInstanced.
        // Called from DX12RenderFrame::RenderGamePlay() after SetPipelineState().
        // cbSlot selects which b0 slot in d3d12ConstantBuffer is written + bound:
        // 0 = main pass, 1 + plane = that planar mirror pass, 1 + MAX_PLANAR_PLANES + face = a live-capture face (all are recorded in the same command list, and the
        // persistently mapped upload memory is only read when the list executes, so each pass needs its own slot).
        void RenderDX12(ID3D12GraphicsCommandList* cmdList, class DX12Renderer* dx12, float deltaTime, int cbSlot = 0);

        // First-frame texture registration: unwraps the model's DX11-on-12 SRVs into native
        // D3D12 resources, writes SRV descriptors into the pre-allocated heap slots, and records
        // COMMON -> PIXEL_SHADER_RESOURCE barriers on cmdList.  Sets d3d12TexturesRegistered=true.
        void RegisterDX12Textures(ID3D12GraphicsCommandList* cmdList, class DX12Renderer* dx12);

        // Uploads every Texture referenced by m_modelInfo (diffuse/normal/metallic/roughness/AO/gloss/emissive)
        // to a native D3D12 DEFAULT-heap resource in d3d12TexResources[0..8].  Shared by
        // SetupModelForRendering (first load, loader thread) and RefreshDX12Textures
        // (cache-restore rebind).  Logs every skipped slot so missing-texture failures
        // can be traced immediately instead of failing silently to NULL descriptors.
        void UploadDX12ModelTextures(class DX12Renderer* dx12);

        // Cache-restore texture refresh: re-uploads the freshly rebound Texture objects to
        // the DX12 heap and clears d3d12TexturesRegistered so RegisterDX12Textures rewrites
        // the SRV descriptors on the next draw.  MUST be called by any code path that
        // replaces m_modelInfo.textures / textureSRVs AFTER SetupModelForRendering has run
        // (SceneManager cache-restore rebind steps) — without it the descriptor table keeps
        // pointing at the null/stale SRVs written before the rebind and the model renders
        // untextured or invisible.
        void RefreshDX12Textures();
    #endif

    #if defined(__USE_OPENGL__)
        // Rebuilds the GL texture-handle lists (textureIDs / normalMapIDs / metallic /
        // roughness / AO / gloss / emissive IDs) from the parsed m_materials set.
        // OpenGL's analogue of RefreshDX12Textures: BindGLTFMaterialTexturesToModel only
        // creates Texture objects and Material entries — it does not write GL handles
        // into ModelInfo — so every code path that (re)binds materials after
        // SetupModelForRendering (SceneManager cache-restore Step 4) MUST call this,
        // otherwise textureIDs stays empty and the model renders untextured.
        void RefreshOpenGLTextures();
    #endif

    // GetWorldMatrix: returns XMMATRIX on DX11/DX12 and Windows Vulkan (DirectXMath available);
    // returns Matrix4x4 on OpenGL, Metal and non-Windows Vulkan (portable stub type).
    #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__) || (defined(__USE_VULKAN__) && defined(PLATFORM_WINDOWS))
        XMMATRIX GetWorldMatrix() const { return m_modelInfo.worldMatrix; }
    #elif defined(__USE_OPENGL__) || defined(__USE_METAL__) || (defined(__USE_VULKAN__) && !defined(PLATFORM_WINDOWS))
        Matrix4x4 GetWorldMatrix() const { return m_modelInfo.worldMatrix; }
    #endif

    // --- PBR extension methods ---
    bool SetupPBRResources();
    bool LoadEnvironmentMap(const std::wstring& filePath);
    bool LoadMetallicMap(const std::wstring& filePath);
    bool LoadRoughnessMap(const std::wstring& filePath);
    bool LoadAOMap(const std::wstring& filePath);
    void UpdateEnvironmentBuffer();
    void SetPBRProperties(float metallic, float roughness, float reflectionStrength);

    #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__) || (defined(__USE_VULKAN__) && defined(PLATFORM_WINDOWS))
        void SetEnvironmentProperties(float intensity, XMFLOAT3 tint, float mipBias, float fresnel0);
    #elif defined(__USE_OPENGL__) || defined(__USE_METAL__) || (defined(__USE_VULKAN__) && !defined(PLATFORM_WINDOWS))
        void SetEnvironmentProperties(float intensity, Vector3 tint, float mipBias, float fresnel0);
    #endif

    std::unordered_map<std::string, Material> m_materials;
    std::mutex m_ModelMutex;
    std::atomic<bool> bIsSettingUpModel{ false };

private:
    void LoadFallbackTexture();
    void LoadFallbackNormalMap();
};

//==============================================================================
// ModelComputeShadowBounds - lazily computes / refreshes ModelInfo's local-space
// bounding sphere (AABB centre + max corner distance) used by the shadow planner.
// Returns false when the model has no CPU-side vertices.
//==============================================================================
inline bool ModelComputeShadowBounds(ModelInfo& mi)
{
    if (mi.vertices.empty())
        return false;

    if (mi.shadowBoundsVertCount == mi.vertices.size() &&
        mi.shadowBoundsVertData  == static_cast<const void*>(mi.vertices.data()))
        return true;

    float mn[3] = {  FLT_MAX,  FLT_MAX,  FLT_MAX };
    float mx[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (const Vertex& v : mi.vertices)
    {
        #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
            const float p[3] = { v.position.x, v.position.y, v.position.z };
        #else
            const float p[3] = { v.position[0], v.position[1], v.position[2] };
        #endif
        for (int a = 0; a < 3; ++a)
        {
            if (p[a] < mn[a]) mn[a] = p[a];
            if (p[a] > mx[a]) mx[a] = p[a];
        }
    }

    float r2 = 0.0f;
    for (int a = 0; a < 3; ++a)
    {
        mi.shadowBoundsMin[a]    = mn[a];
        mi.shadowBoundsMax[a]    = mx[a];
        mi.shadowBoundsCenter[a] = 0.5f * (mn[a] + mx[a]);
        const float h = 0.5f * (mx[a] - mn[a]);
        r2 += h * h;
    }
    mi.shadowBoundsRadius    = sqrtf(r2);
    mi.shadowBoundsVertCount = mi.vertices.size();
    mi.shadowBoundsVertData  = mi.vertices.data();
    return true;
}

//==============================================================================
// ModelIsPlanarReflector - true when the model shows the planar mirror render:
// the explicit planarReflector flag, or a _mirror / _water / _planar name tag
// (evaluated once the name is known, then cached in planarTagState).
//==============================================================================
inline bool ModelIsPlanarReflector(ModelInfo& mi)
{
    if (mi.planarReflector)
        return true;
    if (mi.planarTagState < 0 && !mi.name.empty())
        mi.planarTagState = PlanarNameIsReflector(mi.name) ? 1 : 0;
    return mi.planarTagState == 1;
}

//==============================================================================
// ModelComputePlanarLocalPlane - finds the reflecting surface of a reflector mesh in LOCAL space:
// the dominant flat facing.  Triangles are binned by the axis their (vertex-normal) direction is
// closest to; the bin with the largest area wins (ties prefer +Y, then -Y, +X, -X, +Z, -Z).  The
// plane normal is the area-weighted average vertex normal of that bin and the plane point its
// area-weighted centroid, so a tilted quad gives its exact plane and a thick slab gives its top.
// Cached per model; recomputed when the vertex array changes.  Returns false without geometry.
//==============================================================================
inline bool ModelComputePlanarLocalPlane(ModelInfo& mi)
{
    if (mi.vertices.empty() || mi.indices.size() < 3)
        return false;
    if (mi.planarLocalValid &&
        mi.planarLocalVertCount == mi.vertices.size() &&
        mi.planarLocalVertData  == static_cast<const void*>(mi.vertices.data()))
        return true;

    auto pos = [&mi](uint32_t i, double o[3])
    {
        const Vertex& v = mi.vertices[i];
        #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
            o[0] = v.position.x; o[1] = v.position.y; o[2] = v.position.z;
        #else
            o[0] = v.position[0]; o[1] = v.position[1]; o[2] = v.position[2];
        #endif
    };
    auto nrm = [&mi](uint32_t i, double o[3])
    {
        const Vertex& v = mi.vertices[i];
        #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
            o[0] = v.normal.x; o[1] = v.normal.y; o[2] = v.normal.z;
        #else
            o[0] = v.normal[0]; o[1] = v.normal[1]; o[2] = v.normal[2];
        #endif
    };

    // Bin order doubles as the tie-break priority: +Y, -Y, +X, -X, +Z, -Z.
    static const int    kAxis[6] = { 1, 1, 0, 0, 2, 2 };
    static const double kSign[6] = { 1.0, -1.0, 1.0, -1.0, 1.0, -1.0 };
    double binArea[6] = {}, binN[6][3] = {}, binP[6][3] = {};

    const size_t triCount = mi.indices.size() / 3;
    const uint32_t vc = static_cast<uint32_t>(mi.vertices.size());
    for (size_t t = 0; t < triCount; ++t)
    {
        const uint32_t i0 = mi.indices[t * 3], i1 = mi.indices[t * 3 + 1], i2 = mi.indices[t * 3 + 2];
        if (i0 >= vc || i1 >= vc || i2 >= vc) continue;
        double p0[3], p1[3], p2[3], n0[3], n1[3], n2[3];
        pos(i0, p0); pos(i1, p1); pos(i2, p2);
        nrm(i0, n0); nrm(i1, n1); nrm(i2, n2);

        const double e1[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
        const double e2[3] = { p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2] };
        const double cx = e1[1] * e2[2] - e1[2] * e2[1];
        const double cy = e1[2] * e2[0] - e1[0] * e2[2];
        const double cz = e1[0] * e2[1] - e1[1] * e2[0];
        const double area = 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
        if (area < 1e-12) continue;

        // Facing direction from the authored vertex normals (independent of the winding order).
        double n[3] = { n0[0] + n1[0] + n2[0], n0[1] + n1[1] + n2[1], n0[2] + n1[2] + n2[2] };
        const double nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (nl < 1e-9) continue;
        for (int k = 0; k < 3; ++k) n[k] /= nl;

        int best = 0; double bestDot = -2.0;
        for (int b = 0; b < 6; ++b)
        {
            const double dt = n[kAxis[b]] * kSign[b];
            if (dt > bestDot + 1e-9) { bestDot = dt; best = b; }
        }
        binArea[best] += area;
        for (int k = 0; k < 3; ++k)
        {
            binN[best][k] += n[k] * area;
            binP[best][k] += (p0[k] + p1[k] + p2[k]) / 3.0 * area;
        }
    }

    int win = -1; double winArea = 0.0;
    for (int b = 0; b < 6; ++b)
        if (binArea[b] > winArea * (1.0 + 1e-6) + 1e-12) { winArea = binArea[b]; win = b; }
    if (win < 0)
        return false;

    const double nl = std::sqrt(binN[win][0] * binN[win][0] + binN[win][1] * binN[win][1] + binN[win][2] * binN[win][2]);
    if (nl < 1e-12)
        return false;
    for (int k = 0; k < 3; ++k)
    {
        mi.planarLocalN[k] = static_cast<float>(binN[win][k] / nl);
        mi.planarLocalP[k] = static_cast<float>(binP[win][k] / winArea);
    }
    mi.planarLocalVertCount = mi.vertices.size();
    mi.planarLocalVertData  = mi.vertices.data();
    mi.planarLocalValid     = true;
    return true;
}

//==============================================================================
// ModelPlanarRegister - plans one reflector for this frame: world plane from its mesh surface,
// skipped when the camera is behind it, otherwise registered with the shared planner.  Sets
// mi.planarPlaneIndex (-1 = no reflection this frame) and returns it.
// `world` is the row-vector row-major float[16] world matrix; `scale` is the per-vertex scale the
// vertex shader applies BEFORE world (pass 1,1,1 when it is already baked into world, e.g. Vulkan).
//==============================================================================
inline int ModelPlanarRegister(ModelInfo& mi, const float world[16], const float scale[3], const float camPos[3])
{
    mi.planarPlaneIndex = -1;
    if (!ModelComputePlanarLocalPlane(mi))
        return -1;

    float n[3], d;
    PlanarWorldPlane(mi.planarLocalN, mi.planarLocalP, scale, world, n, &d);
    d -= mi.planarHeightOffset;                                                 // offset along the normal

    if (n[0] * camPos[0] + n[1] * camPos[1] + n[2] * camPos[2] + d <= 0.0f)     // viewed from behind
        return -1;

    mi.planarPlaneIndex = PlanarRegisterPlane(n, d);
    return mi.planarPlaneIndex;
}
