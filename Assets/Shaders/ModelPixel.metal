// ModelPixel.metal — Metal fragment shader for the 3D geometry pipeline
// Translated from the Vulkan embedded GLSL (k_glsl3DFrag in VULKAN_Renderer.cpp),
// which is the authoritative source for the Metal binding model (the
// Assets/Shaders/ModelPixel.glsl file is the OpenGL path — it uses the old
// DX-style MaterialBuffer layout and is NOT what this shader implements).
//
// Binding model (matches METALRenderer::DrawModelsMetal):
//   vertex   buffer(1) = TransformUBO (224 B) | buffer(2) = MaterialUBO (96 B)
//   fragment buffer(0) = GlobalLightBuffer | buffer(1) = ShadowBufferData (2240 + 16 * MAX_GLOBAL_LIGHTS B)
//            buffer(2) = TransformUBO (camPos.w = receiveShadows) | buffer(3) = MaterialUBO
//            — vertex and fragment [[buffer]] indices are separate tables on
//            Metal, so the TransformUBO / MaterialUBO are bound in BOTH.
//   fragment texture(0..5) = diffuse / normal / ORM / AO / gloss / emissive
//   fragment texture(6) = dir shadow (depth compare) | (7) = local shadow array (depth compare)
//   fragment texture(8) = scene probe cube | (9) = planar map (2D array)
//   fragment sampler(0) = linear | sampler(1) = shadow compare | sampler(2) = probe (mip linear)
//
// Matrix / depth conventions: the light matrices produce D3D-style NDC depth
// in [0,1] (same as Vulkan), so the shadow reference is used directly — NO
// *0.5+0.5 remap (the OpenGL path remaps because GL depth is [-1,1]).
// Metal [[position]].xy is in pixels with origin top-left — the same
// convention as Vulkan's gl_FragCoord, so the planar UV math is unchanged.
//
// packed_float3 is used in the buffer structs so the CPU layout matches
// exactly (each vec3 + float pad = 16 bytes; LightStruct = 160 B).
// No debug modes in v1 (the Vulkan pipeline has none either — the debug
// buffer is an OpenGL-path feature).
//
// Each .metal file is self-contained (structs duplicated) — the CMake shader
// step passes no -I, so no shared MSL header is possible.
#include <metal_stdlib>
using namespace metal;

constant float PI = 3.14159265359;
constant int   MAX_GLOBAL_LIGHTS = 409;
constant int   MAX_LOCAL_SHADOW_SLICES = 32;
constant int   LIGHT_TYPE_DIRECTIONAL = 0;
constant int   LIGHT_TYPE_POINT = 1;
constant int   LIGHT_TYPE_SPOT = 2;
constant int   SHADOW_KIND_DIRECTIONAL = 1;
constant int   SHADOW_KIND_SPOT = 2;
constant int   SHADOW_KIND_POINT = 3;

// ── TransformUBO (224 B) ──
struct TransformUBO
{
    float4x4 model;
    float4x4 view;
    float4x4 proj;
    float4   camPos;    // xyz = camera position, w = receiveShadows
    float4   scale;
};

// ── MaterialUBO (96 B) — must match MetalMaterialUBO in METALRenderer.h ──
struct MaterialUBO
{
    packed_float3 Kd;       float metallic;
    packed_float3 Ka;       float roughness;
    packed_float3 emissive; float emissiveStrength;
    float normalScale; float useNormal;  float useORM;        float useAO;
    float useDiffuseMap; float useGlossMap; float useEmissiveMap; float planarStrength;
    float planarIndex;   float _pm1;         float _pm2;          float _pm3;
};

// ── LightStruct (160 B) — must match the CPU LightStruct in Lights.h ──
struct LightStruct
{
    packed_float3 position;      float _pad0;
    packed_float3 direction;     float _pad1;
    packed_float3 color;         float _pad2;
    packed_float3 ambient;       float intensity;
    packed_float3 specularColor; float _pad3;
    float range;  float angle;  int type;  int lActive;
    int   animMode; float animTimer; float animSpeed; float baseIntensity;
    float animAmplitude; float _pad4; float innerCone; float outerCone;
    float lightFalloff; float Shiningness; float Reflection; float _pad5;
    float4 _pad6;
};

// ── GlobalLightBuffer ──
struct GlobalLightBuffer
{
    int   globalLightCount;
    float _padGL0; float _padGL1; float _padGL2;
    LightStruct globalLights[MAX_GLOBAL_LIGHTS];
};

// ── ShadowBuffer (2240 + 16 * MAX_GLOBAL_LIGHTS B) — must match ShadowBufferData in Lights.h ──
struct ShadowBuffer
{
    float4x4 lightViewProj;
    float shadowBias; float shadowStrength; float useShadowMap; float shadowMapSize;
    float4x4 localViewProj[MAX_LOCAL_SHADOW_SLICES];
    int4     lightShadowInfo[MAX_GLOBAL_LIGHTS];
    float localBias; float useLocalShadows; float localMapSize; float displayBrightness;
    float displayContrast; float reflectionScale; float reflectionMaxMip; float reflectionBlur;
    float4 planarParams;     // x = planar scale (0 = off), y = distortion, zw = 1/screen size
    float4 planarPlanes[4];  // per planar layer: xyz = plane normal (faces the viewer), w = d
};

// ── Varyings from vertex_model ──
struct FragmentIn3D
{
    float4 position  [[position]];
    float3 worldPos;
    float3 normal;
    float2 texCoord;
    float3 viewDir;
    float3 tangent;
    float3 bitangent;
};

float3 FresnelSchlick(float c, float3 F0)
{
    return F0 + (1.0 - F0) * pow(clamp(1.0 - c, 0.0, 1.0), 5.0);
}

float DistributionGGX(float3 N, float3 H, float roughness)
{
    float a  = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float d  = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 0.001);
}

float GeometrySchlickGGX(float NdotV, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float GeometrySmith(float3 N, float3 V, float3 L, float roughness)
{
    return GeometrySchlickGGX(max(dot(N, V), 0.0), roughness)
         * GeometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

// Same light model as ModelPixel.hlsl / ModelPixel.glsl ProcessLight().
float3 ProcessLight(LightStruct light, float3 N, float3 V, float3 worldPos,
                    float roughness, float metallic, float3 albedo, float3 F0)
{
    if (light.lActive == 0) return float3(0.0);
    float3 L = float3(0.0);
    float  attenuation = 1.0;
    if (light.type == LIGHT_TYPE_DIRECTIONAL)
    {
        L = normalize(-light.direction);
    }
    else
    {
        float3 lightVec = light.position - worldPos;
        float  dist     = length(lightVec);
        L = normalize(lightVec);
        if (light.type == LIGHT_TYPE_POINT)
        {
            attenuation = clamp(1.0 - dist / light.range, 0.0, 1.0) / (1.0 + dist * dist);
        }
        else if (light.type == LIGHT_TYPE_SPOT)
        {
            float3 spotDir  = normalize(-light.direction);
            float  spotCos  = dot(spotDir, -L);
            float  spotFall = smoothstep(cos(light.outerCone), cos(light.innerCone), spotCos);
            float  distFall = 1.0 / (1.0 + pow(dist, light.lightFalloff));
            attenuation = spotFall * distFall;
        }
    }
    attenuation *= max(light.baseIntensity + light.intensity, 0.0);
    float NdotL = max(dot(N, L), 0.0);
    if (NdotL <= 0.0001) return float3(0.0);
    float3 H       = normalize(V + L);
    float  reflAdj = 1.0 + light.Reflection;
    float3 F   = FresnelSchlick(max(dot(H, V), 0.0), F0 * reflAdj);
    float  NDF = DistributionGGX(N, H, roughness / (1.0 + light.Shiningness));
    float  G   = GeometrySmith(N, V, L, roughness);
    float3 specular = (NDF * G * F) / (4.0 * max(dot(N, V), 0.0) * NdotL + 0.001);
    float3 kD = (float3(1.0) - F) * (1.0 - metallic);
    float3 diffuseColor  = kD * albedo / PI;
    float3 specularColor = specular * light.specularColor * reflAdj;
    return (diffuseColor + specularColor) * light.color * NdotL * attenuation;
}

// ── Shadows (raw visibility: 1 = lit, 0 = shadowed) ──
// Light matrices are D3D-style (depth 0..1, same as Vulkan).  Metal NDC y = -1 is
// the top row of the framebuffer, so uv = ndc * 0.5 + 0.5 with no flip.
float SampleDirShadow(float3 worldPos,
                      constant ShadowBuffer& sb,
                      depth2d<float> shadowMap, sampler shadowSampler)
{
    if (sb.useShadowMap < 0.5) return 1.0;
    float4 lc = sb.lightViewProj * float4(worldPos, 1.0);
    float3 p  = lc.xyz / lc.w;
    if (p.z > 1.0 || p.z < 0.0 || abs(p.x) > 1.0 || abs(p.y) > 1.0) return 1.0;
    float2 uv    = p.xy * 0.5 + 0.5;
    float  ref   = p.z - sb.shadowBias;
    float  texel = 1.0 / max(sb.shadowMapSize, 1.0);
    float  s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += shadowMap.sample_compare(shadowSampler, uv + float2(float(x), float(y)) * texel, ref);
    return s / 9.0;
}

float SampleLocalShadow(int slice, float3 worldPos,
                        constant ShadowBuffer& sb,
                        depth2d_array<float> localShadowMaps, sampler shadowSampler)
{
    if (sb.useLocalShadows < 0.5 || slice < 0 || slice >= MAX_LOCAL_SHADOW_SLICES) return 1.0;
    float4 lc = sb.localViewProj[slice] * float4(worldPos, 1.0);
    if (lc.w <= 0.0001) return 1.0;
    float3 p = lc.xyz / lc.w;
    if (p.z > 1.0 || p.z < 0.0 || abs(p.x) > 1.0 || abs(p.y) > 1.0) return 1.0;
    float2 uv    = p.xy * 0.5 + 0.5;
    float  ref   = p.z - sb.localBias;
    float  texel = 1.0 / max(sb.localMapSize, 1.0);
    float  s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += localShadowMaps.sample_compare(shadowSampler, uv + float2(float(x), float(y)) * texel,
                                                uint(slice), ref);
    return s / 9.0;
}

// Face order MUST match BuildShadowFrame() in Lights.cpp: +X -X +Y -Y +Z -Z.
int PointShadowFace(float3 v)
{
    float3 a = abs(v);
    if (a.x >= a.y && a.x >= a.z) return (v.x >= 0.0) ? 0 : 1;
    if (a.y >= a.z)               return (v.y >= 0.0) ? 2 : 3;
    return (v.z >= 0.0) ? 4 : 5;
}

float ShadowForGlobalLight(int li, float3 lightPos, float3 worldPos,
                           constant TransformUBO& ubo, constant ShadowBuffer& sb,
                           depth2d<float> shadowMap, depth2d_array<float> localShadowMaps,
                           sampler shadowSampler)
{
    if (ubo.camPos.w < 0.5) return 1.0;
    int4 info = sb.lightShadowInfo[li];
    float vis = 1.0;
    if (info.x == SHADOW_KIND_DIRECTIONAL)  vis = SampleDirShadow(worldPos, sb, shadowMap, shadowSampler);
    else if (info.x == SHADOW_KIND_SPOT)    vis = SampleLocalShadow(info.y, worldPos, sb, localShadowMaps, shadowSampler);
    else if (info.x == SHADOW_KIND_POINT)   vis = SampleLocalShadow(info.y + PointShadowFace(worldPos - lightPos), worldPos, sb, localShadowMaps, shadowSampler);
    return mix(1.0 - sb.shadowStrength, 1.0, vis);
}

fragment float4 fragment_model(FragmentIn3D in [[stage_in]],
                               constant GlobalLightBuffer& glb [[buffer(0)]],
                               constant ShadowBuffer& sb [[buffer(1)]],
                               constant TransformUBO& ubo [[buffer(2)]],
                               constant MaterialUBO& mat [[buffer(3)]],
                               texture2d<float> diffuseTex [[texture(0)]],
                               texture2d<float> normalTex [[texture(1)]],
                               texture2d<float> ormTex [[texture(2)]],
                               texture2d<float> aoTex [[texture(3)]],
                               texture2d<float> glossTex [[texture(4)]],
                               texture2d<float> emissiveTex [[texture(5)]],
                               depth2d<float> shadowMap [[texture(6)]],
                               depth2d_array<float> localShadowMaps [[texture(7)]],
                               texturecube<float> sceneProbe [[texture(8)]],
                               texture2d_array<float> planarMap [[texture(9)]],
                               sampler linearSampler [[sampler(0)]],
                               sampler shadowSampler [[sampler(1)]],
                               sampler probeSampler [[sampler(2)]])
{
    // NOTE: vertex and fragment [[buffer]] indices are separate tables on
    // Metal.  The TransformUBO / MaterialUBO are bound in BOTH tables by
    // DrawModelsMetal (vertex 1/2, fragment 2/3) because the fragment stage
    // reads ubo.camPos.w (receiveShadows) and the material fields; the
    // GlobalLightBuffer / ShadowBuffer live in the fragment table only (0/1).
    // Diffuse albedo: sample texture only when useDiffuseMap is set, otherwise use material colour.
    float4 albedo = mat.useDiffuseMap > 0.5 ? diffuseTex.sample(linearSampler, in.texCoord) : float4(1.0);
    albedo.rgb *= mat.Kd;
    float metallicV  = mat.metallic;
    float roughnessV = mat.roughness;
    float aoV        = 1.0;
    if (mat.useORM > 0.5)
    {
        float3 orm = ormTex.sample(linearSampler, in.texCoord).rgb;
        aoV = orm.r; roughnessV = orm.g; metallicV = orm.b;
    }
    // Gloss map: roughness = 1 - gloss.r (overrides ORM roughness when both are set).
    if (mat.useGlossMap > 0.5) roughnessV = 1.0 - glossTex.sample(linearSampler, in.texCoord).r;
    if (mat.useAO > 0.5) aoV = aoTex.sample(linearSampler, in.texCoord).r;
    float3 N = normalize(in.normal);
    if (mat.useNormal > 0.5)
    {
        float3 nTs = normalTex.sample(linearSampler, in.texCoord).xyz * 2.0 - 1.0;
        nTs.xy *= mat.normalScale;
        N = normalize(float3x3(normalize(in.tangent), normalize(in.bitangent), N) * nTs);
    }
    float3 V  = normalize(in.viewDir);
    float3 F0 = mix(float3(0.04), albedo.rgb, metallicV);
    // Ambient: material Ka, or 15% of Kd when the importer left Ka at zero (GLTF has no Ka)
    // - same rule the DX11/DX12/OpenGL paths apply on the CPU.
    float3 KaEff   = (mat.Ka.x + mat.Ka.y + mat.Ka.z <= 0.0003) ? mat.Kd * 0.15 : mat.Ka;
    float3 ambient = KaEff * albedo.rgb * aoV;
    // Direct lighting: every global light, each attenuated by its own shadow map.
    float3 direct = float3(0.0);
    int lightCount = min(glb.globalLightCount, MAX_GLOBAL_LIGHTS);
    for (int gi = 0; gi < lightCount; ++gi)
    {
        float3 contrib = ProcessLight(glb.globalLights[gi], N, V, in.worldPos, roughnessV, metallicV, albedo.rgb, F0);
        direct += contrib * ShadowForGlobalLight(gi, glb.globalLights[gi].position, in.worldPos,
                                                 ubo, sb, shadowMap, localShadowMaps, shadowSampler);
    }
    // Emissive: sample emissive texture when flag is set, else use material emissive factor.
    float3 emissive = mat.useEmissiveMap > 0.5
        ? emissiveTex.sample(linearSampler, in.texCoord).rgb * mat.emissiveStrength
        : mat.emissive * mat.emissiveStrength;
    // Scene reflection probe (texture 8); reflectionScale == 0 means the probe is off.
    // Roughness picks the mip; roughness-aware Fresnel keeps rough dielectrics from over-reflecting.
    float3 reflection = float3(0.0);
    if (sb.reflectionScale > 0.0)
    {
        float3 R     = reflect(-V, N);
        float  mip   = clamp(roughnessV * sb.reflectionMaxMip + sb.reflectionBlur, 0.0, sb.reflectionMaxMip);
        float3 probe = sceneProbe.sample(probeSampler, R, level(mip)).rgb;
        float  NoV   = clamp(dot(N, V), 0.0, 1.0);
        float  gloss = 1.0 - roughnessV;
        float3 Fr    = F0 + (max(float3(gloss), F0) - F0) * pow(1.0 - NoV, 5.0);
        reflection   = probe * Fr * sb.reflectionScale * aoV;
    }
    float3 color = ambient + direct + emissive + reflection;
    // Planar reflection (reflector surfaces only).  The mirror render uses an x-flipped projection, so u is
    // mirrored; [[position]] (origin top-left in Metal) matches the image row order of the planar target.
    // planarIndex picks the layer of the plane this surface reflects.
    if (mat.planarStrength > 0.0 && sb.planarParams.x > 0.0)
    {
        int    planarSlice = clamp(int(mat.planarIndex + 0.5), 0, 3);
        float3 planarN     = sb.planarPlanes[planarSlice].xyz;
        float2 planarUV    = in.position.xy * sb.planarParams.zw;
        planarUV.x         = 1.0 - planarUV.x;
        // Ripple: normal-map detail (N vs the geometric normal) along the plane's two tangents.
        float3 planarT1    = normalize(cross(planarN, (abs(planarN.y) < 0.99) ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0)));
        float3 planarT2    = cross(planarN, planarT1);
        float3 planarDelta = N - normalize(in.normal);
        planarUV          += float2(dot(planarDelta, planarT1), dot(planarDelta, planarT2)) * (sb.planarParams.y * 0.25);
        planarUV           = clamp(planarUV, 0.0, 1.0);
        float3 planarCol   = planarMap.sample(linearSampler, float3(planarUV, float(planarSlice)), level(0.0)).rgb;
        float  planarNoV   = clamp(dot(N, V), 0.0, 1.0);
        float  planarW     = clamp(mat.planarStrength * sb.planarParams.x * (1.0 - roughnessV)
                                   * (0.4 + 0.6 * pow(1.0 - planarNoV, 2.0)), 0.0, 1.0);
        color = mix(color, planarCol, planarW);
    }
    // Video settings brightness / contrast (a zeroed ShadowBuffer reads as neutral).
    float dispB = (sb.displayBrightness > 0.0) ? sb.displayBrightness : 1.0;
    float dispC = (sb.displayContrast   > 0.0) ? sb.displayContrast   : 1.0;
    // Clamp first so emissive / over-lit pixels (> 1.0) still respond instead of clipping to white.
    color = clamp(color, 0.0, 1.0);
    color = clamp((color - 0.5) * dispC + 0.5, 0.0, 1.0) * dispB;
    // Linear output — the sRGB swapchain (BGRA8Unorm_sRGB) applies hardware gamma
    // automatically; manual Reinhard + pow(1/2.2) here would cause double gamma and produce
    // an over-bright, washed-out result.
    return float4(color, albedo.a);
}
