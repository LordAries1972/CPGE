#pragma once

#include "Includes.h"
#include "Renderer.h"
#include "Debug.h"
#include "Vectors.h"
#include "Color.h"

#if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
    #include "ConstantBuffer.h"
    using namespace DirectX;
#endif
// On OpenGL/Vulkan, XMFLOAT3 and XMFLOAT4 are aliased to Vector3/Vector4 via Includes.h.
// No DirectX headers required for the OpenGL render pipeline.

enum class LightType {
    DIRECTIONAL,
    POINT,
    SPOT
};

#ifdef None
#pragma push_macro("None")
#undef None
#define CPGE_NONE_SUSPENDED
#endif
// NOTE: X11 defines None as a macro (0L); it is suspended above while
// this enum is declared, then restored below so X11 code (e.g.
// glXMakeCurrent(..., None, ...)) keeps working.
enum class LightAnimMode : int
{
    None = 0,
    Flicker,
    Pulse,
    Strobe
};

//=============================================================================================================
// LightBuffer - Matches layout in ModelPShader.hlsl (register b1)
//=============================================================================================================
constexpr int MAX_LIGHTS = 8;                                     // This must match the Pixel Shader
// GLOBAL (scene) LIGHT CEILING: 409 on every platform.  The lights live in one constant/uniform buffer of 16 + 160 * N
// bytes, and a DirectX constant buffer stops at 64 KB.  Shaders loop only over the live count, so unused room costs nothing.
// OpenGL and Vulkan devices may allow smaller uniform blocks (16 KB, so 102 lights, is all they guarantee): those
// renderers report the device limit to LightsManager, which shrinks the shader's array before it is compiled.
// Each shader repeats the number as MAX_GLOBAL_LIGHTS: ModelPixel.hlsl, DX12NativeModelPixel.hlsl, ModelPixel.glsl,
// ModelPixel.metal and the inline fragment shader in VULKAN_Renderer.cpp.  Change them together.
constexpr int MAX_GLOBAL_LIGHTS = 409;

//=============================================================================================================
// Corrected LightStruct - 160 bytes total (Matches ModelPixel.hlsl LightStruct)
// IMPORTANT: Do NOT force 256-byte stride here. HLSL arrays use the HLSL struct size as the stride.
// If CPU stride differs from HLSL stride, lights will be read incorrectly and models can appear black.
//=============================================================================================================
struct LightStruct
{
    XMFLOAT3 position;
    float _pad0;
    XMFLOAT3 direction;
    float _pad1;
    XMFLOAT3 color;
    float _pad2;
    XMFLOAT3 ambient;
    float intensity;
    XMFLOAT3 specularColor;
    float _pad3;

    float range;
    float angle;
    int type;
    int active;

    int animMode;
    float animTimer;
    float animSpeed;
    float baseIntensity;

    float animAmplitude;
    int   castShadows;                          // 1 = this light renders a shadow map (was _pad4; shaders keep it as padding)
    float innerCone;
    float outerCone;

    float lightFalloff;
    float Shiningness;
    float Reflection;
    float _pad5[1];

    // === MANDATORY ADDITION TO MATCH CPU ===
    float _pad6[4]; // Final 16 bytes padding to 160 bytes total
};

struct alignas(16) LightBuffer
{
    int numLights;
    float padding[3];                           // Padding to 16-byte alignment
    LightStruct lights[MAX_LIGHTS];
};

struct alignas(16) GlobalLightBuffer
{
    int numLights;
    // Always 0.  The HLSL shaders add it to the light index: an index the compiler cannot trace keeps fxc from walking
    // all MAX_GLOBAL_LIGHTS array slots (over 3 minutes to compile without it, 8 seconds with it).
    int indexBase;
    float padding[2];                           // Padding to 16-byte alignment
    LightStruct lights[MAX_GLOBAL_LIGHTS];
};
static_assert(sizeof(LightStruct) == 160, "LightStruct must match the 160 byte shader layout");
static_assert(sizeof(GlobalLightBuffer) <= 65536, "GlobalLightBuffer exceeds the 64 KB constant buffer limit");
// Bytes a renderer has to upload for `count` live lights (the shaders never read past them).
inline size_t GlobalLightBytes(int count) { return 16u + static_cast<size_t>(count) * sizeof(LightStruct); }

//=============================================================================
// Shadow Mapping - shared by all renderers (DX11 / DX12 / OpenGL / Vulkan)
//=============================================================================
// Budget per frame:
//   1 directional light  -> t8  dirShadowMap     (Texture2D, orthographic)
//   8 spot lights        -> t9  localShadowMaps  (Texture2DArray, 1 slice each)
//   4 point lights       -> t9  localShadowMaps  (6 consecutive slices each: +X -X +Y -Y +Z -Z)
// The caps above are the hard GPU layout limits; config.myConfig.maxSpotShadows /
// maxPointShadows / shadowsEnabled lower them at runtime (Video settings tab).
//
// Matrices held by ShadowFrameData are row-major, row-vector convention
// (clip = float4(worldPos,1) * M) - the same convention as XMMATRIX.
// Upload rule (matches the existing b0 ConstantBuffer handling):
//   HLSL (DX11/DX12) : ShadowPackGPU(..., transposeForHLSL=true)  and mul(v, M) in shader
//   GLSL (GL/Vulkan) : ShadowPackGPU(..., transposeForHLSL=false) and M * v    in shader
//=============================================================================
constexpr int MAX_SPOT_SHADOWS         = 8;
constexpr int MAX_POINT_SHADOWS        = 4;
constexpr int MAX_LOCAL_SHADOW_SLICES  = MAX_SPOT_SHADOWS + MAX_POINT_SHADOWS * 6;   // 32
constexpr int SHADOW_TARGET_DIRECTIONAL = -1;                                         // ShadowView::target for the dir map

#ifdef None
#pragma push_macro("None")
#undef None
#define CPGE_NONE_SUSPENDED
#endif
// NOTE: X11 defines None as a macro (0L); it is suspended above while
// this enum is declared, then restored below so X11 code (e.g.
// glXMakeCurrent(..., None, ...)) keeps working.
enum class ShadowKind : int
{
    None        = 0,
    Directional = 1,
    Spot        = 2,
    Point       = 3
};

// GPU layout of cbuffer ShadowBuffer : register(b6) / layout(std140, binding=6).
// MUST match ModelPixel.hlsl, DX12NativeModelPixel.hlsl, ModelPixel.glsl and the
// Vulkan inline 3D fragment shader exactly.  2240 + 16 * MAX_GLOBAL_LIGHTS bytes.
// displayBrightness / displayContrast ride along in b6 because every renderer uploads it
// every frame (even with shadows off); the model pixel shaders apply them to the final colour.
struct alignas(16) ShadowBufferData
{
    float lightViewProj[16];                                // Directional light view-projection
    float shadowBias;                                       // Directional depth bias
    float shadowStrength;                                   // Shadow darkness [0-1]
    float useShadowMap;                                     // 1.0 = t8 holds a valid directional map
    float shadowMapSize;                                    // Directional map resolution (PCF texel size)
    float localViewProj[MAX_LOCAL_SHADOW_SLICES][16];       // Spot slices + point cube faces
    int   lightShadowInfo[MAX_GLOBAL_LIGHTS][4];            // Per global light: x=ShadowKind, y=first slice
    float localBias;                                        // Spot/point depth bias
    float useLocalShadows;                                  // 1.0 = t9 holds valid slices
    float localMapSize;                                     // Local slice resolution (PCF texel size)
    float displayBrightness;                                // config.myConfig.brightness (0.5 - 1.5, 1 = neutral)
    float displayContrast;                                  // config.myConfig.contrast   (0.5 - 1.5, 1 = neutral)
    float reflectionScale;                                  // Scene reflection strength; 0 = scene probe off (see ReflectionFrame)
    float reflectionMaxMip;                                 // Highest mip index of the scene probe cubemap
    float reflectionBlur;                                   // Extra mip bias added to the roughness-driven probe lookup
    float planarParams[4];                                  // x = planar reflection scale (0 = off), y = distortion, z/w = 1/screen width, 1/screen height
    float planarPlanes[4][4];                               // Per planar slice: xyz = plane normal (faces the viewer), w = plane constant d (dot(n,p)+d = 0)
};
static_assert(sizeof(ShadowBufferData) == 2240 + MAX_GLOBAL_LIGHTS * 16, "ShadowBufferData size must to match the shader ShadowBuffer layout");

// One depth-only render target for the shadow pass.
struct ShadowView
{
    float viewProj[16];                                     // Row-major, row-vector
    int   target;                                           // SHADOW_TARGET_DIRECTIONAL or local slice 0..31
    int   kind;                                             // ShadowKind
    float lightPos[3];                                      // Spot/point light position (caster culling)
    float range;                                            // Spot/point range; <= 0 means no range culling
};

// World-space bounding sphere of one model, supplied by the renderer.
struct ShadowCaster
{
    float center[3];
    float radius;
};

// Everything a renderer needs for one frame of shadows.
struct ShadowFrameData
{
    bool  enabled         = false;                          // false = skip the depth pass, shaders see useShadowMap=0
    bool  hasDirectional  = false;
    int   localSlicesUsed = 0;
    int   dirMapSize      = 2048;
    int   localMapSize    = 1024;
    float dirViewProj[16] = {};
    float localViewProj[MAX_LOCAL_SHADOW_SLICES][16] = {};
    int   lightKind[MAX_GLOBAL_LIGHTS]       = {};          // ShadowKind per uploaded global light
    int   lightFirstSlice[MAX_GLOBAL_LIGHTS] = {};
    std::vector<ShadowView> views;                          // Depth passes to render this frame
};

// Resolution helpers (read config.myConfig.shadowQuality).
int  ShadowDirMapSizeFromConfig();
int  ShadowLocalMapSizeFromConfig();

// Plans this frame's shadow views.  `lights` MUST be the same vector (same order) the
// renderer uploads to the GlobalLightBuffer - only the first MAX_GLOBAL_LIGHTS are used.
// `casters` are world-space spheres of every model that casts shadows (used to fit the
// directional frustum).  `camPos` centres the directional frustum when the scene is
// larger than config.myConfig.shadowDistance.
void BuildShadowFrame(const std::vector<LightStruct>& lights,
                      const std::vector<ShadowCaster>& casters,
                      const float camPos[3],
                      ShadowFrameData& out);

// Fills the GPU constant block for this frame.
void ShadowPackGPU(const ShadowFrameData& frame, bool transposeForHLSL, ShadowBufferData& out);

// True when `caster` can affect `view` (range test for spot/point, always true for directional).
bool ShadowViewAffectsCaster(const ShadowView& view, const ShadowCaster& caster);

// out = a * b (row-major, row-vector).  `out` may not alias a or b.
void ShadowMat4Mul(const float a[16], const float b[16], float out[16]);

// Builds the world-space sphere for a model.  world is row-major row-vector (XMMATRIX /
// XMFLOAT4X4 byte layout); scale is the per-vertex scale the vertex shader applies BEFORE
// world (pass 1,1,1 when the scale is already baked into world).
void ShadowMakeWorldSphere(const float localCenter[3], float localRadius,
                           const float scale[3], const float world[16],
                           ShadowCaster& out);

//=============================================================================
// Scene Reflections - shared by all renderers (DX11 / DX12 / OpenGL / Vulkan)
//=============================================================================
// A procedural sky/environment cubemap (with a full mip chain for roughness) is built on the
// CPU from the scene lights and uploaded by each renderer into its own cube texture.  Models
// that have no environment map of their own (useEnvMap == 0) sample it from a SEPARATE slot,
// "sceneProbe": t10 (DX11 / DX12), texture unit 10 (OpenGL), set 2 binding 4 (Vulkan).  It is
// bound once per frame by the renderer, so per-model state is untouched.  Strength / blur /
// max mip travel in the ShadowBuffer (b6) tail floats, which every renderer already uploads
// each frame; reflectionScale == 0 means "probe off".
//
// Face order +X -X +Y -Y +Z -Z.  Texel (px,py) of face f maps to a direction with the standard
// cube-map table used by D3D11, D3D12, OpenGL and Vulkan (identical in all four).
// Pixels are RGBA8 (linear values), mip 0 first, tightly packed rows.
//
// Config (all optional keys in GameConfig.cfg, not checksummed):
//   reflectionsEnabled : master switch (live)
//   reflectionQuality  : 0=Low 64px  1=Medium 128px  2=High 256px  (cube size, needs restart)
//   reflectionStrength : 0.0 - 2.0 multiplier (live)
//   reflectionBlur     : 0.0 - 3.0 extra mip bias, softens all reflections (live)
//   reflectionUpdate   : 0=Slow (1 s)  1=Normal (0.25 s)  2=Every frame  - how fast the probe
//                        follows light changes (live)
//=============================================================================
constexpr int REFLECTION_MAX_MIPS = 9;                           // 256 -> 1 texel

struct ReflectionProbe
{
    int      requestedSize = 0;                                  // Optional: size for the FIRST build (renderer whose texture already exists); 0 = from config
    int      size     = 0;                                       // Face edge in texels at mip 0 (0 = never built)
    int      mipCount = 0;
    uint32_t signature = 0;                                      // Hash of the inputs the pixels were built from
    float    sinceBuild = 0.0f;                                  // Seconds since the last rebuild (throttle)
    uint64_t version  = 0;                                       // Incremented on every rebuild; renderers compare to re-upload
    std::vector<uint8_t> data[6][REFLECTION_MAX_MIPS];           // [face][mip] RGBA8
};

// Per-frame state read by the renderers' material setup and by ShadowPackGPU.
struct ReflectionFrame
{
    bool  active  = false;                                       // Scene probe is bound at t5 for models without their own map
    float scale   = 1.0f;                                        // config reflectionStrength
    float maxMip  = 0.0f;
    float blur    = 0.0f;
};
extern ReflectionFrame g_reflectionFrame;

int  ReflectionProbeSizeFromConfig();                            // 64 / 128 / 256 from config reflectionQuality
int  ReflectionMipCount(int size);                               // log2(size) + 1, capped at REFLECTION_MAX_MIPS
inline int ReflectionMipSize(int size, int mip) { int s = size >> mip; return s < 1 ? 1 : s; }

// Rebuilds `probe` when it has never been built, or the lights changed and the throttle allows.
// The cube size is taken from the config at the first build and then kept.  Returns true when
// the pixel data changed and must be (re)uploaded.
// `lights` is the same vector the renderer uploads to the GlobalLightBuffer.
bool ReflectionProbeUpdate(const std::vector<LightStruct>& lights, float deltaTime, ReflectionProbe& probe);

// Publishes g_reflectionFrame for this frame.  `resourceReady` = the renderer owns a valid cube
// texture for `probe`.  Call once per frame BEFORE ShadowPackGPU / material setup.
void ReflectionFrameSet(const ReflectionProbe& probe, bool resourceReady);

//-----------------------------------------------------------------------------
// Live scene capture into the reflection cube (config reflectionLive)
//-----------------------------------------------------------------------------
// The renderers also keep a second cube (the "capture cube") that holds the real scene seen from the
// camera: each captured face is first filled with the matching face of the sky probe, then every model is
// drawn over it with a 90 degree camera, and after the sixth face of a cycle the mip chain is regenerated.
// One face is captured per frame (a cycle takes 6 frames) and a new cycle starts after the interval of
// config reflectionUpdate (1 s / 0.25 s / immediately).  Until the first cycle completes (ready == false)
// the sky cube stays bound at t10.  While a face is being drawn the SKY cube is bound instead, so the capture
// target is never sampled and written at once; planar reflection is switched off for those draws.
struct ReflectionCapture
{
    bool  ready      = false;                            // A full cycle completed: bind the capture cube
    bool  cycling    = false;
    int   nextFace   = 0;                                // 0-5, face order +X -X +Y -Y +Z -Z
    float sinceCycle = 0.0f;
    float origin[3]  = { 0.0f, 0.0f, 0.0f };             // Capture point (camera position when the cycle started)
};
extern ReflectionCapture g_reflectionCapture;

// Advances the schedule.  Returns true when `face` must be captured this frame; lastFace is true on the
// sixth face of a cycle (regenerate mips, then set g_reflectionCapture.ready).
bool ReflectionCaptureNext(float deltaTime, const float cameraPos[3], int& face, bool& lastFace);
void ReflectionCaptureReset();                           // Renderer teardown / live capture switched off

// Camera for one cube face (row-vector float[16], see the Planar helpers).  90 degree fov, aspect 1.
// zeroToOne: projection depth [0,1] (DX, Vulkan) instead of [-1,1] (OpenGL).  flipY: the API's render
// target row order is opposite to the cube table's (OpenGL, Vulkan) - projection Y is negated, which also
// reverses the winding, so cull modes must be off while capturing.
void ReflectionCaptureFaceCamera(int face, const float origin[3], float nearZ, float farZ,
                                 bool zeroToOne, bool flipY, float outView[16], float outProj[16]);

//=============================================================================
// Planar Reflections - shared by all renderers (DX11 / DX12 / OpenGL / Vulkan)
//=============================================================================
// Floors / water / mirrors show a real mirrored render of the scene.  A model is a "planar
// reflector" when ModelInfo::planarReflector is set OR its name contains one of the tags
// "_mirror", "_water", "_planar" (case-insensitive) - an artist can tag a mesh in Blender.
//
// Planes: the reflecting surface of each reflector is found from its mesh (the dominant flat
// facing, see ModelComputePlanarLocalPlane) and may have ANY orientation and height.  Reflectors on
// the same plane share one render; up to MAX_PLANAR_PLANES (config planarMaxPlanes) different planes
// are rendered per frame, each into its own slice of a texture array.  A reflector seen from behind
// is skipped.  Each reflector's slice index travels in MaterialBuffer (PlanarIndex).
//
// Per frame, in this order:
//   1. PlanarBeginPlan()                       - clear the plane list
//   2. ModelPlanarRegister() for every reflector  (world matrices of this frame)
//   3. PlanarFrameBegin()                      - decides active / re-render; BEFORE the shadow pass, so
//                                                ShadowPackGPU (b6) already knows the planes this frame
//   4. after the shadow pass: for each plane i, PlanarBuildCamera() and a mirror render of every
//      non-reflector model into slice i (oblique near plane on the plane, x-flipped projection so
//      the mirror's winding flip cancels), then g_planarFrame.hasImage = true
//   5. bind the array as "planarMap" (t11 DX, unit 11 GL, set 2 binding 5 Vulkan)
// Reflector pixels sample slice PlanarIndex with uv = (1 - fragX/W, fragY/H) (the x flip above),
// faded by roughness and a Fresnel-like view term, rippled by the normal-map detail.
//
// Matrix convention for these helpers: raw float[16] in ROW-VECTOR layout (clip = [p 1] * V * P).
// XMMATRIX bytes, and glm::mat4 bytes, are both already in that layout.
//
// Config (optional keys in GameConfig.cfg, not checksummed):
//   planarEnabled    : master switch (live)
//   planarQuality    : 0=640x360  1=960x540  2=1280x720 render target size (needs restart)
//   planarStrength   : 0.0 - 1.0 global multiplier (live)
//   planarDistortion : 0.0 - 1.0 normal-map ripple of the reflection (live)
//   planarUpdate     : 0=every frame  1=every 2nd frame  2=every 3rd frame (live)
//   planarMaxPlanes  : 1 - 4 distinct planes rendered per frame (live)
//=============================================================================
constexpr int MAX_PLANAR_PLANES = 4;

struct PlanarPlane
{
    float n[3] = { 0.0f, 1.0f, 0.0f };                       // Unit normal, pointing to the side the viewer is on
    float d    = 0.0f;                                       // dot(n, p) + d == 0 on the plane
};

struct PlanarFrame
{
    bool        active          = false;                     // Reflectors sample the planar array this frame
    bool        renderThisFrame = false;                     // Re-render the mirror passes this frame
    bool        hasImage        = false;                     // The mirror passes have completed at least once
    int         planeCount      = 0;
    PlanarPlane planes[MAX_PLANAR_PLANES];
    int         frameCounter    = 0;
    uint32_t    renderedSignature = 0;                       // Plane hash at the last re-render
    float       screenW         = 1.0f;
    float       screenH         = 1.0f;
};
extern PlanarFrame g_planarFrame;

int  PlanarWidthFromConfig();                                // 640 / 960 / 1280
int  PlanarHeightFromConfig();                               // 360 / 540 / 720

// True when `name` carries a reflector tag (_mirror / _water / _planar), case-insensitive.
bool PlanarNameIsReflector(const std::wstring& name);

// World plane of a mesh surface given in local space: point pLocal, normal nLocal.  `scale` is applied
// first, then `world` (row-vector, row-major float[16]).  outN is a unit normal.
void PlanarWorldPlane(const float nLocal[3], const float pLocal[3], const float scale[3], const float world[16],
                      float outN[3], float* outD);

// Clears the plane list (start of the per-frame planning).
void PlanarBeginPlan();

// Adds a plane (n unit, d) or merges it into a coplanar one already listed.  Returns the slice index,
// or -1 when planar reflections are off or MAX(config planarMaxPlanes) planes are already in use.
int  PlanarRegisterPlane(const float n[3], float d);

// Builds the mirrored camera for the plane (n, d).  `zeroToOne` = projection depth range is [0,1]
// (DX, Vulkan) instead of [-1,1] (OpenGL).  outCamPos is the reflected eye (use it for shading).
void PlanarBuildCamera(const float view[16], const float proj[16], const float camPos[3],
                       const float n[3], float d, bool zeroToOne,
                       float outView[16], float outProj[16], float outCamPos[3]);

// Per-frame decision after every reflector was registered.  `resourceReady` = the renderer owns a valid
// array target; screenW/H = main back buffer size in pixels.  Sets g_planarFrame (read by ShadowPackGPU and
// the material setup) and returns renderThisFrame.  `active` is true on every frame that has planes, because
// the mirror passes of THIS frame run before any reflector is drawn.
bool PlanarFrameBegin(bool resourceReady, float screenW, float screenH);

//=============================================================================
// Per-Renderer Light Consumption Reference
//=============================================================================
// LightStruct / LightBuffer / GlobalLightBuffer compile on ALL renderers.
// The upload path from CPU to GPU differs per pipeline:
//
//   DX11  — GlobalLightBuffer to b3 (SLOT_GLOBAL_LIGHT_BUFFER) via
//            PSSetConstantBuffers(); LightBuffer to b1 via UpdateModelLighting().
//            AnimateLights(dt) must run in DXRenderFrame BEFORE the upload.
//
//   DX12  — GlobalLightBuffer to root param DX12_ROOT_PARAM_GLOBAL_LIGHT_BUFFER
//            via Map/Unmap on the upload heap (DX12Renderer.cpp).
//            LightBuffer to b1 via UpdateModelLighting() (11on12 context,
//            DX12Models.cpp).  AnimateLights(dt) must run in DX12RenderFrame
//            BEFORE UpdateConstantBuffers().
//
//   OpenGL — GlobalLightBuffer to UBO at GLSL_BINDING_GLOBAL_LIGHT (3) via
//             glBufferSubData + glBindBufferBase (OpenGLRenderer.h/.cpp).
//             Embedded fallback shaders receive per-light data via individual
//             glUniform* calls.  AnimateLights(dt) must run in OpenGLRenderFrame
//             BEFORE GetAllLights().
//
//   Vulkan — GlobalLightBuffer to a per-frame UBO at set=2 binding=0 of the
//             3D pipeline (m_lightUBO[frame], VULKAN_RenderFrame.cpp), same
//             layout and light model as DX b3 / GL binding 3.  AnimateLights(dt)
//             must run in RenderGamePlay BEFORE the UBO upload.
//=============================================================================
#if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
    // DX path: SLOT_LIGHT_BUFFER (1) and SLOT_GLOBAL_LIGHT_BUFFER (3)
    // are defined in Includes.h and consumed by Models.cpp / DXRenderFrame.cpp /
    // DX12Renderer.cpp / DX12Models.cpp.
#elif defined(__USE_OPENGL__)
    // OpenGL path: GLSL_BINDING_GLOBAL_LIGHT (3) is declared in OpenGLRenderer.h.
    // The UBO is bound via glBindBufferBase and updated per frame in
    // OpenGLRenderFrame.cpp with glBufferSubData before the model draw loop.
#elif defined(__USE_VULKAN__)
    // Vulkan path: GlobalLightBuffer is copied into the per-frame set=2 UBO
    // (VULKAN_RenderFrame.cpp RenderGamePlay); ShadowBufferData into the set=2
    // shadow UBO by RenderShadowPassVK.  LightBuffer (per-model) is CPU-side only.
#endif

//=============================================================================
// Light Class Declaration
//=============================================================================
class Light {
public:
    Light(const std::string& name, LightStruct myLight);

    void SetPosition(const XMFLOAT3& pos);
    void SetDirection(const XMFLOAT3& dir);
    void SetColor(const XMFLOAT3& color);
    void SetAmbient(const XMFLOAT3& amb);
    void SetIntensity(float intensity);
    void SetRange(float range);
    void SetAngle(float angle);
    void SetActive(bool state);

    LightStruct GetStruct() const;

private:
    LightStruct data;
};

//=============================================================================
// VectorLight - one DYNAMIC light of the vector games (street lamp, stand floodlight, torch ...)
//-----------------------------------------------------------------------------
// The vector renderers have no per-pixel shading, so these lights act in two ways:
//   1. LightsManager::VectorLightAt(worldPos) returns how strongly all registered lights reach a point (0..1) - games use it to BRIGHTEN the models near a lamp
//      (a grandstand under its floodlights, a car passing under a street lamp).
//   2. SubmitVectorLights() (main.cpp) draws what each light does to the scene: a warm POOL of translucent light on the lit surface and a camera-facing HALO round the fixture.
// Vector lights live in their own list, NOT in lightMap, so the 3D model pipeline (GetAllLights -> pixel shader) never picks them up by accident; MakePointLightStruct() converts
// one to a real POINT LightStruct when a game wants it in that pipeline too.  The list is rebuilt EVERY FRAME (BeginVectorLights, then AddVectorLight per visible lamp).
//=============================================================================
enum class VectorLightKind : int
{
    Street = 0,                                 // a road lamp: a round warm pool on the tarmac
    Flood,                                      // a floodlight under a roof: a patch of light over seats / ground
    Torch,                                      // a flickering wall torch (orange)
    Generic                                     // anything else
};

struct VectorLight
{
    MyVector pos;                                                   // world position of the fixture: the halo is centred here
    MyColor  color = MyColor(255, 214, 140, 255);                   // light colour (alpha is ignored)
    float    radius = 12.0f;                                        // reach in world units: VectorLightAt() falls to zero at this distance
    float    intensity = 1.0f;                                      // 0..1 strength - callers fold their fog / distance fade into it when they register the light
    float    glowSize = 2.4f;                                       // radius of the camera-facing halo, world units
    VectorLightKind kind = VectorLightKind::Street;
    MyVector surface;                                               // centre of the lit patch (the road under a street lamp, the seats under a floodlight)
    MyVector axisU, axisV;                                          // unit vectors spanning the lit surface (e.g. along the road / across it)
    float    lenU = 0.0f, lenV = 0.0f;                              // half-extents of the lit ellipse along axisU / axisV (0 = no pool, halo only)
    bool     nearEdgeSort = false;                                  // sort the pool at its NEAR edge instead of its centre: a pool lying on a BANDED ground (Racing's road) must be drawn after every strip under it (see SubmitVectorLights)
};

class LightsManager {
public:
    // ---- STAR LIGHT by distance and occlusion (space scenes) --------------------------------------------------------------------------------------------------------------------------------
    // StarLightAtDistance: 0..1 strength of a star's light at `distance` from its centre: inverse-square fall-off, half of the star's full strength at 3 star radii + 4 km, scaled by its luminosity, never below
    // `minimum`.  SphereShadowVisibility: 0..1 how much of the star (at `to`) a viewer at `from` can see past the spheres (planets, stations, moons) in the way: a sphere whose centre projects between the two
    // points shades the viewer according to how closely the line passes it, with a smooth penumbra a quarter of the radius wide.  Multiply the two for the light a point receives.
    static float StarLightAtDistance(float luminosity, float starRadius, float distance, float minimum = 0.03f)
    {
        const float ref = starRadius * 3.0f + 4000.0f, v = luminosity * 1.15f * ref * ref / (ref * ref + distance * distance); return v < minimum ? minimum : (v > 1.0f ? 1.0f : v);
    }
    static float SphereShadowVisibility(const MyVector& from, const MyVector& to, const MyVector* centres, const float* radii, int count)
    {
        const MyVector d = to - from; const float len = d.Magnitude(); if (len < 1.0f || !centres || !radii) return 1.0f; const MyVector u = d * (1.0f / len); float vis = 1.0f;
        for (int i = 0; i < count; ++i)
        {
            const MyVector pc = centres[i] - from; const float t = pc.Dot(u); if (t <= 0.0f || t >= len) continue;
            const float off = (pc - u * t).Magnitude(), pen = radii[i] * 0.25f + 1.0f, k = (off - (radii[i] - pen)) / (2.0f * pen), c = k < 0.0f ? 0.0f : (k > 1.0f ? 1.0f : k), s = c * c * (3.0f - 2.0f * c);
            if (s < vis) vis = s;
        }
        return vis;
    }
    void CreateLight(const std::wstring& name, LightStruct type);
    void UpdateLight(const std::wstring& name, const LightStruct& updatedData);
    bool GetLight(const std::wstring& name, LightStruct& outData);
    void RemoveLight(const std::wstring& name);
    void AnimateLights(float deltaTime);
    int  GetLightCount();
    // ---- the device's global light limit (OpenGL / Vulkan; DirectX and Metal always take MAX_GLOBAL_LIGHTS) ----
    static void SetUniformBlockLimit(uint64_t blockBytes);         // GL_MAX_UNIFORM_BLOCK_SIZE / maxUniformBufferRange
    static int  DeviceLightLimit();                                // lights the shaders were built for
    static void ApplyDeviceLightLimit(std::string& shaderSource);  // rewrites the MAX_GLOBAL_LIGHTS #define before compiling

    void ClearLights();                                            // Remove all lights — call at the start of each scene load

    // ---- ready-made 3D-pipeline lights for any scene (they create or replace by name, so call them every frame to animate) ----
    // A shadowed warm key light, a cool fill and an orange rim light, all directional: "<prefix>.key", ".fill" and ".rim".
    // `scale` multiplies every light's intensity AND ambient together (1.0 = the original rig); a scene that also adds
    // its own spot lights (e.g. Classic Pinball's head/panel spots) can pass a lower scale so the combined result does
    // not overexpose and wash out the key light's shadow.
    void SetStudioRig(const std::wstring& prefix, float scale = 1.0f);
    // A coloured spot light at `pos` shining along `dir` (world space, any length).  inner/outer are cone angles in radians;
    // the shader attenuates by 1/(1 + distance^falloff), so a falloff below 1 gives a pool that visibly reaches the surface.
    void SetSpotLight(const std::wstring& name, const MyVector& pos, const MyVector& dir, const MyColor& color,
                      float intensity, float range, float inner, float outer, float falloff);

    std::vector<LightStruct> GetAllLights();

    //=========================================================================================================
    //  VECTOR LIGHTING  (merged in from the vector renderers: main.cpp's SubmitMesh / SubmitShadow and VectorRender.cpp)
    //  The vector games used to keep their own lighting globals (a sun direction in the frame state, g_meshLight, g_meshFlat, a hard-coded shadow
    //  direction).  They all live here now, so every game that needs lighting goes through ONE system.  Everything below is touched only from the
    //  render thread, so (unlike the model-light map above) it takes no lock: these are plain inline reads on the hottest path of the vector renderer.
    //=========================================================================================================

    // ---- the SUN: one directional light shared by every vector model ----
    // `towardLightView` = unit vector TOWARD the light in VIEW space (what the per-face Lambert term needs); `ambient` + `diffuse` are the floor and the
    // range of a face's brightness (0.30 + 0.70 = a face turned straight to the sun is 1.0).  Called once per frame by the scene set-up.
    void SetVectorSun(const MyVector& towardLightView, float ambient = 0.30f, float diffuse = 0.70f)
    {
        vecSunView = towardLightView.Normalized(); vecAmbient = ambient; vecDiffuse = diffuse;
    }
    const MyVector& GetVectorSunView() const { return vecSunView; }
    float GetVectorAmbient() const { return vecAmbient; }                           // the ambient / diffuse terms of VectorLambert (so a game can set a per-model light and restore it)
    float GetVectorDiffuse() const { return vecDiffuse; }
    // The per-face brightness (before the face's own tone / quantising): ambient + diffuse * max(0, n . sun).  `nView` = the face normal in view space.
    float VectorLambert(const MyVector& nView) const
    {
        const float d = nView.Dot(vecSunView);
        return vecAmbient + vecDiffuse * (d > 0.0f ? d : 0.0f);
    }
    // The direction the sun's rays TRAVEL (down and away from the sun, world space): used to throw drop shadows onto the ground plane.
    const MyVector& GetVectorLightTravel() const { return vecTravel; }
    void SetVectorLightTravel(const MyVector& t) { vecTravel = t.Normalized(); }
    // A 3D-pipeline copy of the sun: a DIRECTIONAL LightStruct (direction = the way the rays travel, supplied in world space by the caller) so a game that mixes vector
    // models with real models can feed both the same light.
    LightStruct MakeSunLightStruct(const MyVector& rayDirWorld) const;

    // ---- global BRIGHTNESS: the torch-light / night dimming for everything the vector renderer draws (1 = normal) ----
    // Faces with their own fixed paint ignore the instance colour, so dimming the colour would not touch them; this multiplier hits EVERY face, glowing ones included.
    void  SetVectorBrightness(float b) { vecBrightness = b; }
    float GetVectorBrightness() const  { return vecBrightness; }
    // ---- global light TINT: a colour multiplier (1,1,1 = none) applied to every lit face of a mesh, fixed-paint faces included - a warm lamp tints the model warm.  Games set it for one model's draw and restore it. ----
    void SetVectorTint(float r, float g, float b) { vecTintR = r; vecTintG = g; vecTintB = b; vecTinted = (r != 1.0f || g != 1.0f || b != 1.0f); }
    bool  VectorTinted() const { return vecTinted; }                                // false for the (nearly always) untinted case: the renderer skips the three multiplies
    float GetVectorTintR() const { return vecTintR; }
    float GetVectorTintG() const { return vecTintG; }
    float GetVectorTintB() const { return vecTintB; }
    // ---- FLAT mode: every face is drawn in the instance colour at full brightness, ignoring the paint and the lighting (a plain silhouette, e.g. a hit outline) ----
    void SetVectorFlat(bool f) { vecFlat = f; }
    bool GetVectorFlat() const { return vecFlat; }

    // RAII helpers: set the brightness / flat mode for one scope and restore the previous value afterwards, so nested scopes and early returns stay correct.
    class VectorBrightnessScope
    {
    public:
        VectorBrightnessScope(LightsManager& lm, float b) : m_lm(lm), m_old(lm.GetVectorBrightness()) { lm.SetVectorBrightness(b); }
        ~VectorBrightnessScope() { m_lm.SetVectorBrightness(m_old); }
        VectorBrightnessScope(const VectorBrightnessScope&) = delete;
        VectorBrightnessScope& operator=(const VectorBrightnessScope&) = delete;
    private:
        LightsManager& m_lm; float m_old;
    };
    class VectorFlatScope
    {
    public:
        VectorFlatScope(LightsManager& lm, bool f) : m_lm(lm), m_old(lm.GetVectorFlat()) { lm.SetVectorFlat(f); }
        ~VectorFlatScope() { m_lm.SetVectorFlat(m_old); }
        VectorFlatScope(const VectorFlatScope&) = delete;
        VectorFlatScope& operator=(const VectorFlatScope&) = delete;
    private:
        LightsManager& m_lm; bool m_old;
    };

    // ---- DYNAMIC vector lights (street lamps, floodlights, torches): rebuilt every frame ----
    static constexpr int kMaxVectorLights = 360;                        // hard cap: a scene never needs more, and the glow pass draws a few polygons per light
    void BeginVectorLights() { vecLights.clear(); }                     // call once per frame BEFORE registering lights
    bool AddVectorLight(const VectorLight& l);                          // false when the list is full (the light is dropped: it is only decoration)
    const std::vector<VectorLight>& GetVectorLights() const { return vecLights; }
    // How strongly the registered lights reach `worldPos`, 0..1 (smooth squared fall-off to zero at each light's radius, summed, clamped).  Use it to brighten the models near a lamp.
    float VectorLightAt(const MyVector& worldPos) const;
    // Same fall-off, but per colour channel (each 0..1): what colour the nearby lamps cast on something at `worldPos`.
    void VectorLightColourAt(const MyVector& worldPos, float& r, float& g, float& b) const;
    // Converts a vector light to a POINT LightStruct for the 3D model pipeline (position, colour, range and intensity carried over).
    LightStruct MakePointLightStruct(const VectorLight& l) const;

private:
    std::unordered_map<std::wstring, LightStruct> lightMap;
    std::mutex mtx;

    // vector lighting state (see the VECTOR LIGHTING section above); the defaults are the values the vector games always used
    MyVector vecSunView = MyVector(-0.40f, 0.60f, -0.70f).Normalized();         // toward the sun, view space: up-left, toward the viewer
    float    vecAmbient = 0.30f, vecDiffuse = 0.70f;
    MyVector vecTravel  = MyVector(-0.35f, -1.0f, -0.25f).Normalized();         // the way the shadow-casting rays travel (world space)
    float    vecBrightness = 1.0f;
    float    vecTintR = 1.0f, vecTintG = 1.0f, vecTintB = 1.0f; bool vecTinted = false;   // see SetVectorTint
    bool     vecFlat = false;
    std::vector<VectorLight> vecLights;
};

// X11's None macro was suspended above (before the enum declarations
// that use None as an enumerator). Restore it here, at the end of this
// header, so X11 code after the includes (e.g. glXMakeCurrent(...,
// None, ...)) keeps working. The restore must be at end-of-header,
// not right after each enum: enumerator uses later in this header
// (default member initialisers such as TunnelSpinCycle::None) are
// parsed while the macro is suspended.
#ifdef CPGE_NONE_SUSPENDED
#pragma pop_macro("None")
#undef CPGE_NONE_SUSPENDED
#endif
