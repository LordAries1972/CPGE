// ModelVertex.metal — Metal vertex shaders for the 3D geometry pipeline
// Translated from the Vulkan embedded GLSL (k_glsl3DVert in VULKAN_Renderer.cpp)
// and the shadow vertex shader (k_glslShadowVert).
//
// Binding model (matches METALRenderer::DrawModelsMetal / RenderShadowPassMetal):
//   vertex buffer(0) = vertex data (descriptor: pos float3 / normal float3 /
//                      uv float2 / tangent float3 — MetalVertex3D, 44 B)
//   vertex buffer(1) = TransformUBO (224 B, vertex_model) or ShadowPC (80 B, vertex_shadow)
//   vertex buffer(2) = MaterialUBO (96 B, unused by the vertex stage)
//
// Matrix convention: the CPU writes row-major Matrix4x4 bytes; MSL reads
// float4x4 column-major, so the byte layout is the transpose the
// column-vector shader expects — exactly as on the Vulkan GLSL path
// (do NOT transpose on the CPU).  Metal NDC is Y-up like DX (no Y-flip in
// the projection — unlike Vulkan, whose projection negates proj[1][1]).
//
// Each .metal file is self-contained (structs duplicated) — the CMake shader
// step passes no -I, so no shared MSL header is possible.
#include <metal_stdlib>
using namespace metal;

// ── TransformUBO (224 B) — must match MetalCameraUBO in METALRenderer.h ──
struct TransformUBO
{
    float4x4 model;
    float4x4 view;
    float4x4 proj;
    float4   camPos;    // xyz = camera position, w = receiveShadows (1.0 = model is shadowed)
    float4   scale;
};

// ── ShadowPC (80 B) — pushed by RenderShadowPassMetal ──
struct ShadowPC
{
    float4x4 worldLightVP;
    float4   scale;
};

// ── Vertex input (MetalVertex3D, 44 B) ──
struct VertexIn3D
{
    float3 position [[attribute(0)]];
    float3 normal   [[attribute(1)]];
    float2 texCoord [[attribute(2)]];
    float3 tangent  [[attribute(3)]];
};

struct VertexOut3D
{
    float4 position      [[position]];
    float3 worldPos;
    float3 normal;
    float2 texCoord;
    float3 viewDir;
    float3 tangent;
    float3 bitangent;
};

// ── vertex_model — the 3D geometry vertex shader ──
vertex VertexOut3D vertex_model(VertexIn3D in [[stage_in]],
                                constant TransformUBO& ubo [[buffer(1)]])
{
    VertexOut3D out;
    float3 scaledPos = in.position * ubo.scale.xyz;
    float4 worldPos  = ubo.model * float4(scaledPos, 1.0);
    out.worldPos     = worldPos.xyz;
    // Shear-safe normal transform using the inverse-transpose of the world 3x3.
    float3x3 normalMat = transpose(inverse(float3x3(ubo.model)));
    out.normal    = normalize(normalMat * in.normal);
    out.tangent   = normalize(normalMat * in.tangent);
    out.bitangent = cross(out.normal, out.tangent);
    out.viewDir   = normalize(ubo.camPos.xyz - worldPos.xyz);
    out.texCoord  = in.texCoord;
    out.position  = ubo.proj * ubo.view * worldPos;
    return out;
}

// ── vertex_shadow — depth-only shadow caster vertex shader ──
// gl_Position = worldLightVP * vec4(pos * scale, 1) — the combined matrix
// is pushed raw (row-major); MSL reads column-major = transpose.
vertex float4 vertex_shadow(VertexIn3D in [[stage_in]],
                            constant ShadowPC& pc [[buffer(1)]])
{
    return pc.worldLightVP * float4(in.position * pc.scale.xyz, 1.0);
}
