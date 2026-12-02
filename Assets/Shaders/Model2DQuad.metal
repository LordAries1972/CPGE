// Model2DQuad.metal — Metal shaders for the 2D textured-quad pipeline
// Translated from the Vulkan embedded GLSL (k_glsl2DVert / k_glsl2DFrag in
// VULKAN_Renderer.cpp).
//
// Binding model (matches METALRenderer::ReplayQueued2DBlits /
// MetalDrawFullscreenQuad):
//   vertex buffer(0) = quad vertices (descriptor: pos float2 / uv float2 /
//                      colour float4 — MetalQuadVertex, 32 B)
//   vertex buffer(1) = 7-float push constants (screenSize / position /
//                      size / opacity — same order as the Vulkan 2D push
//                      constants)
//   fragment texture(0) = quad texture, fragment sampler(0) = linear
//
// Y-flip: the Vulkan formula maps pixel y to NDC y = -1 at the TOP
// (Vulkan NDC is Y-down).  Metal NDC is Y-up, so the y component is
// negated here — without the flip the whole overlay would render
// upside-down (images inverted, mouse reversed).
//
// Each .metal file is self-contained (structs duplicated) — the CMake shader
// step passes no -I, so no shared MSL header is possible.
#include <metal_stdlib>
using namespace metal;

// ── 7-float push constants — must match Metal2DPush in METALRenderer.h ──
struct Push2D
{
    float2 screenSize;
    float2 position;
    float2 size;
    float  opacity;
};

// ── Quad vertex input (MetalQuadVertex, 32 B) ──
struct VertexIn2D
{
    float2 position [[attribute(0)]];
    float2 uv       [[attribute(1)]];
    float4 color    [[attribute(2)]];
};

struct VertexOut2D
{
    float4 position [[position]];
    float2 uv;
    float4 color;
};

// ── vertex_2d_quad — unit-quad positions (0..1) mapped by the push constants ──
vertex VertexOut2D vertex_2d_quad(VertexIn2D in [[stage_in]],
                                  constant Push2D& pc [[buffer(1)]])
{
    VertexOut2D out;
    // pixel-space -> NDC: x maps (-1,+1 left-to-right), y maps (-1 top, +1 bottom)
    // in Vulkan clip-space; Metal NDC is Y-up, so the y component is negated.
    float2 ndcPos = ((in.position * pc.size + pc.position) / pc.screenSize) * 2.0 - 1.0;
    ndcPos.y = -ndcPos.y;
    out.position = float4(ndcPos, 0.0, 1.0);
    out.uv       = in.uv;
    out.color    = in.color * float4(1.0, 1.0, 1.0, pc.opacity);
    return out;
}

// ── fragment_2d_quad — texture * vertex colour ──
fragment float4 fragment_2d_quad(VertexOut2D in [[stage_in]],
                                 texture2d<float> tex [[texture(0)]],
                                 sampler linearSampler [[sampler(0)]])
{
    return tex.sample(linearSampler, in.uv) * in.color;
}
