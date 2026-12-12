// ============================================================================
// METALRenderer.cpp - Metal renderer core for macOS / iOS (Apple platform)
//
// Shared core, pure C++17 + vendored metal-cpp.  No AppKit/UIKit calls here:
// the platform side lives in AppleApp.mm and macos/ios-metal-render.cpp.
//
// Structure mirrors VULKAN_Renderer.cpp:
//   Initialize order:  InitPlatformWindow -> device -> queue -> layer ->
//   MSAA choice -> library (metallib first, .metal source fallback) ->
//   pipelines -> depth resources -> frame uniform buffers -> fallback
//   textures -> shadow resources -> planar resources -> capture resources
//   -> overlay resources -> HidePlatformMouseCursor -> bIsInitialized ->
//   ResumeThread(THREAD_LOADER).
//   Cleanup reverses it.  All MTL objects are held as void* in the header
//   so no other translation unit needs metal-cpp; this file casts them.
//
// Ownership: objects created with new*/Create* are owned here and released
// in Cleanup.  Per-frame temporaries (command buffer, drawable, render-pass
// descriptor, NS::String) are autoreleased — an NS::AutoreleasePool is
// drained once per RenderFrame iteration.
//
// CAMetalLayer note (design correction): the vendored metal-cpp
// CA::MetalLayer exposes setMaximumDrawableCount, not setMaximumFrameLatency
// (there is no maximumFrameLatency on CAMetalLayer).  The design's
// "maximumFrameLatency = 3" is implemented as maximumDrawableCount = 3.
//
// Deployment floor: macOS 12 / iOS 15 (Daniel, 2 Dec 2026). No MTL4 APIs.
// ============================================================================

#include "Includes.h"

#ifdef __USE_METAL__

// metal-cpp implementation macros — ONE-TU RULE. The vendored metal-cpp
// headers only *define* the NS / CA / MTL / MTLFX symbols (MTL::Create-
// SystemDefaultDevice, NS::String::string, ...) in the TU that defines
// these four macros before including them; every other TU that includes
// metal-cpp gets declarations only and links against the symbols defined
// here. Without this TU the Apple link fails on undefined metal-cpp
// symbols. This TU is that one (file plan §A) — grep-verified, no other
// TU in the tree defines them, so they must never be defined anywhere
// else or the link gets duplicate symbols. (METALRenderer.cpp does not
// include MetalFX.hpp and no TU uses MTLFX symbols, so the MTLFX macro
// defines nothing here today; it is listed so the set stays complete if
// a MetalFX use lands in this TU later.)
#define NS_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define MTLFX_PRIVATE_IMPLEMENTATION

#include "METALRenderer.h"
#include "METALCamera.h"
#include "AppleApp.h"
#include "Debug.h"
#include "Configuration.h"
#include "ExceptionHandler.h"
#include "MathPrecalculation.h"
#include "SceneManager.h"
#include "Lights.h"
#include "Models.h"
#include "ThreadManager.h"
#include "MoviePlayer.h"
#include "ScreenRecorder.h"     // screenRecorder / gameplayRecorder externs below (both ScreenRecorder)
#include "FXManager.h"
#include "GUIManager.h"
#include "WinSystem.h"
#include "FileIO.h"
#include "MiniaudioStream.h"

#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>
#include <Foundation/Foundation.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

#pragma warning(push)
#pragma warning(disable: 4101)

extern Debug debug;
extern Configuration config;
extern ExceptionHandler exceptionHandler;
extern std::shared_ptr<Renderer> renderer;
extern WindowMetrics winMetrics;
extern ThreadManager threadManager;
extern SceneManager scene;
extern GUIManager guiManager;
extern FileIO fileIO;
extern SystemUtils sysUtils;                 // main.cpp:191 — there is no WinSystem type
extern ScreenRecorder gameplayRecorder;      // ScreenRecorder.h:346 — GameplayRecorder is not a type
// (lightsManager / moviePlayer / screenRecorder / fxManager are declared
// in METALRenderer.h so METAL_RenderFrame.cpp shares them.)

namespace {

// ---- Small local helpers (file scope, no linkage outside this TU) ----

// wchar_t is 32-bit on Apple: the same manual UTF-8 conversion as the
// Android TTS backend (std::wstring_convert is deprecated in C++17).
std::string MetalWideToUtf8(const std::wstring& wide)
{
    std::string out;
    out.reserve(wide.size());
    for (wchar_t wc : wide)
    {
        const uint32_t cp = static_cast<uint32_t>(wc);
        if (cp < 0x80)
            out.push_back(static_cast<char>(cp));
        else if (cp < 0x800)
        {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else if (cp < 0x10000)
        {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::wstring MetalUtf8ToWide(const std::string& narrow)
{
    std::wstring out;
    out.reserve(narrow.size());
    for (char c : narrow)
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    return out;
}

bool MetalReadWholeFile(const std::string& path, std::string& out)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    std::streamsize size = in.tellg();
    if (size <= 0) return false;
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(size));
    return static_cast<bool>(in.read(out.data(), size));
}

// (MetalAlignUp lives in METALRenderer.h — shared with METALModels.cpp.)

// MSL function names (must match Assets/Shaders/*.metal).
constexpr const char* kMetalFnVertexModel   = "vertex_model";
constexpr const char* kMetalFnFragmentModel = "fragment_model";
constexpr const char* kMetalFnVertex2D      = "vertex_2d_quad";
constexpr const char* kMetalFnFragment2D    = "fragment_2d_quad";
constexpr const char* kMetalFnVertexShadow  = "vertex_shadow";

// One .metal source per library file (Metal/CMakeLists.txt compiles each
// .metal to a same-named .metallib beside the executable).
struct MetalShaderFile
{
    const char* stem;       // "ModelVertex" / "ModelPixel" / "Model2DQuad"
    const char* function;   // primary function this file provides
};

constexpr MetalShaderFile kMetalShaderFiles[] = {
    { "ModelVertex", kMetalFnVertexModel },
    { "ModelPixel",  kMetalFnFragmentModel },
    { "Model2DQuad", kMetalFnVertex2D },
};

} // namespace

// ---- Delta-time smoothing (mirrors VKDeltaTimeSmoothing exactly) ----

float MetalDeltaTimeSmoothing::ProcessDelta(float rawDelta, float targetFps)
{
    frameTargetTime = 1.0f / targetFps;
    float clamped   = std::clamp(rawDelta, frameTargetTime * 0.5f, frameTargetTime * 2.0f);
    deltaHistory[historyIndex] = clamped;
    historyIndex = (historyIndex + 1) % HISTORY_SIZE;
    if (!isInitialized)
    {
        if (historyIndex >= HISTORY_SIZE - 1) isInitialized = true;
        smoothedDelta = clamped;
        return smoothedDelta;
    }
    float weightedSum = 0.0f, totalWeight = 0.0f;
    for (int i = 0; i < HISTORY_SIZE; ++i)
    {
        float w = static_cast<float>(i + 1) / HISTORY_SIZE;
        int   idx = (historyIndex - 1 - i + HISTORY_SIZE) % HISTORY_SIZE;
        weightedSum += deltaHistory[idx] * w;
        totalWeight += w;
    }
    float avg = weightedSum / totalWeight;
    accumulatedError += (frameTargetTime - avg) * 0.1f;
    smoothedDelta = avg + std::clamp(accumulatedError, -MAX_DELTA_VARIANCE, MAX_DELTA_VARIANCE);
    return smoothedDelta;
}

// ---- Construction / naming ------------------------------------------------

MetalRenderer::MetalRenderer()
{
    RenderType = RendererType::RT_Metal;
    m_renderTargetWidth  = static_cast<uint32_t>(config.myConfig.resolutionWidth);
    m_renderTargetHeight = static_cast<uint32_t>(config.myConfig.resolutionHeight);
}

MetalRenderer::~MetalRenderer()
{
    if (!m_bHasCleanedUp)
        Cleanup();
}

void MetalRenderer::RendererName(std::string sThisName)
{
    // Base Renderer::sName is LPCWSTR (const wchar_t*): keep the owning
    // std::wstring alive in m_rendererName so the pointer stays valid for
    // the renderer lifetime — never .c_str() of a temporary (dangles).
    m_rendererName.assign(sThisName.begin(), sThisName.end());
    sName = m_rendererName.c_str();
}

void* MetalRenderer::GetDevice() { return m_device; }
void* MetalRenderer::GetDeviceContext() { return m_commandQueue; }
void* MetalRenderer::GetSwapChain() { return m_metalLayer; }

// ---- Library loading (.metallib first, .metal source fallback) ------------

bool MetalRenderer::CreateMetalLibrary()
{
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device) return false;

    // The 3D vertex + fragment functions live in separate .metal files
    // (ModelVertex / ModelPixel), so each file is its own library; the 2D
    // functions share one file.  All three libraries are kept alive for
    // the renderer lifetime (pipelines hold only the functions).
    const std::string exeDir = AppleApp::GetExecutableDir();
    const std::string resDir = AppleApp::GetBundleResourcePath();
    MTL::Library* libs[3] = { nullptr, nullptr, nullptr };

    for (size_t i = 0; i < 3; ++i)
    {
        const char* stem = kMetalShaderFiles[i].stem;
        NS::Error* error = nullptr;
        MTL::Library* lib = nullptr;

        // Path 1: pre-compiled .metallib beside the executable
        // (Metal/CMakeLists.txt shader step, when Xcode was present).
        const std::string libPath = exeDir + "/" + stem + ".metallib";
        std::ifstream probe(libPath, std::ios::binary);
        if (probe)
        {
            probe.close();
            NS::String* urlString = NS::String::string(libPath.c_str(), NS::UTF8StringEncoding);
            NS::URL* url = NS::URL::fileURLWithPath(urlString);
            lib = device->newLibrary(url, &error);
            if (!lib && error)
            {
                debug.logLevelMessage(LogLevel::LOG_WARNING,
                    L"[MetalRenderer] newLibrary failed for " + MetalUtf8ToWide(libPath) +
                    L": " + MetalUtf8ToWide(error->localizedDescription()->utf8String()));
            }
        }

        // Path 2: runtime MSL compile of the shipped .metal source
        // (design §4.4 option 1 — this is what makes the Linux route useful:
        // no Xcode on the build machine, the Mac compiles at first launch).
        if (!lib)
        {
            std::string source;
            const std::string srcPath = resDir + "/Assets/Shaders/" + stem + ".metal";
            if (!MetalReadWholeFile(srcPath, source))
            {
                debug.logLevelMessage(LogLevel::LOG_ERROR,
                    L"[MetalRenderer] No .metallib and no .metal source for " + MetalUtf8ToWide(stem) +
                    L" (looked in " + MetalUtf8ToWide(libPath) + L" and " + MetalUtf8ToWide(srcPath) + L")");
                return false;
            }
            NS::String* src = NS::String::string(source.c_str(), NS::UTF8StringEncoding);
            lib = device->newLibrary(src, nullptr, &error);
            if (!lib)
            {
                std::wstring msg = L"[MetalRenderer] MSL compile failed for " + MetalUtf8ToWide(stem);
                if (error && error->localizedDescription())
                    msg += L": " + MetalUtf8ToWide(error->localizedDescription()->utf8String());
                debug.logLevelMessage(LogLevel::LOG_ERROR, msg);
                return false;
            }
            debug.logLevelMessage(LogLevel::LOG_INFO,
                L"[MetalRenderer] Compiled " + MetalUtf8ToWide(stem) + L".metal at runtime (no .metallib found)");
        }

        libs[i] = lib;
    }

    m_libraryVertex = libs[0];   // ModelVertex — vertex_model + vertex_shadow
    m_libraryPixel  = libs[1];   // ModelPixel  — fragment_model
    m_library       = libs[2];   // Model2DQuad — vertex_2d_quad + fragment_2d_quad
    return m_libraryVertex != nullptr && m_libraryPixel != nullptr && m_library != nullptr;
}

// ---- Pipelines ---------------------------------------------------------------

bool MetalRenderer::CreatePipelines()
{
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device) return false;

    // The per-file libraries loaded by CreateMetalLibrary.
    MTL::Library* lib2D = static_cast<MTL::Library*>(m_library);
    MTL::Library* libVert = static_cast<MTL::Library*>(m_libraryVertex);
    MTL::Library* libPixel = static_cast<MTL::Library*>(m_libraryPixel);
    if (!lib2D || !libVert || !libPixel) return false;

    NS::String* fnVertModel = NS::String::string(kMetalFnVertexModel, NS::UTF8StringEncoding);
    NS::String* fnVertShadow = NS::String::string(kMetalFnVertexShadow, NS::UTF8StringEncoding);
    NS::String* fnVert2D = NS::String::string(kMetalFnVertex2D, NS::UTF8StringEncoding);
    NS::String* fnFrag2D = NS::String::string(kMetalFnFragment2D, NS::UTF8StringEncoding);
    NS::String* fnFragModel = NS::String::string(kMetalFnFragmentModel, NS::UTF8StringEncoding);
    MTL::Function* vertModel = libVert->newFunction(fnVertModel);
    MTL::Function* vertShadow = libVert->newFunction(fnVertShadow);
    MTL::Function* vert2D = lib2D->newFunction(fnVert2D);
    MTL::Function* frag2D = lib2D->newFunction(fnFrag2D);
    MTL::Function* fragModel = libPixel->newFunction(fnFragModel);
    if (!vertModel || !vertShadow || !vert2D || !frag2D || !fragModel)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"[MetalRenderer] Missing MSL entry point (vertex_model / vertex_shadow / fragment_model / vertex_2d_quad / fragment_2d_quad)");
        return false;
    }

    NS::Error* error = nullptr;

    // ---- 3D vertex descriptor (MetalVertex3D, 44 B, explicit offsets) ----
    MTL::VertexDescriptor* desc3D = MTL::VertexDescriptor::alloc()->init();
    desc3D->attributes()->object(0)->setFormat(MTL::VertexFormatFloat3);
    desc3D->attributes()->object(0)->setOffset(0);
    desc3D->attributes()->object(0)->setBufferIndex(0);
    desc3D->attributes()->object(1)->setFormat(MTL::VertexFormatFloat3);
    desc3D->attributes()->object(1)->setOffset(12);
    desc3D->attributes()->object(1)->setBufferIndex(0);
    desc3D->attributes()->object(2)->setFormat(MTL::VertexFormatFloat2);
    desc3D->attributes()->object(2)->setOffset(24);
    desc3D->attributes()->object(2)->setBufferIndex(0);
    desc3D->attributes()->object(3)->setFormat(MTL::VertexFormatFloat3);
    desc3D->attributes()->object(3)->setOffset(32);
    desc3D->attributes()->object(3)->setBufferIndex(0);
    desc3D->layouts()->object(0)->setStride(sizeof(MetalVertex3D));
    desc3D->layouts()->object(0)->setStepFunction(MTL::VertexStepFunctionPerVertex);

    // ---- 3D pipeline (single-sampled; the MSAA variant is built below) ----
    auto build3D = [&](NS::UInteger samples) -> MTL::RenderPipelineState*
    {
        MTL::RenderPipelineDescriptor* pd = MTL::RenderPipelineDescriptor::alloc()->init();
        pd->setVertexFunction(vertModel);
        pd->setFragmentFunction(fragModel);
        pd->setVertexDescriptor(desc3D);
        pd->colorAttachments()->object(0)->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
        pd->colorAttachments()->object(0)->setBlendingEnabled(true);
        pd->colorAttachments()->object(0)->setSourceRGBBlendFactor(MTL::BlendFactorSourceAlpha);
        pd->colorAttachments()->object(0)->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        pd->colorAttachments()->object(0)->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
        pd->colorAttachments()->object(0)->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        pd->setDepthAttachmentPixelFormat(MTL::PixelFormatDepth32Float);
        pd->setSampleCount(samples);
        NS::Error* err = nullptr;
        MTL::RenderPipelineState* pso = device->newRenderPipelineState(pd, &err);
        pd->release();
        if (!pso && err)
        {
            debug.logLevelMessage(LogLevel::LOG_ERROR,
                L"[MetalRenderer] 3D pipeline creation failed: " + MetalUtf8ToWide(err->localizedDescription()->utf8String()));
        }
        return pso;
    };

    m_3dPipeline = build3D(1);
    if (!m_3dPipeline) { desc3D->release(); return false; }
    if (m_msaaSamples > 1)
    {
        m_3dPipelineMSAA = build3D(m_msaaSamples);
        if (!m_3dPipelineMSAA)
        {
            // MSAA pipeline failed — fall back to single-sampled rendering
            // rather than failing init (mirrors the Vulkan MSAA fallback).
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"[MetalRenderer] MSAA 3D pipeline failed — falling back to 1x");
            m_msaaSamples = 1;
        }
    }

    // ---- Shadow (depth-only) pipeline — vertex only, no colour attachment ----
    {
        MTL::RenderPipelineDescriptor* pd = MTL::RenderPipelineDescriptor::alloc()->init();
        pd->setVertexFunction(vertShadow);
        pd->setVertexDescriptor(desc3D);
        pd->setDepthAttachmentPixelFormat(MTL::PixelFormatDepth32Float);
        m_shadowPipeline = device->newRenderPipelineState(pd, &error);
        pd->release();
        if (!m_shadowPipeline)
        {
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"[MetalRenderer] Shadow pipeline failed — shadows disabled for this run");
        }
    }
    desc3D->release();

    // ---- 2D quad vertex descriptor (MetalQuadVertex, 32 B) ----
    MTL::VertexDescriptor* desc2D = MTL::VertexDescriptor::alloc()->init();
    desc2D->attributes()->object(0)->setFormat(MTL::VertexFormatFloat2);
    desc2D->attributes()->object(0)->setOffset(0);
    desc2D->attributes()->object(0)->setBufferIndex(0);
    desc2D->attributes()->object(1)->setFormat(MTL::VertexFormatFloat2);
    desc2D->attributes()->object(1)->setOffset(8);
    desc2D->attributes()->object(1)->setBufferIndex(0);
    desc2D->attributes()->object(2)->setFormat(MTL::VertexFormatFloat4);
    desc2D->attributes()->object(2)->setOffset(16);
    desc2D->attributes()->object(2)->setBufferIndex(0);
    desc2D->layouts()->object(0)->setStride(sizeof(MetalQuadVertex));
    desc2D->layouts()->object(0)->setStepFunction(MTL::VertexStepFunctionPerVertex);

    {
        MTL::RenderPipelineDescriptor* pd = MTL::RenderPipelineDescriptor::alloc()->init();
        pd->setVertexFunction(vert2D);
        pd->setFragmentFunction(frag2D);
        pd->setVertexDescriptor(desc2D);
        pd->colorAttachments()->object(0)->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
        pd->colorAttachments()->object(0)->setBlendingEnabled(true);
        pd->colorAttachments()->object(0)->setSourceRGBBlendFactor(MTL::BlendFactorSourceAlpha);
        pd->colorAttachments()->object(0)->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        pd->colorAttachments()->object(0)->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
        pd->colorAttachments()->object(0)->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        pd->setDepthAttachmentPixelFormat(MTL::PixelFormatDepth32Float);
        pd->setSampleCount(m_msaaSamples);
        m_2dPipeline = device->newRenderPipelineState(pd, &error);
        pd->release();
        if (!m_2dPipeline)
        {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[MetalRenderer] 2D pipeline creation failed");
            desc2D->release();
            return false;
        }
    }
    desc2D->release();

    // ---- Depth-stencil states ----
    {
        MTL::DepthStencilDescriptor* d = MTL::DepthStencilDescriptor::alloc()->init();
        d->setDepthCompareFunction(MTL::CompareFunctionLess);
        d->setDepthWriteEnabled(true);
        m_depthStencilState = device->newDepthStencilState(d);
        d->release();

        MTL::DepthStencilDescriptor* dn = MTL::DepthStencilDescriptor::alloc()->init();
        dn->setDepthCompareFunction(MTL::CompareFunctionLess);
        dn->setDepthWriteEnabled(false);
        m_depthStencilStateNoWrite = device->newDepthStencilState(dn);
        dn->release();

        MTL::DepthStencilDescriptor* ds = MTL::DepthStencilDescriptor::alloc()->init();
        ds->setDepthCompareFunction(MTL::CompareFunctionLess);
        ds->setDepthWriteEnabled(true);
        m_depthStencilStateShadow = device->newDepthStencilState(ds);
        ds->release();
    }

    // ---- Samplers (no mipmaps in v1 — textures are uploaded without a
    // mip chain, so the mip filter is NotMipmapped; the reflection probe
    // cube generates its own mips via a blit encoder) ----
    auto makeSampler = [&](MTL::SamplerMinMagFilter minMag, MTL::SamplerAddressMode addr,
                           MTL::CompareFunction compare, MTL::SamplerBorderColor border) -> void*
    {
        MTL::SamplerDescriptor* s = MTL::SamplerDescriptor::alloc()->init();
        s->setMinFilter(minMag);
        s->setMagFilter(minMag);
        s->setMipFilter(MTL::SamplerMipFilterNotMipmapped);
        s->setSAddressMode(addr);
        s->setTAddressMode(addr);
        s->setRAddressMode(addr);
        s->setNormalizedCoordinates(true);
        if (compare != MTL::CompareFunctionNever)
            s->setCompareFunction(compare);
        if (border != MTL::SamplerBorderColorTransparentBlack)
            s->setBorderColor(border);
        MTL::SamplerState* state = device->newSamplerState(s);
        s->release();
        return state;
    };
    m_samplerLinear      = makeSampler(MTL::SamplerMinMagFilterLinear,  MTL::SamplerAddressModeRepeat,       MTL::CompareFunctionNever,     MTL::SamplerBorderColorTransparentBlack);
    m_samplerLinearClamp = makeSampler(MTL::SamplerMinMagFilterLinear,  MTL::SamplerAddressModeClampToEdge,  MTL::CompareFunctionNever,     MTL::SamplerBorderColorTransparentBlack);
    m_samplerNearest     = makeSampler(MTL::SamplerMinMagFilterNearest, MTL::SamplerAddressModeClampToEdge,  MTL::CompareFunctionNever,     MTL::SamplerBorderColorTransparentBlack);
    m_samplerMirror      = makeSampler(MTL::SamplerMinMagFilterLinear,  MTL::SamplerAddressModeMirrorRepeat, MTL::CompareFunctionNever,     MTL::SamplerBorderColorTransparentBlack);
    m_samplerShadow      = makeSampler(MTL::SamplerMinMagFilterLinear,  MTL::SamplerAddressModeClampToEdge,  MTL::CompareFunctionLessEqual, MTL::SamplerBorderColorOpaqueWhite);

    // Reflection-probe sampler: linear min/mag AND linear mips (the probe
    // cube is sampled with roughness-driven mip bias), clamp to edge.
    {
        MTL::SamplerDescriptor* s = MTL::SamplerDescriptor::alloc()->init();
        s->setMinFilter(MTL::SamplerMinMagFilterLinear);
        s->setMagFilter(MTL::SamplerMinMagFilterLinear);
        s->setMipFilter(MTL::SamplerMipFilterLinear);
        s->setSAddressMode(MTL::SamplerAddressModeClampToEdge);
        s->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
        s->setRAddressMode(MTL::SamplerAddressModeClampToEdge);
        s->setNormalizedCoordinates(true);
        m_reflSampler = device->newSamplerState(s);
        s->release();
    }

    // ---- Static unit quad (0..1) for all 2D draws ----
    {
        static const MetalQuadVertex quad[4] = {
            { 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f },
            { 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f },
            { 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f },
            { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f },
        };
        m_quadVertexBuffer = device->newBuffer(quad, sizeof(quad), MTL::ResourceStorageModeShared);
    }

    return true;
}

// ---- Initialisation (mirrors VULKAN_Renderer::Initialize order) ------------

void MetalRenderer::Initialize(NativeWindowHandle hwnd, NativeInstanceHandle hInstance)
{
    NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
    try
    {
        // 1. Platform window + CAMetalLayer (per-platform file).
        if (!InitPlatformWindow(hwnd, hInstance))
        {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[MetalRenderer] InitPlatformWindow failed");
            pool->release();
            return;
        }

        // 2. Device + queue.
        MTL::Device* device = MTL::CreateSystemDefaultDevice();
        if (!device)
        {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[MetalRenderer] No Metal device (MTL::CreateSystemDefaultDevice returned null)");
            pool->release();
            return;
        }
        m_device = device;
        m_commandQueue = device->newCommandQueue();
        if (!m_commandQueue)
        {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[MetalRenderer] newCommandQueue failed");
            pool->release();
            return;
        }

        // 3. Layer setup: BGRA8Unorm swapchain, 3 drawables in flight
        // (maximumDrawableCount = the design's "maximumFrameLatency = 3";
        // CAMetalLayer has no maximumFrameLatency property), vsync on.
        CA::MetalLayer* layer = static_cast<CA::MetalLayer*>(m_metalLayer);
        if (!layer)
        {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[MetalRenderer] No CAMetalLayer from InitPlatformWindow");
            pool->release();
            return;
        }
        layer->setDevice(device);
        layer->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
        layer->setMaximumDrawableCount(METAL_MAX_FRAMES_IN_FLIGHT);
        layer->setDisplaySyncEnabled(true);
        layer->setFramebufferOnly(false);   // the recorder reads the drawable back; see the recording worker
        ResizeMetalLayer(m_renderTargetWidth, m_renderTargetHeight);
        // Render Angle: latch once, then every size-dependent resource below is built at the canvas size.
        m_angle = RenderAngle::Latch(config.myConfig.renderAngle);
        ApplyRenderAngleSize(m_renderTargetWidth, m_renderTargetHeight);

        // 4. MSAA choice (config + device support).
        m_msaaSamples = 1;
        if (config.myConfig.msaaEnabled)
        {
            const int requested = std::clamp(config.myConfig.msaaSamples, 2, 8);
            for (int s : { requested, 4, 2 })
            {
                if (s > 1 && device->supportsTextureSampleCount(static_cast<NS::UInteger>(s)))
                {
                    m_msaaSamples = static_cast<uint32_t>(s);
                    break;
                }
            }
        }

        // 5. Library + pipelines.
        if (!CreateMetalLibrary() || !CreatePipelines())
        {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[MetalRenderer] Shader library / pipeline creation failed");
            pool->release();
            return;
        }

        // 6. Depth + frame buffers + fallback textures.
        if (!CreateDepthResources() || !CreateFrameUniformBuffers() || !CreateFallbackTextures())
        {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[MetalRenderer] Core resource creation failed");
            pool->release();
            return;
        }

        // 7. Shadow / planar / capture / overlay resources (non-fatal
        // individually — a failed shadow resource disables shadows, it
        // does not fail init; the passes check for null textures).
        CreateShadowResourcesMetal();
        CreatePlanarResourcesMetal();
        CreateCaptureResourcesMetal();
        CreateReflectionProbeTextureMetal();    // always leaves a valid cube (1x1 fallback on failure)
        if (!CreateOverlayResources(m_renderTargetWidth, m_renderTargetHeight))
        {
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"[MetalRenderer] Overlay resources failed — GUI/text will be unavailable");
        }

        HidePlatformMouseCursor();

        bIsInitialized.store(true);
        debug.logLevelMessage(LogLevel::LOG_INFO,
            L"[MetalRenderer] Initialized: " + std::to_wstring(m_renderTargetWidth) + L"x" +
            std::to_wstring(m_renderTargetHeight) + L" MSAA " + std::to_wstring(m_msaaSamples) + L"x");

        threadManager.ResumeThread(THREAD_LOADER);
    }
    catch (const std::exception& e)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR,
            L"[MetalRenderer] Exception in Initialize: " +
            std::wstring(e.what(), e.what() + std::strlen(e.what())));
    }
    pool->release();
}

// ---- Depth / MSAA resources ---------------------------------------------------

bool MetalRenderer::CreateDepthResources()
{
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device || m_renderTargetWidth == 0 || m_renderTargetHeight == 0) return false;

    // Depth texture (shared by the main pass and the mirror/capture passes).
    MTL::TextureDescriptor* depthDesc = MTL::TextureDescriptor::texture2DDescriptor(
        MTL::PixelFormatDepth32Float, m_renderTargetWidth, m_renderTargetHeight, false);
    depthDesc->setUsage(MTL::TextureUsageRenderTarget);
    depthDesc->setStorageMode(MTL::StorageModePrivate);
    if (m_depthTexture) static_cast<MTL::Texture*>(m_depthTexture)->release();
    m_depthTexture = device->newTexture(depthDesc);
    depthDesc->release();
    if (!m_depthTexture) return false;

    // MSAA resolve source (only when MSAA is on).
    if (m_msaaSamples > 1)
    {
        MTL::TextureDescriptor* msaaDesc = MTL::TextureDescriptor::texture2DDescriptor(
            MTL::PixelFormatBGRA8Unorm, m_renderTargetWidth, m_renderTargetHeight, false);
        msaaDesc->setTextureType(MTL::TextureType2D);
        msaaDesc->setSampleCount(m_msaaSamples);
        msaaDesc->setUsage(MTL::TextureUsageRenderTarget);
        msaaDesc->setStorageMode(MTL::StorageModePrivate);
        if (m_msaaColorTexture) static_cast<MTL::Texture*>(m_msaaColorTexture)->release();
        m_msaaColorTexture = device->newTexture(msaaDesc);
        msaaDesc->release();
        if (!m_msaaColorTexture) return false;
    }
    // Render Angle canvas at the same size (no-op at 0 deg).  If it cannot be made the angle drops to 0 and the sizes
    // return to physical, so rebuild depth / MSAA at that size.
    if (!CreateRenderAngleResources()) return CreateDepthResources();
    return true;
}

// ---- Per-frame uniform buffers ---------------------------------------------------

bool MetalRenderer::CreateFrameUniformBuffers()
{
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device) return false;

    const size_t uboSize    = MetalAlignUp(sizeof(MetalCameraUBO), 256) * (1 + MAX_PLANAR_PLANES + 6);
    const size_t lightSize  = MetalAlignUp(sizeof(GlobalLightBuffer), 256);
    const size_t shadowSize = MetalAlignUp(sizeof(ShadowBufferData), 256);
    const size_t blitSize   = static_cast<size_t>(4096) * 4 * sizeof(MetalQuadVertex);   // 4096 quads, grows on demand

    for (int i = 0; i < METAL_MAX_FRAMES_IN_FLIGHT; ++i)
    {
        MetalFrameData& fd = m_frames[i];
        fd.uniformBuffer = device->newBuffer(uboSize, MTL::ResourceStorageModeShared);
        fd.uniformBufferMapped = fd.uniformBuffer ? static_cast<MTL::Buffer*>(fd.uniformBuffer)->contents() : nullptr;
        fd.lightBuffer = device->newBuffer(lightSize, MTL::ResourceStorageModeShared);
        fd.lightBufferMapped = fd.lightBuffer ? static_cast<MTL::Buffer*>(fd.lightBuffer)->contents() : nullptr;
        fd.shadowBuffer = device->newBuffer(shadowSize, MTL::ResourceStorageModeShared);
        fd.shadowBufferMapped = fd.shadowBuffer ? static_cast<MTL::Buffer*>(fd.shadowBuffer)->contents() : nullptr;
        fd.shadowBufferMirror = device->newBuffer(shadowSize, MTL::ResourceStorageModeShared);
        fd.shadowBufferMirrorMapped = fd.shadowBufferMirror ? static_cast<MTL::Buffer*>(fd.shadowBufferMirror)->contents() : nullptr;
        fd.blitVertexBuffer = device->newBuffer(blitSize, MTL::ResourceStorageModeShared);
        fd.blitVertexBufferMapped = fd.blitVertexBuffer ? static_cast<MTL::Buffer*>(fd.blitVertexBuffer)->contents() : nullptr;
        fd.blitVertexCapacity = 4096 * 4;
        if (!fd.uniformBuffer || !fd.lightBuffer || !fd.shadowBuffer || !fd.shadowBufferMirror || !fd.blitVertexBuffer)
            return false;
    }
    return true;
}

void MetalRenderer::DestroyFrameUniformBuffers()
{
    for (int i = 0; i < METAL_MAX_FRAMES_IN_FLIGHT; ++i)
    {
        MetalFrameData& fd = m_frames[i];
        if (fd.uniformBuffer) { static_cast<MTL::Buffer*>(fd.uniformBuffer)->release(); fd.uniformBuffer = nullptr; fd.uniformBufferMapped = nullptr; }
        if (fd.lightBuffer) { static_cast<MTL::Buffer*>(fd.lightBuffer)->release(); fd.lightBuffer = nullptr; fd.lightBufferMapped = nullptr; }
        if (fd.shadowBuffer) { static_cast<MTL::Buffer*>(fd.shadowBuffer)->release(); fd.shadowBuffer = nullptr; fd.shadowBufferMapped = nullptr; }
        if (fd.shadowBufferMirror) { static_cast<MTL::Buffer*>(fd.shadowBufferMirror)->release(); fd.shadowBufferMirror = nullptr; fd.shadowBufferMirrorMapped = nullptr; }
        if (fd.blitVertexBuffer) { static_cast<MTL::Buffer*>(fd.blitVertexBuffer)->release(); fd.blitVertexBuffer = nullptr; fd.blitVertexBufferMapped = nullptr; }
        fd.blitVertexCapacity = 0;
    }
}

bool MetalRenderer::CreateSyncObjects()
{
    // No fences/semaphores on Metal: in-flight slots (maximumDrawableCount
    // = 3) plus the per-frame uniform buffers ARE the synchronisation.
    // nextDrawable() blocks when all three drawables are in flight.
    return true;
}

// ---- Fallback 1x1 textures ----------------------------------------------------------

bool MetalRenderer::CreateFallbackTextures()
{
    // White diffuse, flat normal (0.5,0.5,1), ORM (occ 1, rough 1, metal 0), white AO.
    static const uint8_t white[4]   = { 255, 255, 255, 255 };
    static const uint8_t normal[4]  = { 128, 128, 255, 255 };
    static const uint8_t orm[4]     = { 255, 255,   0, 255 };
    m_defaultDiffuse = CreateTextureFromRGBA(white, 1, 1);
    m_defaultNormal  = CreateTextureFromRGBA(normal, 1, 1);
    m_defaultOrm     = CreateTextureFromRGBA(orm, 1, 1);
    m_defaultAo      = CreateTextureFromRGBA(white, 1, 1);
    return m_defaultDiffuse.isValid && m_defaultNormal.isValid && m_defaultOrm.isValid && m_defaultAo.isValid;
}

// ---- Shadow resources ------------------------------------------------------------------

bool MetalRenderer::CreateShadowResourcesMetal()
{
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device) return false;

    m_shadowDirSize   = ShadowDirMapSizeFromConfig();
    m_shadowLocalSize = ShadowLocalMapSizeFromConfig();

    MTL::TextureDescriptor* dirDesc = MTL::TextureDescriptor::texture2DDescriptor(
        MTL::PixelFormatDepth32Float, static_cast<NS::UInteger>(m_shadowDirSize),
        static_cast<NS::UInteger>(m_shadowDirSize), false);
    dirDesc->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    dirDesc->setStorageMode(MTL::StorageModePrivate);
    m_shadowDirTexture = device->newTexture(dirDesc);
    dirDesc->release();

    MTL::TextureDescriptor* localDesc = MTL::TextureDescriptor::texture2DDescriptor(
        MTL::PixelFormatDepth32Float, static_cast<NS::UInteger>(m_shadowLocalSize),
        static_cast<NS::UInteger>(m_shadowLocalSize), false);
    localDesc->setTextureType(MTL::TextureType2DArray);
    localDesc->setArrayLength(MAX_LOCAL_SHADOW_SLICES);
    localDesc->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    localDesc->setStorageMode(MTL::StorageModePrivate);
    m_shadowLocalTexture = device->newTexture(localDesc);
    localDesc->release();

    if (!m_shadowDirTexture || !m_shadowLocalTexture)
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[MetalRenderer] Shadow depth textures failed — shadows disabled");
        ReleaseShadowResourcesMetal();
        m_shadowResourcesReady = false;
        return false;
    }
    m_shadowResourcesReady = true;
    return true;
}

void MetalRenderer::ReleaseShadowResourcesMetal()
{
    if (m_shadowDirTexture) { static_cast<MTL::Texture*>(m_shadowDirTexture)->release(); m_shadowDirTexture = nullptr; }
    if (m_shadowLocalTexture) { static_cast<MTL::Texture*>(m_shadowLocalTexture)->release(); m_shadowLocalTexture = nullptr; }
    m_shadowResourcesReady = false;
}

// ---- Planar reflection resources ----------------------------------------------------------

bool MetalRenderer::CreatePlanarResourcesMetal()
{
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device) return false;

    const int q = std::clamp(config.myConfig.planarQuality, 0, 2);
    m_planarW = kMetalPlanarQualityW[q];
    m_planarH = kMetalPlanarQualityH[q];

    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(
        MTL::PixelFormatBGRA8Unorm, static_cast<NS::UInteger>(m_planarW), static_cast<NS::UInteger>(m_planarH), false);
    desc->setTextureType(MTL::TextureType2DArray);
    desc->setArrayLength(MAX_PLANAR_PLANES);
    desc->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    desc->setStorageMode(MTL::StorageModePrivate);
    m_planarTexture = device->newTexture(desc);
    desc->release();

    MTL::TextureDescriptor* depthDesc = MTL::TextureDescriptor::texture2DDescriptor(
        MTL::PixelFormatDepth32Float, static_cast<NS::UInteger>(m_planarW), static_cast<NS::UInteger>(m_planarH), false);
    depthDesc->setUsage(MTL::TextureUsageRenderTarget);
    depthDesc->setStorageMode(MTL::StorageModePrivate);
    m_planarDepthTexture = device->newTexture(depthDesc);
    depthDesc->release();

    if (!m_planarTexture || !m_planarDepthTexture)
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[MetalRenderer] Planar resources failed — planar reflections disabled");
        ReleasePlanarResourcesMetal();
        return false;
    }
    return true;
}

void MetalRenderer::ReleasePlanarResourcesMetal()
{
    if (m_planarTexture) { static_cast<MTL::Texture*>(m_planarTexture)->release(); m_planarTexture = nullptr; }
    if (m_planarDepthTexture) { static_cast<MTL::Texture*>(m_planarDepthTexture)->release(); m_planarDepthTexture = nullptr; }
    m_planarW = 0; m_planarH = 0;
}

// ---- Live reflection capture -----------------------------------------------------------------

bool MetalRenderer::CreateCaptureResourcesMetal()
{
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device) return false;

    // The capture cube is built at the reflection-probe size (64 / 128 /
    // 256 from config reflectionQuality) — the sky face copied in as the
    // background is exactly one probe face, so the sizes must match
    // (Vulkan parity: RenderReflectionCaptureVK uses m_reflSize).
    m_capSize = ReflectionProbeSizeFromConfig();
    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::textureCubeDescriptor(
        MTL::PixelFormatBGRA8Unorm, static_cast<NS::UInteger>(m_capSize), true);
    desc->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    desc->setStorageMode(MTL::StorageModePrivate);
    m_capTexture = device->newTexture(desc);
    desc->release();

    MTL::TextureDescriptor* depthDesc = MTL::TextureDescriptor::texture2DDescriptor(
        MTL::PixelFormatDepth32Float, static_cast<NS::UInteger>(m_capSize), static_cast<NS::UInteger>(m_capSize), false);
    depthDesc->setUsage(MTL::TextureUsageRenderTarget);
    depthDesc->setStorageMode(MTL::StorageModePrivate);
    m_capDepthTexture = device->newTexture(depthDesc);
    depthDesc->release();

    m_capFailed = (m_capTexture == nullptr || m_capDepthTexture == nullptr);
    if (m_capFailed)
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[MetalRenderer] Capture cube failed — live reflections disabled (sky probe only)");
        ReleaseCaptureResourcesMetal();
        return false;
    }

    // One-face staging buffer (Shared) for the sky-face copy into the
    // Private capture cube (blit encoder, one face per frame).
    m_capStagingBuffer = device->newBuffer(
        static_cast<NS::UInteger>(m_capSize) * static_cast<NS::UInteger>(m_capSize) * 4,
        MTL::ResourceStorageModeShared);
    m_capStagingMapped = m_capStagingBuffer ? static_cast<MTL::Buffer*>(m_capStagingBuffer)->contents() : nullptr;
    m_capBGR = true;    // swapchain is BGRA8Unorm — sky RGBA is swizzled on convert
    m_capSRGB = false;  // swapchain is not sRGB — no sRGB encode on convert
    return true;
}

void MetalRenderer::ReleaseCaptureResourcesMetal()
{
    if (m_capTexture) { static_cast<MTL::Texture*>(m_capTexture)->release(); m_capTexture = nullptr; }
    if (m_capDepthTexture) { static_cast<MTL::Texture*>(m_capDepthTexture)->release(); m_capDepthTexture = nullptr; }
    if (m_capStagingBuffer) { static_cast<MTL::Buffer*>(m_capStagingBuffer)->release(); m_capStagingBuffer = nullptr; m_capStagingMapped = nullptr; }
    m_capFailed = true;
}

// ---- Overlay resources ------------------------------------------------------------------------

bool MetalRenderer::CreateOverlayResources(uint32_t width, uint32_t height)
{
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device || width == 0 || height == 0) return false;

    m_overlayWidth  = width;
    m_overlayHeight = height;
    m_overlayCpu.assign(static_cast<size_t>(width) * height * 4, 0);
    m_bgOverlayCpu.assign(static_cast<size_t>(width) * height * 4, 0);
    m_overlayDirty = true;
    m_bgOverlayDirty = true;

    auto makeOverlay = [&](MetalTexture& slot) -> bool
    {
        // RGBA8Unorm (not the BGRA swapchain format): the CPU buffer is
        // filled with straight RGBA bytes (movie frames, CoreText output),
        // so no per-pixel swizzle is needed anywhere.
        MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(
            MTL::PixelFormatRGBA8Unorm, width, height, false);
        desc->setUsage(MTL::TextureUsageShaderRead);
        desc->setStorageMode(MTL::StorageModeShared);
        if (slot.texture) static_cast<MTL::Texture*>(slot.texture)->release();
        slot.texture = device->newTexture(desc);
        desc->release();
        slot.width = width; slot.height = height;
        slot.isValid = (slot.texture != nullptr);
        return slot.isValid;
    };
    const bool ok = makeOverlay(m_overlayTexture) && makeOverlay(m_bgOverlayTexture);
    if (!ok)
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[MetalRenderer] Overlay textures failed");
    return ok;
}

void MetalRenderer::ReleaseOverlayResources()
{
    if (m_overlayTexture.texture) { static_cast<MTL::Texture*>(m_overlayTexture.texture)->release(); m_overlayTexture = MetalTexture{}; }
    if (m_bgOverlayTexture.texture) { static_cast<MTL::Texture*>(m_bgOverlayTexture.texture)->release(); m_bgOverlayTexture = MetalTexture{}; }
    m_overlayCpu.clear(); m_bgOverlayCpu.clear();
    m_overlayWidth = 0; m_overlayHeight = 0;
    m_overlayDirty = false; m_bgOverlayDirty = false;
}

// ---- Cleanup --------------------------------------------------------------------------------------

void MetalRenderer::Cleanup()
{
    if (m_bHasCleanedUp) return;
    m_bHasCleanedUp = true;
    bIsInitialized.store(false);

    WaitForGPUToFinish();

    // Model side-table buffers first (they reference the device).
    for (auto& entry : m_metalModelBuffers)
    {
        MetalModelBuffers& b = entry.second;
        if (b.vertexBuffer) static_cast<MTL::Buffer*>(b.vertexBuffer)->release();
        if (b.indexBuffer) static_cast<MTL::Buffer*>(b.indexBuffer)->release();
        if (b.uniformBuffer) static_cast<MTL::Buffer*>(b.uniformBuffer)->release();
        if (b.materialBuffer) static_cast<MTL::Buffer*>(b.materialBuffer)->release();
        for (MetalTexture& t : b.textures) DestroyMetalTexture(t);
    }
    m_metalModelBuffers.clear();

    FlushTextCache();
    for (MetalTexture& t : m_textures2D) DestroyMetalTexture(t);
    for (MetalTexture& t : m_textures3D) DestroyMetalTexture(t);
    DestroyMetalTexture(m_defaultDiffuse);
    DestroyMetalTexture(m_defaultNormal);
    DestroyMetalTexture(m_defaultOrm);
    DestroyMetalTexture(m_defaultAo);

    ReleaseOverlayResources();
    ReleaseShadowResourcesMetal();
    ReleasePlanarResourcesMetal();
    ReleaseCaptureResourcesMetal();
    ReleasePlatformOverlayResources();
    DestroyFrameUniformBuffers();

    if (m_depthTexture) { static_cast<MTL::Texture*>(m_depthTexture)->release(); m_depthTexture = nullptr; }
    if (m_msaaColorTexture) { static_cast<MTL::Texture*>(m_msaaColorTexture)->release(); m_msaaColorTexture = nullptr; }
    ReleaseRenderAngleResources();
    if (m_quadVertexBuffer) { static_cast<MTL::Buffer*>(m_quadVertexBuffer)->release(); m_quadVertexBuffer = nullptr; }
    if (m_samplerLinear) { static_cast<MTL::SamplerState*>(m_samplerLinear)->release(); m_samplerLinear = nullptr; }
    if (m_samplerLinearClamp) { static_cast<MTL::SamplerState*>(m_samplerLinearClamp)->release(); m_samplerLinearClamp = nullptr; }
    if (m_samplerNearest) { static_cast<MTL::SamplerState*>(m_samplerNearest)->release(); m_samplerNearest = nullptr; }
    if (m_samplerMirror) { static_cast<MTL::SamplerState*>(m_samplerMirror)->release(); m_samplerMirror = nullptr; }
    if (m_samplerShadow) { static_cast<MTL::SamplerState*>(m_samplerShadow)->release(); m_samplerShadow = nullptr; }
    if (m_reflSampler) { static_cast<MTL::SamplerState*>(m_reflSampler)->release(); m_reflSampler = nullptr; }
    if (m_reflTexture) { static_cast<MTL::Texture*>(m_reflTexture)->release(); m_reflTexture = nullptr; }
    if (m_3dPipeline) { static_cast<MTL::RenderPipelineState*>(m_3dPipeline)->release(); m_3dPipeline = nullptr; }
    if (m_3dPipelineMSAA) { static_cast<MTL::RenderPipelineState*>(m_3dPipelineMSAA)->release(); m_3dPipelineMSAA = nullptr; }
    if (m_2dPipeline) { static_cast<MTL::RenderPipelineState*>(m_2dPipeline)->release(); m_2dPipeline = nullptr; }
    if (m_shadowPipeline) { static_cast<MTL::RenderPipelineState*>(m_shadowPipeline)->release(); m_shadowPipeline = nullptr; }
    if (m_depthStencilState) { static_cast<MTL::DepthStencilState*>(m_depthStencilState)->release(); m_depthStencilState = nullptr; }
    if (m_depthStencilStateNoWrite) { static_cast<MTL::DepthStencilState*>(m_depthStencilStateNoWrite)->release(); m_depthStencilStateNoWrite = nullptr; }
    if (m_depthStencilStateShadow) { static_cast<MTL::DepthStencilState*>(m_depthStencilStateShadow)->release(); m_depthStencilStateShadow = nullptr; }
    if (m_library) { static_cast<MTL::Library*>(m_library)->release(); m_library = nullptr; }
    if (m_libraryVertex) { static_cast<MTL::Library*>(m_libraryVertex)->release(); m_libraryVertex = nullptr; }
    if (m_libraryPixel) { static_cast<MTL::Library*>(m_libraryPixel)->release(); m_libraryPixel = nullptr; }
    if (m_commandQueue) { static_cast<MTL::CommandQueue*>(m_commandQueue)->release(); m_commandQueue = nullptr; }
    if (m_device) { static_cast<MTL::Device*>(m_device)->release(); m_device = nullptr; }
    m_metalLayer = nullptr;
}

// ---- Resize / layer -------------------------------------------------------------------------------

void MetalRenderer::ResizeMetalLayer(uint32_t width, uint32_t height)
{
    CA::MetalLayer* layer = static_cast<CA::MetalLayer*>(m_metalLayer);
    if (!layer) return;
    UpdateMetalLayerDrawableSize(m_metalLayer, width, height, m_contentScale);
}

bool MetalRenderer::Resize(uint32_t width, uint32_t height)
{
    if (m_bHasCleanedUp) return false;
    if (width == 0 || height == 0) return false;
    // Render Angle: compare against the PHYSICAL size (m_renderTargetWidth is the swapped canvas at 90 / 270).
    if (width == (m_angle ? m_anglePhysW : m_renderTargetWidth) && height == (m_angle ? m_anglePhysH : m_renderTargetHeight)) return true;

    wasResizing.store(true);
    threadManager.threadVars.bIsResizing.store(true);

    // Drain the in-progress frame (RenderFrame checks bIsResizing and
    // yields, so a plain wait is enough — no TOCTOU spin like Vulkan's
    // old bIsRendering wait; the frame lock is held by the render thread
    // only while recording).
    WaitForGPUToFinish();

    m_renderTargetWidth  = width;
    m_renderTargetHeight = height;
    iOrigWidth  = static_cast<int>(width);
    iOrigHeight = static_cast<int>(height);

    ResizeMetalLayer(width, height);
    ApplyRenderAngleSize(width, height);             // Render Angle: canvas size from here on (identity at 0 deg)
    CreateDepthResources();
    CreateOverlayResources(m_renderTargetWidth, m_renderTargetHeight);
    myCamera.UpdateResolution(m_renderTargetWidth, m_renderTargetHeight,
        (m_renderTargetHeight > 0) ? static_cast<float>(m_renderTargetWidth) / static_cast<float>(m_renderTargetHeight) : (16.0f / 9.0f));

    threadManager.threadVars.bIsResizing.store(false);
    wasResizing.store(false);
    ResumeLoader(true);
    return true;
}

// ---- Synchronisation / threads ----------------------------------------------------------------------

void MetalRenderer::WaitForGPUToFinish()
{
    MTL::CommandQueue* queue = static_cast<MTL::CommandQueue*>(m_commandQueue);
    if (!queue) return;
    // Hold the queue mutex so no thread is mid-submit when we wait.
    // Metal has no vkDeviceWaitIdle: a committed empty command buffer is
    // the idle barrier — the queue executes in order, so waiting on it
    // waits for every earlier buffer too.
    std::lock_guard<std::mutex> lock(m_queueMutex);
    MTL::CommandBuffer* cb = queue->commandBuffer();
    if (!cb) return;
    cb->commit();
    cb->waitUntilCompleted();
}

void MetalRenderer::WaitToFinishThenPauseThread()
{
    WaitForGPUToFinish();
    threadManager.PauseThread(THREAD_RENDERER);
}

bool MetalRenderer::StartRendererThreads()
{
    bool result = true;
    try
    {
        threadManager.SetThread(THREAD_LOADER, [this]() { LoaderTaskThread(); }, true);
        threadManager.StartThread(THREAD_LOADER);
#ifdef RENDERER_IS_THREAD
        threadManager.SetThread(THREAD_RENDERER, [this]() { RenderFrame(); }, true);
        threadManager.StartThread(THREAD_RENDERER);
#endif
    }
    catch (const std::exception&)
    {
        result = false;
    }
    return result;
}

void MetalRenderer::ResumeLoader(bool isResizing)
{
    wasResizing.store(isResizing);
    threadManager.ResumeThread(THREAD_LOADER);
}

// LoaderTaskThread body is the SHARED one in IOLoaderThread.cpp (its
// #if/#elif chain gains a __USE_METAL__ arm selecting MetalRenderer).
// Metal needs no loader GL/EGL context: MTL objects are created on any
// thread and uploads serialise on m_queueMutex.

// ---- Textures -----------------------------------------------------------------------------------------

MetalTexture MetalRenderer::CreateTextureFromRGBA(const uint8_t* pixels, uint32_t width, uint32_t height,
                                                 bool srgb, bool mipmapped)
{
    MetalTexture tex{};
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device || width == 0 || height == 0) return tex;

    (void)srgb;       // v1: all textures are linear RGBA8Unorm (matches the non-sRGB Vulkan swapchain path)
    (void)mipmapped;  // v1: no mip chain is generated (samplers use NotMipmapped); the capture cube is the exception
    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(
        MTL::PixelFormatRGBA8Unorm, width, height, false);
    desc->setUsage(MTL::TextureUsageShaderRead);
    desc->setStorageMode(MTL::StorageModeShared);
    MTL::Texture* texture = device->newTexture(desc);
    desc->release();
    if (!texture) return tex;

    if (pixels)
    {
        MTL::Region region = MTL::Region::Make2D(0, 0, width, height);
        texture->replaceRegion(region, 0, pixels, static_cast<NS::UInteger>(width) * 4);
    }
    tex.texture = texture;
    tex.width = width;
    tex.height = height;
    tex.isValid = true;
    return tex;
}

void MetalRenderer::DestroyMetalTexture(MetalTexture& tex)
{
    if (tex.texture)
    {
        static_cast<MTL::Texture*>(tex.texture)->release();
        tex.texture = nullptr;
    }
    tex.width = 0; tex.height = 0; tex.isValid = false;
}

bool MetalRenderer::LoadTexture(int textureId, const std::wstring& filename, bool is2D)
{
    LoadTrack::Note(is2D ? LoadTrack::kImage2D : LoadTrack::kTexture3D, filename);   // loading-screen registry
    const int maxIdx = is2D ? MAX_TEXTURE_BUFFERS : MAX_TEXTURE_BUFFERS_3D;
    if (textureId < 0 || textureId >= maxIdx)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR,
            L"[MetalRenderer] LoadTexture: index " + std::to_wstring(textureId) + L" out of range");
        return false;
    }
    if (filename.empty()) return false;
    if (!m_device)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR,
            L"[MetalRenderer] LoadTexture: Metal device not ready, cannot load: " + filename);
        return false;
    }

    std::filesystem::path fullPath = AssetsDir / filename;
    return LoadTextureFromFilePlatform(filename, is2D, textureId, fullPath);
}

bool MetalRenderer::LoadAllKnownTextures()
{
    bool allOk = true;
    for (int i = 0; i < MAX_TEXTURE_BUFFERS; ++i)
    {
        if (texFilename[i].empty()) continue;
        if (!LoadTexture(i, texFilename[i], true))
        {
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"[MetalRenderer] Could not load 2D texture: " + texFilename[i]);
            allOk = false;
        }
    }
    return allOk;
}

void MetalRenderer::UnloadTexture(int textureId)
{
    if (textureId < 0 || textureId >= MAX_TEXTURE_BUFFERS) return;
    DestroyMetalTexture(m_textures2D[textureId]);
    ReleasePlatformTexture(textureId);
}

void MetalRenderer::ReleasePlatformTexture(int textureId)
{
    (void)textureId;   // No D2D/WIC sidecar on Apple — the MTL texture is the whole texture.
}

void* MetalRenderer::GetSamplerForWrap(int wrapU, int wrapV)
{
    // 0=REPEAT 1=CLAMP 2=MIRROR (GLTF sampler wrapS/wrapT, FBX WrapModeU/V).
    if (wrapU == 2 || wrapV == 2) return m_samplerMirror;
    if (wrapU == 1 || wrapV == 1) return m_samplerLinearClamp;
    return m_samplerLinear;
}

// ============================================================================
// Camera — faithful port of OpenGLCamera.cpp (same jump / rotation /
// history machinery, same LH world, same lookAtLH view matrices).
// The ONLY Metal difference is the projection: MakeMetalProjection builds
// a left-handed [0,1]-depth matrix (Metal NDC is Y-up like OpenGL, depth
// [0,1] like Vulkan), replacing every glm::perspectiveLH_NO call.
// There is no METALCamera.cpp (Metal/CMakeLists.txt does not list one),
// so the implementations live here in a clearly-delimited section.
// ============================================================================

glm::mat4 Camera::MakeMetalProjection(float fovYRadians, float aspect, float nearPlane, float farPlane) const
{
    // glm::perspectiveLH_ZO semantics, written out by hand so no
    // glm/gtc extension header is required.  Column-major (m[col][row]):
    //   [ f/aspect  0  0  0 ]     f = 1 / tan(fovY/2)
    //   [ 0  f  0  0 ]
    //   [ 0  0  far/(far-near)  -(far*near)/(far-near) ]
    //   [ 0  0  1  0 ]
    // Depth [0,1]: near maps to 0, far maps to 1.  No Y-flip: Metal NDC
    // Y points up, like OpenGL (unlike Vulkan).
    const float f = 1.0f / std::tan(fovYRadians * 0.5f);
    const float range = farPlane - nearPlane;
    glm::mat4 m(0.0f);
    m[0][0] = f / aspect;
    m[1][1] = f;
    m[2][2] = farPlane / range;
    m[2][3] = 1.0f;
    m[3][2] = -(farPlane * nearPlane) / range;
    return m;
}

Camera::Camera() {
    position = glm::vec3(0.0f, 0.0f, -5.0f);
    target   = glm::vec3(0.0f, 0.0f,  0.0f);
    up       = glm::vec3(0.0f, 1.0f,  0.0f);

    m_isJumping               = false;
    m_focusOnTarget           = false;
    m_isJumpingBackInHistory  = false;
    m_historyJumpStepsRemaining = 0;
    m_jumpStartPosition  = glm::vec3(0.0f);
    m_jumpTargetPosition = glm::vec3(0.0f);
    m_originalTarget     = glm::vec3(0.0f);
    m_jumpSpeed          = 1;
    m_currentPathIndex   = 0;
    m_jumpAnimationTimer = 0.0f;
    m_totalJumpTime      = 0.0f;

    m_screenWidth  = static_cast<float>(config.myConfig.resolutionWidth);
    m_screenHeight = static_cast<float>(config.myConfig.resolutionHeight);
    m_aspectRatio  = LookupAspectRatio(config.myConfig.resolutionWidth, config.myConfig.resolutionHeight);
    m_fieldOfView  = glm::radians(static_cast<float>(config.myConfig.fov));
    m_nearPlane    = config.myConfig.nearPlane;
    m_farPlane     = config.myConfig.farPlane;

    m_isRotatingAroundTarget = false;
    m_continuousRotation     = false;
    m_rotateAroundX          = false;
    m_rotateAroundY          = false;
    m_rotateAroundZ          = false;
    m_rotationSpeedX  = 60.0f;
    m_rotationSpeedY  = 60.0f;
    m_rotationSpeedZ  = 60.0f;
    m_currentRotationX = 0.0f;
    m_currentRotationY = 0.0f;
    m_currentRotationZ = 0.0f;
    m_targetRotationX  = 360.0f;
    m_targetRotationY  = 360.0f;
    m_targetRotationZ  = 360.0f;
    m_rotationStartPosition = glm::vec3(0.0f);
    m_rotationTarget        = glm::vec3(0.0f);
    m_rotationDistance      = 0.0f;

    m_jumpHistory.reserve(MAX_JUMP_HISTORY);

    SetupDefaultCamera(m_screenWidth, m_screenHeight);
    UpdateViewMatrix();

    #if defined(_DEBUG_CAMERA_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Metal Camera created successfully with enhanced jump animation, history support, and continuous rotation");
    #endif
}

Camera::~Camera() {
    if (m_isRotatingAroundTarget)
    {
        StopRotating();
        #if defined(_DEBUG_CAMERA_)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[Camera] Stopped rotation during destructor cleanup");
        #endif
    }

    m_currentTravelPath.clear();
    m_jumpHistory.clear();

    m_isRotatingAroundTarget = false;
    m_continuousRotation     = false;
    m_rotateAroundX          = false;
    m_rotateAroundY          = false;
    m_rotateAroundZ          = false;

    #if defined(_DEBUG_CAMERA_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Metal Camera destroyed with complete jump animation, history, and rotation cleanup!");
    #endif
}

// === RESIZE STATE FUNCTIONS ===

void Camera::SaveCameraStateForResize()
{
    #if defined(_DEBUG_WINSYSTEM_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[CAMERA] SaveCameraStateForResize() called");
    #endif

    try {
        savedCameraState.position = position;
        savedCameraState.target   = target;
        savedCameraState.up       = up;
        savedCameraState.yaw      = m_yaw;
        savedCameraState.pitch    = m_pitch;

        try {
            float currentFov = GetFieldOfView();
            if (currentFov > 0.0f && currentFov < 180.0f)
                savedCameraState.fieldOfView = currentFov;
            else
                savedCameraState.fieldOfView = 45.0f;
        }
        catch (...) { savedCameraState.fieldOfView = 45.0f; }

        try {
            float currentNear = GetNearPlane();
            float currentFar  = GetFarPlane();
            if (currentNear > 0.0f && currentFar > currentNear) {
                savedCameraState.nearPlane = currentNear;
                savedCameraState.farPlane  = currentFar;
            } else {
                savedCameraState.nearPlane = 0.1f;
                savedCameraState.farPlane  = 1000.0f;
            }
        }
        catch (...) {
            savedCameraState.nearPlane = 0.1f;
            savedCameraState.farPlane  = 1000.0f;
        }

        savedCameraState.isValid = true;
    }
    catch (...) { savedCameraState.isValid = false; }
}

void Camera::RestoreCameraStateAfterResize()
{
    #if defined(_DEBUG_WINSYSTEM_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[CAMERA] RestoreCameraStateAfterResize() called");
    #endif

    if (!savedCameraState.isValid) return;

    try {
        position = savedCameraState.position;
        target   = savedCameraState.target;
        up       = savedCameraState.up;
        m_yaw    = savedCameraState.yaw;
        m_pitch  = savedCameraState.pitch;

        float aspectRatio = 16.0f / 9.0f;
        if (winMetrics.width > 0 && winMetrics.height > 0)
            aspectRatio = static_cast<float>(winMetrics.width) / static_cast<float>(winMetrics.height);
        else if (config.myConfig.aspectRatio > 0.0f)
            aspectRatio = static_cast<float>(config.myConfig.aspectRatio);

        aspectRatio = std::clamp(aspectRatio, 0.5f, 4.0f);

        try {
            float fovToRestore = savedCameraState.fieldOfView;
            if (fovToRestore <= 0.0f || fovToRestore >= 180.0f) fovToRestore = 45.0f;

            float fovRadians = glm::radians(fovToRestore);
            float nearPlane  = std::max(0.01f, savedCameraState.nearPlane);
            float farPlane   = std::max(nearPlane + 1.0f, savedCameraState.farPlane);

            projectionMatrix = MakeMetalProjection(fovRadians, aspectRatio, nearPlane, farPlane);
        }
        catch (...) {
            projectionMatrix = MakeMetalProjection(glm::radians(45.0f), aspectRatio, 0.1f, 1000.0f);
        }

        try {
            glm::vec3 lookDir = glm::normalize(target - position);
            forward = lookDir;
            viewMatrix = glm::lookAtLH(position, target, up);
        }
        catch (...) {
            debug.logDebugMessage(LogLevel::LOG_WARNING, L"MetalCamera - unknown exception rebuilding view matrix; keeping previous view");
        }

        savedCameraState.isValid = false;
    }
    catch (...) { savedCameraState.isValid = false; }
}

// === CAMERA JUMP FUNCTIONALITY ===

void Camera::JumpTo(float new_x, float new_y, float new_z, int speed, bool FocusOnTarget)
{
    #if defined(_DEBUG_CAMERA_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"[Camera] JumpTo called: target(%.2f, %.2f, %.2f), speed=%d, focusOnTarget=%s",
            new_x, new_y, new_z, speed, FocusOnTarget ? L"true" : L"false");
    #endif

    try {
        if (speed <= 0) speed = 1;

        m_jumpStartPosition  = position;
        m_jumpTargetPosition = glm::vec3(new_x, new_y, new_z);
        m_focusOnTarget      = FocusOnTarget;

        if (m_focusOnTarget)
            m_originalTarget = target;

        float distance = glm::length(glm::vec2(position.x - new_x, position.z - new_z))
                       + abs(position.y - new_y);

        if (distance < 0.01f) return;

        int pathPoints = static_cast<int>((distance * 15.0f) / (speed * 2.0f)) + 15;
        pathPoints = std::clamp(pathPoints, 15, 120);

        m_currentTravelPath = CalculateSmoothTravelPath(m_jumpStartPosition, m_jumpTargetPosition, pathPoints);

        m_isJumping          = true;
        m_jumpSpeed          = speed;
        m_currentPathIndex   = 0;
        m_jumpAnimationTimer = 0.0f;

        float baseTime        = 0.8f;
        float speedMultiplier = 1.0f / (static_cast<float>(speed) * 1.5f);
        m_totalJumpTime       = baseTime * speedMultiplier * (1.0f + distance * 0.1f);
        m_totalJumpTime       = std::clamp(m_totalJumpTime, 0.2f, 3.0f);

        AddToJumpHistory(m_jumpStartPosition, m_jumpTargetPosition, m_currentTravelPath, speed, FocusOnTarget);
    }
    catch (const std::exception& e) {
        m_isJumping          = false;
        m_currentPathIndex   = 0;
        m_jumpAnimationTimer = 0.0f;
        exceptionHandler.LogException(e, "Camera::JumpTo");
    }
    catch (...) {
        m_isJumping          = false;
        m_currentPathIndex   = 0;
        m_jumpAnimationTimer = 0.0f;
        exceptionHandler.LogCustomException("Unknown exception in Camera::JumpTo", "Camera jump initialization");
    }
}

void Camera::JumpToWithYawPitch(float new_x, float new_y, float new_z, float newYaw, float newPitch, int speed, bool FocusOnTarget)
{
    try {
        if (speed <= 0) speed = 1;

        float normalizedYaw  = newYaw;
        const float two_pi   = glm::two_pi<float>();
        while (normalizedYaw >  two_pi) normalizedYaw -= two_pi;
        while (normalizedYaw < -two_pi) normalizedYaw += two_pi;

        const float maxPitch   = glm::half_pi<float>() - 0.01f;
        const float minPitch   = -maxPitch;
        float clampedPitch     = std::clamp(newPitch, minPitch, maxPitch);

        m_jumpStartPosition  = position;
        m_jumpTargetPosition = glm::vec3(new_x, new_y, new_z);
        m_focusOnTarget      = FocusOnTarget;
        m_yaw                = normalizedYaw;
        m_pitch              = clampedPitch;

        float cosPitch = FAST_COS(m_pitch);
        float sinPitch = FAST_SIN(m_pitch);
        float cosYaw   = FAST_COS(m_yaw);
        float sinYaw   = FAST_SIN(m_yaw);

        glm::vec3 newForward = glm::normalize(glm::vec3(
            cosPitch * sinYaw,
            sinPitch,
            cosPitch * cosYaw
        ));

        forward = newForward;

        if (!m_focusOnTarget) {
            m_originalTarget = m_jumpTargetPosition + newForward;
        } else {
            m_originalTarget = target;
        }

        float distance = glm::length(glm::vec2(position.x - new_x, position.z - new_z))
                       + abs(position.y - new_y);

        if (distance < 0.01f) {
            position = m_jumpTargetPosition;
            if (!m_focusOnTarget) {
                target = position + newForward;
            } else {
                target = m_originalTarget;
            }
            viewMatrix = glm::lookAtLH(position, target, up);
            return;
        }

        int pathPoints = static_cast<int>((distance * 15.0f) / (speed * 2.0f)) + 15;
        pathPoints = std::clamp(pathPoints, 15, 120);

        m_currentTravelPath  = CalculateSmoothTravelPath(m_jumpStartPosition, m_jumpTargetPosition, pathPoints);
        m_isJumping          = true;
        m_jumpSpeed          = speed;
        m_currentPathIndex   = 0;
        m_jumpAnimationTimer = 0.0f;

        float baseTime        = 0.8f;
        float speedMultiplier = 1.0f / (static_cast<float>(speed) * 1.5f);
        m_totalJumpTime       = baseTime * speedMultiplier * (1.0f + distance * 0.1f);
        m_totalJumpTime       = std::clamp(m_totalJumpTime, 0.2f, 3.0f);

        AddToJumpHistory(m_jumpStartPosition, m_jumpTargetPosition, m_currentTravelPath, speed, FocusOnTarget);
    }
    catch (const std::exception& e) {
        m_isJumping          = false;
        m_currentPathIndex   = 0;
        m_jumpAnimationTimer = 0.0f;
        exceptionHandler.LogException(e, "Camera::JumpToWithYawPitch");
    }
    catch (...) {
        m_isJumping          = false;
        m_currentPathIndex   = 0;
        m_jumpAnimationTimer = 0.0f;
        exceptionHandler.LogCustomException("Unknown exception in Camera::JumpToWithYawPitch", "Camera jump with orientation initialization");
    }
}

void Camera::UpdateJumpAnimation()
{
    UpdateContinuousRotation();

    if (!m_isJumping) return;

    try {
        float deltaTime  = 1.0f / 60.0f;
        float speedBoost = 1.8f;
        m_jumpAnimationTimer += deltaTime * speedBoost;

        float progress = std::clamp(m_jumpAnimationTimer / m_totalJumpTime, 0.0f, 1.0f);

        if (progress >= 1.0f)
        {
            position         = m_jumpTargetPosition;
            m_isJumping      = false;
            m_currentPathIndex   = 0;
            m_jumpAnimationTimer = 0.0f;

            if (m_isJumpingBackInHistory)
            {
                int entriesToRemove    = m_historyJumpStepsRemaining;
                int currentHistorySize = static_cast<int>(m_jumpHistory.size());
                if (entriesToRemove > 0 && entriesToRemove <= currentHistorySize)
                    RemoveForwardHistoryEntries(currentHistorySize - entriesToRemove);
                m_isJumpingBackInHistory    = false;
                m_historyJumpStepsRemaining = 0;
            }

            if (m_focusOnTarget)
            {
                glm::vec3 newFwd = glm::normalize(m_originalTarget - position);
                forward = newFwd;
                target  = m_originalTarget;

                float newYaw = FAST_ATAN2(newFwd.x, newFwd.z);
                float fwdLen = FAST_SQRT(newFwd.x * newFwd.x + newFwd.z * newFwd.z);
                float newPitch = FAST_ATAN2(newFwd.y, fwdLen);
                m_yaw   = newYaw;
                m_pitch = newPitch;
                up = glm::vec3(0.0f, 1.0f, 0.0f);
                viewMatrix = glm::lookAtLH(position, m_originalTarget, up);
            }
            else
            {
                float cosPitch = FAST_COS(m_pitch);
                float sinPitch = FAST_SIN(m_pitch);
                float cosYaw   = FAST_COS(m_yaw);
                float sinYaw   = FAST_SIN(m_yaw);

                glm::vec3 preservedFwd = glm::normalize(glm::vec3(
                    cosPitch * sinYaw, sinPitch, cosPitch * cosYaw));
                forward = preservedFwd;
                target  = position + preservedFwd;
                viewMatrix = glm::lookAtLH(position, target, up);
            }
            return;
        }

        float pathProgress   = CalculateJumpAnimationSpeed(progress, m_jumpSpeed);
        int   totalPoints    = static_cast<int>(m_currentTravelPath.size());

        if (totalPoints > 1)
        {
            float exactIndex     = pathProgress * (totalPoints - 1);
            int   curIdx         = static_cast<int>(exactIndex);
            int   nextIdx        = std::min(curIdx + 1, totalPoints - 1);
            float interpFactor   = exactIndex - curIdx;

            const glm::vec3& curPt  = m_currentTravelPath[curIdx];
            const glm::vec3& nextPt = m_currentTravelPath[nextIdx];

            position.x = FAST_MATH.FastLerp(curPt.x, nextPt.x, interpFactor);
            position.y = FAST_MATH.FastLerp(curPt.y, nextPt.y, interpFactor);
            position.z = FAST_MATH.FastLerp(curPt.z, nextPt.z, interpFactor);

            if (m_focusOnTarget)
            {
                glm::vec3 focusDir = glm::normalize(m_originalTarget - position);
                viewMatrix = glm::lookAtLH(position, m_originalTarget, up);
                forward    = focusDir;
                target     = m_originalTarget;

                float animYaw   = FAST_ATAN2(focusDir.x, focusDir.z);
                float fwdLen    = FAST_SQRT(focusDir.x * focusDir.x + focusDir.z * focusDir.z);
                float animPitch = FAST_ATAN2(focusDir.y, fwdLen);
                m_yaw   = animYaw;
                m_pitch = animPitch;
            }
            else
            {
                float cosPitch = FAST_COS(m_pitch);
                float sinPitch = FAST_SIN(m_pitch);
                float cosYaw   = FAST_COS(m_yaw);
                float sinYaw   = FAST_SIN(m_yaw);

                glm::vec3 storedFwd = glm::normalize(glm::vec3(
                    cosPitch * sinYaw, sinPitch, cosPitch * cosYaw));
                forward    = storedFwd;
                target     = position + storedFwd;
                viewMatrix = glm::lookAtLH(position, target, up);
            }
        }
    }
    catch (const std::exception& e) {
        m_isJumping          = false;
        m_currentPathIndex   = 0;
        m_jumpAnimationTimer = 0.0f;
        exceptionHandler.LogException(e, "Camera::UpdateJumpAnimation");
    }
    catch (...) {
        m_isJumping          = false;
        m_currentPathIndex   = 0;
        m_jumpAnimationTimer = 0.0f;
        exceptionHandler.LogCustomException("Unknown exception in Camera::UpdateJumpAnimation", "Camera jump animation");
    }
}

// === ROTATION FUNCTIONS ===

void Camera::RotateX(float degrees, int speed, bool FocusOnTarget)
{
    if (speed <= 0) speed = 2;
    if (abs(degrees) < 0.001f) return;

    glm::vec3 currentPos    = position;
    glm::vec3 currentTarget = target;
    glm::vec3 pivotPoint;
    glm::vec3 vectorToRotate;
    glm::vec3 newPosition;

    if (FocusOnTarget) {
        pivotPoint    = currentTarget;
        vectorToRotate = currentPos - pivotPoint;
    } else {
        pivotPoint    = currentPos;
        vectorToRotate = currentTarget - pivotPoint;
        newPosition    = position;
    }

    float rotDist = glm::length(vectorToRotate);
    if (rotDist < 0.1f) rotDist = 5.0f;

    float angleRad  = glm::radians(degrees);
    glm::mat4 rotMat = glm::rotate(glm::mat4(1.0f), angleRad, glm::vec3(1.0f, 0.0f, 0.0f));
    glm::vec3 rotatedVec = glm::vec3(rotMat * glm::vec4(vectorToRotate, 0.0f));
    rotatedVec = glm::normalize(rotatedVec) * rotDist;

    if (FocusOnTarget) {
        newPosition = pivotPoint + rotatedVec;
    } else {
        target = pivotPoint + rotatedVec;
    }

    JumpTo(newPosition.x, newPosition.y, newPosition.z, speed, FocusOnTarget);
}

void Camera::RotateY(float degrees, int speed, bool FocusOnTarget)
{
    if (speed <= 0) speed = 2;
    if (abs(degrees) < 0.001f) return;

    glm::vec3 currentPos    = position;
    glm::vec3 currentTarget = target;
    glm::vec3 pivotPoint;
    glm::vec3 vectorToRotate;
    glm::vec3 newPosition;

    if (FocusOnTarget) {
        pivotPoint    = currentTarget;
        vectorToRotate = currentPos - pivotPoint;
    } else {
        pivotPoint    = currentPos;
        vectorToRotate = currentTarget - pivotPoint;
        newPosition    = position;
    }

    float rotDist = glm::length(vectorToRotate);
    if (rotDist < 0.1f) rotDist = 5.0f;

    float angleRad  = glm::radians(degrees);
    glm::mat4 rotMat = glm::rotate(glm::mat4(1.0f), angleRad, glm::vec3(0.0f, 1.0f, 0.0f));
    glm::vec3 rotatedVec = glm::vec3(rotMat * glm::vec4(vectorToRotate, 0.0f));
    rotatedVec = glm::normalize(rotatedVec) * rotDist;

    if (FocusOnTarget) {
        newPosition = pivotPoint + rotatedVec;
    } else {
        target = pivotPoint + rotatedVec;
    }

    JumpTo(newPosition.x, newPosition.y, newPosition.z, speed, FocusOnTarget);
}

void Camera::RotateZ(float degrees, int speed, bool FocusOnTarget)
{
    if (speed <= 0) speed = 2;
    if (abs(degrees) < 0.001f) return;

    glm::vec3 currentPos    = position;
    glm::vec3 currentTarget = target;
    glm::vec3 pivotPoint;
    glm::vec3 vectorToRotate;
    glm::vec3 newPosition;

    if (FocusOnTarget) {
        pivotPoint    = currentTarget;
        vectorToRotate = currentPos - pivotPoint;
    } else {
        pivotPoint    = currentPos;
        vectorToRotate = currentTarget - pivotPoint;
        newPosition    = position;
    }

    float rotDist = glm::length(vectorToRotate);
    if (rotDist < 0.1f) rotDist = 5.0f;

    float angleRad  = glm::radians(degrees);
    glm::mat4 rotMat = glm::rotate(glm::mat4(1.0f), angleRad, glm::vec3(0.0f, 0.0f, 1.0f));
    glm::vec3 rotatedVec = glm::vec3(rotMat * glm::vec4(vectorToRotate, 0.0f));
    rotatedVec = glm::normalize(rotatedVec) * rotDist;

    if (FocusOnTarget) {
        newPosition = pivotPoint + rotatedVec;
    } else {
        target = pivotPoint + rotatedVec;
    }

    JumpTo(newPosition.x, newPosition.y, newPosition.z, speed, FocusOnTarget);
}

void Camera::RotateXYZ(float xDegrees, float yDegrees, float zDegrees, int speed, bool FocusOnTarget)
{
    if (speed <= 0) speed = 2;
    if (abs(xDegrees) < 0.001f && abs(yDegrees) < 0.001f && abs(zDegrees) < 0.001f) return;

    glm::vec3 pivotPoint;
    glm::vec3 vectorToRotate;

    if (FocusOnTarget) {
        pivotPoint    = target;
        vectorToRotate = position - pivotPoint;
    } else {
        pivotPoint    = position;
        vectorToRotate = target - pivotPoint;
    }

    float rotDist = glm::length(vectorToRotate);
    if (rotDist < 0.1f) rotDist = 5.0f;

    float radX = glm::radians(xDegrees);
    float radY = glm::radians(yDegrees);
    float radZ = glm::radians(zDegrees);

    // GLM is column-major (M*v), so to apply X then Y then Z we reverse multiply order
    glm::mat4 rotMatX = glm::rotate(glm::mat4(1.0f), radX, glm::vec3(1.0f, 0.0f, 0.0f));
    glm::mat4 rotMatY = glm::rotate(glm::mat4(1.0f), radY, glm::vec3(0.0f, 1.0f, 0.0f));
    glm::mat4 rotMatZ = glm::rotate(glm::mat4(1.0f), radZ, glm::vec3(0.0f, 0.0f, 1.0f));
    glm::mat4 combined = rotMatZ * rotMatY * rotMatX;

    glm::vec3 rotatedVec = glm::vec3(combined * glm::vec4(vectorToRotate, 0.0f));
    rotatedVec = glm::normalize(rotatedVec) * rotDist;

    glm::vec3 newPosition;
    if (FocusOnTarget) {
        newPosition = pivotPoint + rotatedVec;
    } else {
        newPosition = position;
        target      = pivotPoint + rotatedVec;
    }

    JumpTo(newPosition.x, newPosition.y, newPosition.z, speed, FocusOnTarget);
}

void Camera::RotateToOppositeSide(int speed)
{
    if (speed <= 0) speed = 2;
    if (m_isJumping) return;

    glm::vec3 lookDir = glm::normalize(target - position);
    float currentPitch = FAST_ASIN(lookDir.y);
    float pitchDegrees = glm::degrees(currentPitch);

    char primaryAxis = DeterminePrimaryLookDirection();
    float rotationAngle = 180.0f;

    if (abs(pitchDegrees) > 60.0f)
        RotateZ(rotationAngle, speed, true);
    else if (abs(pitchDegrees) < 30.0f)
        RotateY(rotationAngle, speed, true);
    else
    {
        switch (primaryAxis)
        {
            case 'X': RotateY(rotationAngle, speed, true); break;
            case 'Y': RotateX(rotationAngle, speed, true); break;
            default:  RotateY(rotationAngle, speed, true); break;
        }
    }
}

char Camera::DeterminePrimaryLookDirection() const
{
    glm::vec3 lookDir = glm::normalize(target - position);
    float absX = abs(lookDir.x);
    float absY = abs(lookDir.y);
    float absZ = abs(lookDir.z);

    const float thresh = 0.1f;
    float maxComp = std::max({absX, absY, absZ});

    if (absX >= maxComp && absX > absY + thresh && absX > absZ + thresh) return 'X';
    if (absY >= maxComp && absY > absX + thresh && absY > absZ + thresh) return 'Y';
    if (absZ >= maxComp && absZ > absX + thresh && absZ > absY + thresh) return 'Z';
    return 'D';
}

glm::vec3 Camera::CalculateRotatedPosition(const glm::vec3& currentPos, const glm::vec3& pivot, float angleX, float angleY, float angleZ) const
{
    float radX = glm::radians(angleX);
    float radY = glm::radians(angleY);
    float radZ = glm::radians(angleZ);

    glm::vec3 relPos = currentPos - pivot;

    glm::mat4 rotX   = glm::rotate(glm::mat4(1.0f), radX, glm::vec3(1.0f, 0.0f, 0.0f));
    glm::mat4 rotY   = glm::rotate(glm::mat4(1.0f), radY, glm::vec3(0.0f, 1.0f, 0.0f));
    glm::mat4 rotZ   = glm::rotate(glm::mat4(1.0f), radZ, glm::vec3(0.0f, 0.0f, 1.0f));
    glm::mat4 combined = rotZ * rotY * rotX;

    glm::vec3 rotated = glm::vec3(combined * glm::vec4(relPos, 0.0f));
    return pivot + rotated;
}

// === STATUS AND UTILITY FUNCTIONS ===

bool Camera::IsJumping() const { return m_isJumping; }

float Camera::GetJumpProgress() const
{
    if (!m_isJumping || m_totalJumpTime <= 0.0f) return 0.0f;
    return std::clamp(m_jumpAnimationTimer / m_totalJumpTime, 0.0f, 1.0f);
}

void Camera::CancelJump()
{
    if (m_isJumping) {
        m_isJumping          = false;
        m_currentPathIndex   = 0;
        m_jumpAnimationTimer = 0.0f;
        m_currentTravelPath.clear();
    }
}

const std::vector<CameraJumpHistoryEntry>& Camera::GetJumpHistory() const { return m_jumpHistory; }

void Camera::ClearJumpHistory() { m_jumpHistory.clear(); }

// === PRIVATE HELPER FUNCTIONS ===

void Camera::UpdateYawPitchFromDirection(const glm::vec3& direction)
{
    m_yaw = FAST_ATAN2(direction.x, direction.z);

    float horizLen = FAST_SQRT(direction.x * direction.x + direction.z * direction.z);
    m_pitch        = FAST_ATAN2(direction.y, horizLen);

    const float maxPitch = glm::half_pi<float>() - 0.01f;
    m_pitch = std::clamp(m_pitch, -maxPitch, maxPitch);
}

std::vector<glm::vec3> Camera::CalculateSmoothTravelPath(const glm::vec3& start, const glm::vec3& end, int pathPoints) const
{
    std::vector<glm::vec3> path;
    path.reserve(pathPoints);

    glm::vec3 midpoint = (start + end) * 0.5f;
    float distance = glm::length(glm::vec2(start.x - end.x, start.z - end.z));
    float arcHeight = distance * 0.1f;

    glm::vec3 cp1 = start + (midpoint - start) * 0.3f + glm::vec3(0.0f, arcHeight, 0.0f);
    glm::vec3 cp2 = start + (midpoint - start) * 0.7f + glm::vec3(0.0f, arcHeight, 0.0f);

    for (int i = 0; i < pathPoints; ++i)
    {
        float t       = static_cast<float>(i) / static_cast<float>(pathPoints - 1);
        float smoothT = FAST_MATH.FastSmoothStep(0.0f, 1.0f, t);

        float invT  = 1.0f - smoothT;
        float invT2 = invT * invT;
        float invT3 = invT2 * invT;
        float t2    = smoothT * smoothT;
        float t3    = t2 * smoothT;

        glm::vec3 point;
        point.x = invT3 * start.x + 3.0f * invT2 * smoothT * cp1.x + 3.0f * invT * t2 * cp2.x + t3 * end.x;
        point.y = invT3 * start.y + 3.0f * invT2 * smoothT * cp1.y + 3.0f * invT * t2 * cp2.y + t3 * end.y;
        point.z = invT3 * start.z + 3.0f * invT2 * smoothT * cp1.z + 3.0f * invT * t2 * cp2.z + t3 * end.z;

        path.push_back(point);
    }

    return path;
}

float Camera::CalculateJumpAnimationSpeed(float progress, int speed) const
{
    float speedMultiplier = 1.0f / (static_cast<float>(speed) * 0.3f);
    speedMultiplier = std::clamp(speedMultiplier, 0.1f, 3.0f);

    float easedProgress = FAST_MATH.FastEaseInOut(0.0f, 1.0f, progress);
    float baseSpeed     = easedProgress * speedMultiplier;
    float boostSpeed    = progress * (2.0f - speedMultiplier);

    return std::clamp(baseSpeed + boostSpeed, 0.0f, 1.0f);
}

void Camera::AddToJumpHistory(const glm::vec3& start, const glm::vec3& end, const std::vector<glm::vec3>& path, int speed, bool focusOnTarget)
{
    if (m_isJumpingBackInHistory) return;

    CameraJumpHistoryEntry entry;
    entry.startPosition  = start;
    entry.endPosition    = end;
    entry.travelPath     = path;
    entry.speed          = speed;
    entry.focusOnTarget  = focusOnTarget;
    entry.originalTarget = m_originalTarget;
    entry.timestamp      = std::chrono::system_clock::now();
    entry.totalDistance  = glm::length(glm::vec2(start.x - end.x, start.z - end.z)) + abs(start.y - end.y);

    m_jumpHistory.push_back(entry);

    while (m_jumpHistory.size() > MAX_JUMP_HISTORY)
        m_jumpHistory.erase(m_jumpHistory.begin());
}

void Camera::JumpBackHistory(int numOfJumps)
{
    if (numOfJumps <= 0 || m_isJumping || m_jumpHistory.empty()) return;

    int maxJumps    = static_cast<int>(m_jumpHistory.size());
    int actualJumps = std::min(numOfJumps, maxJumps);
    int targetIdx   = maxJumps - actualJumps;

    const CameraJumpHistoryEntry& targetEntry = m_jumpHistory[targetIdx];

    m_isJumpingBackInHistory    = true;
    m_historyJumpStepsRemaining = actualJumps;

    if (targetEntry.focusOnTarget) {
        target           = targetEntry.originalTarget;
        m_originalTarget = targetEntry.originalTarget;
    }

    JumpTo(targetEntry.startPosition.x, targetEntry.startPosition.y, targetEntry.startPosition.z,
           std::max(1, targetEntry.speed), targetEntry.focusOnTarget);
}

void Camera::RemoveForwardHistoryEntries(int fromIndex)
{
    if (fromIndex < 0 || fromIndex >= static_cast<int>(m_jumpHistory.size())) return;
    m_jumpHistory.erase(m_jumpHistory.begin() + fromIndex, m_jumpHistory.end());
}

int Camera::GetJumpHistoryCount() const { return static_cast<int>(m_jumpHistory.size()); }

// === EXISTING CAMERA FUNCTIONS ===

void Camera::SetLookDirection(glm::vec3 newForward, glm::vec3 newUp)
{
    forward = glm::normalize(newForward);
    up      = glm::normalize(newUp);
    target  = position + forward;
    viewMatrix = glm::lookAtLH(position, target, up);
}

void Camera::SetYawPitch(float newYaw, float newPitch)
{
    m_yaw   = newYaw;
    m_pitch = newPitch;

    glm::vec3 fwd = glm::normalize(glm::vec3(
        FAST_COS(m_pitch) * FAST_SIN(m_yaw),
        FAST_SIN(m_pitch),
        FAST_COS(m_pitch) * FAST_COS(m_yaw)
    ));
    forward = fwd;
    up      = glm::vec3(0.0f, 1.0f, 0.0f);
    target  = position + fwd;
    viewMatrix = glm::lookAtLH(position, target, up);
}

// Orbit view (see the header): the camera sits `distance` behind the target along the view direction.  m_yaw / m_pitch are stored in this class's own convention (radians, positive
// pitch looks UP) so later engine camera calls carry on from this view.
void Camera::SetOrbitView(float targetX, float targetY, float targetZ, float pitchDegDown, float yawDeg, float distance)
{
    const float p = glm::radians(pitchDegDown), y = glm::radians(yawDeg);
    const float sp = std::sin(p), cp = std::cos(p), sy = std::sin(y), cy = std::cos(y);
    forward  = glm::vec3(cp * sy, -sp, cp * cy);
    up       = glm::vec3(sp * sy, cp, sp * cy);                        // perpendicular to forward at every pitch, including straight down
    target   = glm::vec3(targetX, targetY, targetZ);
    position = target - forward * distance;
    m_yaw    = y;
    m_pitch  = -p;
    viewMatrix = glm::lookAtLH(position, target, up);
}

// The camera's right / up / forward unit vectors in world space (left-handed: right = up x forward).
void Camera::GetViewBasis(float outRight[3], float outUp[3], float outForward[3]) const
{
    const glm::vec3 r = glm::normalize(glm::cross(up, forward));
    outRight[0] = r.x;       outRight[1] = r.y;       outRight[2] = r.z;
    outUp[0] = up.x;         outUp[1] = up.y;         outUp[2] = up.z;
    outForward[0] = forward.x; outForward[1] = forward.y; outForward[2] = forward.z;
}

// The camera's view as the engine's math types (see the header): what a software renderer needs to project by hand.
void Camera::GetViewFrame(MyVector& outPosition, MyGeom::Mat3& outWorldToView, MyGeom::Mat3& outViewToWorld) const
{
    float r[3], u[3], f[3];
    GetViewBasis(r, u, f);
    outPosition = MyVector(position.x, position.y, position.z);
    outWorldToView.m[0] = r[0]; outWorldToView.m[1] = r[1]; outWorldToView.m[2] = r[2];     // rows: right, up, forward
    outWorldToView.m[3] = u[0]; outWorldToView.m[4] = u[1]; outWorldToView.m[5] = u[2];
    outWorldToView.m[6] = f[0]; outWorldToView.m[7] = f[1]; outWorldToView.m[8] = f[2];
    outViewToWorld.m[0] = r[0]; outViewToWorld.m[1] = u[0]; outViewToWorld.m[2] = f[0];     // the transpose
    outViewToWorld.m[3] = r[1]; outViewToWorld.m[4] = u[1]; outViewToWorld.m[5] = f[1];
    outViewToWorld.m[6] = r[2]; outViewToWorld.m[7] = u[2]; outViewToWorld.m[8] = f[2];
}

void Camera::MoveUp(float distance)    { position.y += distance; UpdateViewMatrix(); }
void Camera::MoveDown(float distance)  { position.y -= distance; UpdateViewMatrix(); }
void Camera::MoveRight(float distance) { position.x += distance; UpdateViewMatrix(); }
void Camera::MoveLeft(float distance)  { position.x -= distance; UpdateViewMatrix(); }

void Camera::MoveIn(float distance)
{
    position += forward * distance;
    target = position + forward;
    UpdateViewMatrix();
}

void Camera::MoveOut(float distance)
{
    position -= forward * distance;
    target = position + forward;
    UpdateViewMatrix();
}

void Camera::SetPosition(float x, float y, float z)
{
    position = glm::vec3(x, y, z);
    UpdateViewMatrix();
}

glm::vec3 Camera::GetPosition() const { return position; }

void Camera::SetTarget(const glm::vec3& newTarget)
{
    target     = newTarget;
    viewMatrix = glm::lookAtLH(position, target, up);
}

// === FOV / CLIPPING PLANE FUNCTIONS ===

float Camera::GetFieldOfView() const
{
    return glm::degrees(m_fieldOfView);
}

glm::vec3 Camera::GetUpVector() const { return up; }

float Camera::GetFarPlane() const  { return m_farPlane;  }
float Camera::GetNearPlane() const { return m_nearPlane; }

void Camera::SetFieldOfView(float fovDegrees)
{
    fovDegrees = std::clamp(fovDegrees, 1.0f, 179.0f);

    float aspectRatio = static_cast<float>(config.myConfig.aspectRatio);
    if (aspectRatio <= 0.0f) aspectRatio = 16.0f / 9.0f;

    m_fieldOfView    = glm::radians(fovDegrees);
    projectionMatrix = MakeMetalProjection(m_fieldOfView, aspectRatio, m_nearPlane, m_farPlane);
    config.myConfig.fov = fovDegrees;
}

void Camera::SetUpVector(const glm::vec3& newUp)
{
    float len = glm::length(newUp);
    if (len < 0.001f)
        up = glm::vec3(0.0f, 1.0f, 0.0f);
    else
        up = glm::normalize(newUp);
    UpdateViewMatrix();
}

void Camera::SetNearFarPlanes(float nearPlane, float farPlane)
{
    if (nearPlane <= 0.0f) nearPlane = 0.1f;
    if (farPlane <= nearPlane) farPlane = nearPlane + 1000.0f;

    float currentFov  = GetFieldOfView();
    float aspectRatio = static_cast<float>(config.myConfig.aspectRatio);
    if (aspectRatio <= 0.0f) aspectRatio = 16.0f / 9.0f;

    m_nearPlane      = nearPlane;
    m_farPlane       = farPlane;
    projectionMatrix = MakeMetalProjection(glm::radians(currentFov), aspectRatio, nearPlane, farPlane);
    config.myConfig.nearPlane = nearPlane;
    config.myConfig.farPlane  = farPlane;
}

void Camera::UpdateCameraMatrices()
{
    glm::vec3 diff = target - position;
    float dist     = glm::length(diff);
    if (dist < 0.001f)
    {
        target = position + forward;
    }

    viewMatrix = glm::lookAtLH(position, target, up);

    float currentFov  = config.myConfig.fov;
    float aspectRatio = static_cast<float>(config.myConfig.aspectRatio);
    float nearPlane   = config.myConfig.nearPlane;
    float farPlane    = config.myConfig.farPlane;

    if (currentFov  <= 0.0f || currentFov >= 180.0f) currentFov  = 45.0f;
    if (aspectRatio <= 0.0f)                          aspectRatio = 16.0f / 9.0f;
    if (nearPlane   <= 0.0f)                          nearPlane   = 0.1f;
    if (farPlane    <= nearPlane)                     farPlane    = nearPlane + 1000.0f;

    projectionMatrix = MakeMetalProjection(glm::radians(currentFov), aspectRatio, nearPlane, farPlane);

    forward = glm::normalize(target - position);
    UpdateYawPitchFromDirection(forward);
}

void Camera::SetNearFar(float nearPlane, float farPlane)
{
    if (nearPlane <= 0.0f) nearPlane = 0.1f;
    if (farPlane <= nearPlane) farPlane = nearPlane + 1000.0f;

    float aspect = static_cast<float>(config.myConfig.aspectRatio);
    if (aspect <= 0.0f) aspect = 16.0f / 9.0f;
    float fovDeg = static_cast<float>(config.myConfig.fov);
    if (fovDeg <= 0.0f || fovDeg >= 180.0f) fovDeg = 60.0f;
    float fovY   = 2.0f * atanf(FAST_TAN(fovDeg * 0.5f * glm::pi<float>() / 180.0f) / aspect);

    m_nearPlane      = nearPlane;
    m_farPlane       = farPlane;
    projectionMatrix = MakeMetalProjection(fovY, aspect, nearPlane, farPlane);
    config.myConfig.nearPlane = nearPlane;
    config.myConfig.farPlane  = farPlane;
}

glm::mat4 Camera::GetViewMatrix() const       { return viewMatrix; }
glm::mat4 Camera::GetProjectionMatrix() const { return projectionMatrix; }

void Camera::SetViewMatrix(const glm::mat4& matrix)       { viewMatrix       = matrix; }
void Camera::SetProjectionMatrix(const glm::mat4& matrix) { projectionMatrix = matrix; }

void Camera::SetupDefaultCamera(float windowWidth, float windowHeight)
{
    glm::vec3 eye    = glm::vec3(4.0f, 0.0f, -15.0f);
    glm::vec3 lookAt = glm::vec3(0.0f, 0.01f,  0.0f);
    glm::vec3 upVec  = glm::vec3(0.0f, 1.0f,   0.0f);

    // LH: camera sits at -Z and looks toward +Z (into the screen), matching DirectX convention
    SetViewMatrix(glm::lookAtLH(eye, lookAt, upVec));

    float fovX_deg = config.myConfig.fov;
    if (fovX_deg <= 0.0f || fovX_deg >= 180.0f) fovX_deg = 60.0f;
    float aspect   = (windowHeight > 0.0f) ? windowWidth / windowHeight : 16.0f / 9.0f;
    float fovX_rad = glm::radians(fovX_deg);
    float fovY_rad = 2.0f * atanf(tanf(fovX_rad / 2.0f) / aspect);

    float nearP = static_cast<float>(config.myConfig.nearPlane);
    float farP  = static_cast<float>(config.myConfig.farPlane);
    if (nearP <= 0.0f) nearP = 0.1f;
    if (farP <= nearP) farP  = nearP + 1000.0f;

    // MakeMetalProjection: LH handedness, depth range [0,1] (Metal NDC)
    SetProjectionMatrix(MakeMetalProjection(fovY_rad, aspect, nearP, farP));

    position = eye;
    target   = lookAt;
}

void Camera::UpdateViewMatrix()
{
    float cosPitch = FAST_COS(m_pitch);
    float sinPitch = FAST_SIN(m_pitch);
    float cosYaw   = FAST_COS(m_yaw);
    float sinYaw   = FAST_SIN(m_yaw);

    glm::vec3 fwd = glm::vec3(cosPitch * sinYaw, sinPitch, cosPitch * cosYaw);
    forward = fwd;
    target  = position + fwd;

    viewMatrix = glm::lookAtLH(position, target, up);
}

void Camera::UpdateProjectionMatrix()
{
    if (m_aspectRatio <= 0.0f || m_nearPlane <= 0.0f || m_nearPlane >= m_farPlane || m_fieldOfView <= 0.0f) {
        m_aspectRatio = (m_aspectRatio <= 0.0f) ? (16.0f / 9.0f) : m_aspectRatio;
        m_nearPlane   = (m_nearPlane <= 0.0f)   ? 0.1f           : m_nearPlane;
        m_farPlane    = (m_farPlane <= m_nearPlane) ? 1000.0f     : m_farPlane;
        m_fieldOfView = (m_fieldOfView <= 0.0f) ? glm::radians(45.0f) : m_fieldOfView;
    }

    projectionMatrix = MakeMetalProjection(m_fieldOfView, m_aspectRatio, m_nearPlane, m_farPlane);
}

void Camera::SetYawPitchFromForward()
{
    m_pitch = asinf(forward.y);
    m_yaw   = atan2f(forward.x, forward.z);
}

// === MOVE AROUND TARGET ===

void Camera::MoveAroundTarget(bool x, bool y, bool z, bool continuous)
{
    if (!x && !y && !z) return;
    if (m_isJumping) return;
    if (m_isRotatingAroundTarget) StopRotating();

    m_rotationStartPosition = position;
    m_rotationTarget        = target;

    glm::vec3 distVec    = position - target;
    m_rotationDistance   = glm::length(distVec);
    if (m_rotationDistance < 0.1f) m_rotationDistance = 5.0f;

    m_isRotatingAroundTarget = true;
    m_continuousRotation     = continuous;
    m_rotateAroundX          = x;
    m_rotateAroundY          = y;
    m_rotateAroundZ          = z;
    m_currentRotationX = m_currentRotationY = m_currentRotationZ = 0.0f;
    m_targetRotationX  = x ? 360.0f : 0.0f;
    m_targetRotationY  = y ? 360.0f : 0.0f;
    m_targetRotationZ  = z ? 360.0f : 0.0f;

    int   activeAxes      = (x ? 1 : 0) + (y ? 1 : 0) + (z ? 1 : 0);
    float speedMultiplier = (activeAxes > 1) ? 0.7f : 1.0f;
    float baseSpeed       = 60.0f;

    m_rotationSpeedX = x ? baseSpeed * speedMultiplier : 0.0f;
    m_rotationSpeedY = y ? baseSpeed * speedMultiplier : 0.0f;
    m_rotationSpeedZ = z ? baseSpeed * speedMultiplier : 0.0f;
}

void Camera::MoveAroundTarget(bool x, bool y, bool z, float rotationSpeed, bool continuous)
{
    if (rotationSpeed <= 0.0f) rotationSpeed = 60.0f;
    if (!x && !y && !z) return;
    if (m_isJumping) return;
    if (m_isRotatingAroundTarget) StopRotating();

    m_rotationStartPosition = position;
    m_rotationTarget        = target;

    glm::vec3 distVec    = position - target;
    m_rotationDistance   = glm::length(distVec);
    if (m_rotationDistance < 0.1f) m_rotationDistance = 5.0f;

    m_isRotatingAroundTarget = true;
    m_continuousRotation     = continuous;
    m_rotateAroundX          = x;
    m_rotateAroundY          = y;
    m_rotateAroundZ          = z;
    m_currentRotationX = m_currentRotationY = m_currentRotationZ = 0.0f;
    m_targetRotationX  = x ? 360.0f : 0.0f;
    m_targetRotationY  = y ? 360.0f : 0.0f;
    m_targetRotationZ  = z ? 360.0f : 0.0f;
    m_rotationSpeedX   = x ? rotationSpeed : 0.0f;
    m_rotationSpeedY   = y ? rotationSpeed : 0.0f;
    m_rotationSpeedZ   = z ? rotationSpeed : 0.0f;
}

void Camera::StopRotating()
{
    if (!m_isRotatingAroundTarget) return;

    m_isRotatingAroundTarget = false;
    m_continuousRotation     = false;
    m_rotateAroundX          = false;
    m_rotateAroundY          = false;
    m_rotateAroundZ          = false;
    m_rotationSpeedX = m_rotationSpeedY = m_rotationSpeedZ = 0.0f;
    m_currentRotationX = m_currentRotationY = m_currentRotationZ = 0.0f;
    m_targetRotationX  = m_targetRotationY  = m_targetRotationZ  = 0.0f;
    UpdateViewMatrix();
}

bool Camera::IsRotatingAroundTarget() const { return m_isRotatingAroundTarget; }

float Camera::GetRotationProgress() const
{
    if (!m_isRotatingAroundTarget) return 0.0f;

    float totalProgress = 0.0f;
    int   activeAxes    = 0;

    if (m_rotateAroundX && m_targetRotationX > 0.0f) { totalProgress += (m_currentRotationX / m_targetRotationX); activeAxes++; }
    if (m_rotateAroundY && m_targetRotationY > 0.0f) { totalProgress += (m_currentRotationY / m_targetRotationY); activeAxes++; }
    if (m_rotateAroundZ && m_targetRotationZ > 0.0f) { totalProgress += (m_currentRotationZ / m_targetRotationZ); activeAxes++; }

    if (activeAxes > 0) totalProgress /= activeAxes;
    return std::clamp(totalProgress, 0.0f, 1.0f);
}

glm::vec3 Camera::CalculateRotationPosition(float angleX, float angleY, float angleZ) const
{
    glm::vec3 relPos = glm::normalize(m_rotationStartPosition - m_rotationTarget) * m_rotationDistance;

    float radX = glm::radians(angleX);
    float radY = glm::radians(angleY);
    float radZ = glm::radians(angleZ);

    glm::mat4 rotX   = glm::rotate(glm::mat4(1.0f), radX, glm::vec3(1.0f, 0.0f, 0.0f));
    glm::mat4 rotY   = glm::rotate(glm::mat4(1.0f), radY, glm::vec3(0.0f, 1.0f, 0.0f));
    glm::mat4 rotZ   = glm::rotate(glm::mat4(1.0f), radZ, glm::vec3(0.0f, 0.0f, 1.0f));
    glm::mat4 combined = rotZ * rotY * rotX;

    glm::vec3 rotated = glm::vec3(combined * glm::vec4(relPos, 0.0f));
    return m_rotationTarget + rotated;
}

void Camera::UpdateContinuousRotation()
{
    if (!m_isRotatingAroundTarget) return;

    float deltaTime      = 1.0f / 60.0f;
    bool  rotationComplete = true;

    auto updateAxis = [&](bool active, float& current, float speed, float targetAngle) {
        if (!active) return;
        current += speed * deltaTime;
        if (!m_continuousRotation && current >= targetAngle)
            current = targetAngle;
        else if (m_continuousRotation) {
            if (current >= 360.0f) current -= 360.0f;
            rotationComplete = false;
        } else {
            rotationComplete = false;
        }
    };

    updateAxis(m_rotateAroundX, m_currentRotationX, m_rotationSpeedX, m_targetRotationX);
    updateAxis(m_rotateAroundY, m_currentRotationY, m_rotationSpeedY, m_targetRotationY);
    updateAxis(m_rotateAroundZ, m_currentRotationZ, m_rotationSpeedZ, m_targetRotationZ);

    position = CalculateRotationPosition(m_currentRotationX, m_currentRotationY, m_currentRotationZ);

    viewMatrix = glm::lookAtLH(position, m_rotationTarget, up);

    glm::vec3 focusDir = glm::normalize(m_rotationTarget - position);
    forward = focusDir;
    m_yaw   = FAST_ATAN2(focusDir.x, focusDir.z);
    float fwdLen = FAST_SQRT(focusDir.x * focusDir.x + focusDir.z * focusDir.z);
    m_pitch = FAST_ATAN2(focusDir.y, fwdLen);

    if (!m_continuousRotation && rotationComplete)
        StopRotating();
}

void Camera::PauseRotation()
{
    if (!m_isRotatingAroundTarget) return;
    static float pausedSpeedX = 0.0f, pausedSpeedY = 0.0f, pausedSpeedZ = 0.0f;
    pausedSpeedX = m_rotationSpeedX;
    pausedSpeedY = m_rotationSpeedY;
    pausedSpeedZ = m_rotationSpeedZ;
    m_rotationSpeedX = m_rotationSpeedY = m_rotationSpeedZ = 0.0f;
}

void Camera::ResumeRotation()
{
    if (!m_isRotatingAroundTarget) return;
    static float pausedSpeedX = 60.0f, pausedSpeedY = 60.0f, pausedSpeedZ = 60.0f;
    m_rotationSpeedX = m_rotateAroundX ? pausedSpeedX : 0.0f;
    m_rotationSpeedY = m_rotateAroundY ? pausedSpeedY : 0.0f;
    m_rotationSpeedZ = m_rotateAroundZ ? pausedSpeedZ : 0.0f;
}

void Camera::SetRotationSpeed(float degreesPerSecond)
{
    if (degreesPerSecond < 0.0f) degreesPerSecond = 0.0f;
    if (!m_isRotatingAroundTarget) return;
    if (m_rotateAroundX) m_rotationSpeedX = degreesPerSecond;
    if (m_rotateAroundY) m_rotationSpeedY = degreesPerSecond;
    if (m_rotateAroundZ) m_rotationSpeedZ = degreesPerSecond;
}

glm::vec3 Camera::GetCurrentRotationAngles() const { return glm::vec3(m_currentRotationX, m_currentRotationY, m_currentRotationZ); }
glm::vec3 Camera::GetRotationSpeeds()        const { return glm::vec3(m_rotationSpeedX,   m_rotationSpeedY,   m_rotationSpeedZ);   }

bool Camera::IsRotationPaused() const
{
    return m_isRotatingAroundTarget &&
           (m_rotationSpeedX == 0.0f && m_rotationSpeedY == 0.0f && m_rotationSpeedZ == 0.0f) &&
           (m_rotateAroundX || m_rotateAroundY || m_rotateAroundZ);
}

float Camera::GetEstimatedTimeToComplete() const
{
    if (!m_isRotatingAroundTarget || m_continuousRotation) return -1.0f;

    float maxTime = 0.0f;
    if (m_rotateAroundX && m_rotationSpeedX > 0.0f) maxTime = std::max(maxTime, (m_targetRotationX - m_currentRotationX) / m_rotationSpeedX);
    if (m_rotateAroundY && m_rotationSpeedY > 0.0f) maxTime = std::max(maxTime, (m_targetRotationY - m_currentRotationY) / m_rotationSpeedY);
    if (m_rotateAroundZ && m_rotationSpeedZ > 0.0f) maxTime = std::max(maxTime, (m_targetRotationZ - m_currentRotationZ) / m_rotationSpeedZ);
    return maxTime;
}

void Camera::UpdateResolution(uint32_t newWidth, uint32_t newHeight, float newAspectRatio)
{
    m_screenWidth  = static_cast<float>(newWidth);
    m_screenHeight = static_cast<float>(newHeight);
    m_aspectRatio  = newAspectRatio;

    if (m_aspectRatio <= 0.1f || m_aspectRatio >= 10.0f) m_aspectRatio = 16.0f / 9.0f;
    if (m_nearPlane <= 0.0f || m_nearPlane >= m_farPlane) { m_nearPlane = 0.1f; m_farPlane = 1000.0f; }
    if (m_fieldOfView <= 0.0f || m_fieldOfView >= glm::pi<float>()) m_fieldOfView = glm::radians(45.0f);

    UpdateProjectionMatrix();
    UpdateViewMatrix();
}

// === DIRECTION VECTOR FUNCTIONS ===

void Camera::UpdateDirectionVectors(const glm::vec3& forwardVec, const glm::vec3& rightVec, const glm::vec3& upVec)
{
    try {
        float fwdLen   = glm::length(forwardVec);
        float rightLen = glm::length(rightVec);
        float upLen    = glm::length(upVec);

        if (fwdLen < 0.001f || rightLen < 0.001f || upLen < 0.001f) {
            forward = glm::vec3(0.0f, 0.0f, 1.0f);
            up      = glm::vec3(0.0f, 1.0f, 0.0f);
            target  = position + forward;
        } else {
            forward = glm::normalize(forwardVec);
            up      = glm::normalize(upVec);
            target  = position + forward;
            UpdateYawPitchFromDirection(forward);
        }
        UpdateViewMatrix();
    }
    catch (const std::exception& e) {
        forward = glm::vec3(0.0f, 0.0f, 1.0f);
        up      = glm::vec3(0.0f, 1.0f, 0.0f);
        target  = position + forward;
        UpdateViewMatrix();
        exceptionHandler.LogException(e, "Camera::UpdateDirectionVectors");
    }
    catch (...) {
        forward = glm::vec3(0.0f, 0.0f, 1.0f);
        up      = glm::vec3(0.0f, 1.0f, 0.0f);
        target  = position + forward;
        UpdateViewMatrix();
        exceptionHandler.LogCustomException("Unknown exception in Camera::UpdateDirectionVectors", "Camera direction update");
    }
}

void Camera::CalculateDirectionVectors(float yaw, float pitch, glm::vec3& outForward, glm::vec3& outRight, glm::vec3& outUp) const
{
    try {
        const float two_pi  = glm::two_pi<float>();
        const float maxPitch = glm::half_pi<float>() - 0.01f;

        while (yaw >  two_pi) yaw -= two_pi;
        while (yaw < -two_pi) yaw += two_pi;
        pitch = std::clamp(pitch, -maxPitch, maxPitch);

        float cosPitch = FAST_COS(pitch);
        float sinPitch = FAST_SIN(pitch);
        float cosYaw   = FAST_COS(yaw);
        float sinYaw   = FAST_SIN(yaw);

        outForward = glm::normalize(glm::vec3(cosPitch * sinYaw, sinPitch, cosPitch * cosYaw));
        outRight   = glm::normalize(glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), outForward));
        outUp      = glm::normalize(glm::cross(outForward, outRight));
    }
    catch (const std::exception& e) {
        outForward = glm::vec3(0.0f, 0.0f, 1.0f);
        outRight   = glm::vec3(1.0f, 0.0f, 0.0f);
        outUp      = glm::vec3(0.0f, 1.0f, 0.0f);
        exceptionHandler.LogException(e, "Camera::CalculateDirectionVectors");
    }
    catch (...) {
        outForward = glm::vec3(0.0f, 0.0f, 1.0f);
        outRight   = glm::vec3(1.0f, 0.0f, 0.0f);
        outUp      = glm::vec3(0.0f, 1.0f, 0.0f);
        exceptionHandler.LogCustomException("Unknown exception in Camera::CalculateDirectionVectors", "Camera direction calculation");
    }
}

void Camera::UpdateCameraDirectionFromAngles(float yaw, float pitch)
{
    try {
        glm::vec3 fwdVec, rightVec, upVec;
        CalculateDirectionVectors(yaw, pitch, fwdVec, rightVec, upVec);
        UpdateDirectionVectors(fwdVec, rightVec, upVec);
        m_yaw   = yaw;
        m_pitch = pitch;
        UpdateViewMatrix();
    }
    catch (const std::exception& e) {
        exceptionHandler.LogException(e, "Camera::UpdateCameraDirectionFromAngles");
    }
}

void Camera::CalculateDirectionVectorsFromMouseDelta(float mouseDeltaX, float mouseDeltaY, float sensitivity,
    glm::vec3& outForward, glm::vec3& outRight, glm::vec3& outUp)
{
    try {
        const float two_pi   = glm::two_pi<float>();
        const float maxPitch = glm::half_pi<float>() - 0.01f;

        // Screen Y grows downward, but pitch grows upward (forward.y = sin(pitch)),
        // so the vertical delta must be SUBTRACTED: mouse up = look up, mouse down = look down.
        float newYaw   = m_yaw   + (mouseDeltaX * sensitivity);
        float newPitch = m_pitch - (mouseDeltaY * sensitivity);

        newPitch = std::clamp(newPitch, -maxPitch, maxPitch);
        while (newYaw >  two_pi) newYaw -= two_pi;
        while (newYaw < -two_pi) newYaw += two_pi;

        float cosPitch = FAST_COS(newPitch);
        float sinPitch = FAST_SIN(newPitch);
        float cosYaw   = FAST_COS(newYaw);
        float sinYaw   = FAST_SIN(newYaw);

        outForward = glm::normalize(glm::vec3(cosPitch * sinYaw, sinPitch, cosPitch * cosYaw));
        outRight   = glm::normalize(glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), outForward));
        outUp      = glm::normalize(glm::cross(outForward, outRight));

        m_yaw   = newYaw;
        m_pitch = newPitch;
    }
    catch (const std::exception& e) {
        outForward = glm::vec3(0.0f, 0.0f, 1.0f);
        outRight   = glm::vec3(1.0f, 0.0f, 0.0f);
        outUp      = glm::vec3(0.0f, 1.0f, 0.0f);
        exceptionHandler.LogException(e, "Camera::CalculateDirectionVectorsFromMouseDelta");
    }
    catch (...) {
        outForward = glm::vec3(0.0f, 0.0f, 1.0f);
        outRight   = glm::vec3(1.0f, 0.0f, 0.0f);
        outUp      = glm::vec3(0.0f, 1.0f, 0.0f);
        exceptionHandler.LogCustomException("Unknown exception in Camera::CalculateDirectionVectorsFromMouseDelta", "Mouse delta direction calculation");
    }
}

void Camera::UpdateCameraFromMouseMovement(float mouseDeltaX, float mouseDeltaY, float sensitivity)
{
    try {
        glm::vec3 fwdVec, rightVec, upVec;
        CalculateDirectionVectorsFromMouseDelta(mouseDeltaX, mouseDeltaY, sensitivity, fwdVec, rightVec, upVec);
        UpdateDirectionVectors(fwdVec, rightVec, upVec);
    }
    catch (const std::exception& e) {
        exceptionHandler.LogException(e, "Camera::UpdateCameraFromMouseMovement");
    }
}

// ============================================================================
// Text cache + CPU overlay rasteriser
//
// The overlay is a CPU RGBA8 buffer (m_overlayCpu) uploaded to the
// m_overlayTexture each frame it is dirty, then composited fullscreen
// after the 3D pass.  2D primitives rasterise into it here; text is
// rasterised per-platform (CoreText) and cached like OpenGL's
// AcquireTextTexture (256 entries, 120-frame staleness, evict every 60
// frames).  Blit quads (textures, text) go through the GPU 2D queue
// instead — see EnqueueMetalBlit / ReplayQueued2DBlits.
// ============================================================================

bool MetalRenderer::OverlayClipPoint(int x, int y) const
{
    if (x < 0 || y < 0 || x >= static_cast<int>(m_overlayWidth) || y >= static_cast<int>(m_overlayHeight))
        return false;
    for (const ClipRect& c : m_clipStack)
    {
        if (!c.active) continue;
        if (x < static_cast<int>(c.x) || y < static_cast<int>(c.y) ||
            x >= static_cast<int>(c.x + c.w) || y >= static_cast<int>(c.y + c.h))
            return false;
    }
    return true;
}

void MetalRenderer::OverlayBlendPixel(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    if (a == 0 || !OverlayClipPoint(x, y)) return;
    const size_t idx = (static_cast<size_t>(y) * m_overlayWidth + static_cast<size_t>(x)) * 4;
    if (idx + 3 >= m_overlayCpu.size()) return;
    uint8_t* dst = m_overlayCpu.data() + idx;
    if (a == 255)
    {
        dst[0] = r; dst[1] = g; dst[2] = b; dst[3] = 255;
    }
    else
    {
        // src-over, straight alpha, per channel (dst alpha stays opaque:
        // the overlay texture is composited as an opaque fullscreen quad
        // whose own alpha channel carries the coverage).
        const uint32_t sa = a;
        const uint32_t da = 255 - sa;
        dst[0] = static_cast<uint8_t>((r * sa + dst[0] * da) / 255);
        dst[1] = static_cast<uint8_t>((g * sa + dst[1] * da) / 255);
        dst[2] = static_cast<uint8_t>((b * sa + dst[2] * da) / 255);
        dst[3] = 255;
    }
    m_overlayDirty = true;
}

void MetalRenderer::OverlayFillRect(int x, int y, int w, int h, const MyColor& color)
{
    if (w <= 0 || h <= 0 || m_overlayCpu.empty()) return;
    const int x0 = std::max(x, 0);
    const int y0 = std::max(y, 0);
    const int x1 = std::min(x + w, static_cast<int>(m_overlayWidth));
    const int y1 = std::min(y + h, static_cast<int>(m_overlayHeight));
    for (int py = y0; py < y1; ++py)
        for (int px = x0; px < x1; ++px)
            OverlayBlendPixel(px, py, color.r, color.g, color.b, color.a);
}

void MetalRenderer::OverlayDrawCircle(int cx, int cy, int radius, const MyColor& color, bool filled)
{
    if (radius <= 0 || m_overlayCpu.empty()) return;
    const int r2 = radius * radius;
    const int x0 = std::max(cx - radius, 0);
    const int y0 = std::max(cy - radius, 0);
    const int x1 = std::min(cx + radius, static_cast<int>(m_overlayWidth) - 1);
    const int y1 = std::min(cy + radius, static_cast<int>(m_overlayHeight) - 1);
    for (int py = y0; py <= y1; ++py)
    {
        for (int px = x0; px <= x1; ++px)
        {
            const int dx = px - cx;
            const int dy = py - cy;
            const int d2 = dx * dx + dy * dy;
            if (filled)
            {
                if (d2 <= r2) OverlayBlendPixel(px, py, color.r, color.g, color.b, color.a);
            }
            else
            {
                // 1 px ring: inside the circle but outside radius-1.
                const int inner = (radius - 1) * (radius - 1);
                if (d2 <= r2 && d2 >= inner) OverlayBlendPixel(px, py, color.r, color.g, color.b, color.a);
            }
        }
    }
}

MetalTexture MetalRenderer::AcquireTextTexture(const std::wstring& text, const std::wstring& fontName,
                                               float fontSize, bool bold,
                                               uint32_t& outWidth, uint32_t& outHeight)
{
    outWidth = 0; outHeight = 0;
    if (text.empty() || fontSize <= 0.0f) return MetalTexture{};

    // Cache lookup (linear scan — 256 entries max, text draws are rare
    // per frame; the GUI reuses the same strings every frame).
    for (MetalTextCacheEntry& e : m_textCache)
    {
        if (e.text == text && e.fontName == fontName && e.fontSize == fontSize && e.bold == bold)
        {
            e.lastUsedFrame = m_frameCounter;
            outWidth = e.texture.width;
            outHeight = e.texture.height;
            return e.texture;
        }
    }

    // Evict stale entries every 60 frames (120-frame staleness), then
    // rasterise through the per-platform CoreText backend.
    if ((m_frameCounter % kMetalTextCacheEvictEveryFrames) == 0)
        EvictStaleTextCache(m_frameCounter);

    std::vector<uint8_t> rgba;
    uint32_t w = 0, h = 0;
    if (!RasterizeTextPlatform(text, fontName, fontSize, bold, rgba, w, h) || rgba.empty() || w == 0 || h == 0)
        return MetalTexture{};

    MetalTexture tex = CreateTextureFromRGBA(rgba.data(), w, h);
    if (!tex.isValid) return MetalTexture{};

    // Cap: evict the least-recently-used entry when full.
    if (m_textCache.size() >= static_cast<size_t>(kMetalTextCacheMaxEntries))
    {
        size_t lru = 0;
        for (size_t i = 1; i < m_textCache.size(); ++i)
            if (m_textCache[i].lastUsedFrame < m_textCache[lru].lastUsedFrame) lru = i;
        DestroyMetalTexture(m_textCache[lru].texture);
        m_textCache.erase(m_textCache.begin() + static_cast<std::ptrdiff_t>(lru));
    }

    MetalTextCacheEntry entry;
    entry.text = text;
    entry.fontName = fontName;
    entry.fontSize = fontSize;
    entry.bold = bold;
    entry.texture = tex;
    entry.lastUsedFrame = m_frameCounter;
    m_textCache.push_back(entry);
    outWidth = w; outHeight = h;
    return tex;
}

void MetalRenderer::EvictStaleTextCache(uint32_t currentFrame)
{
    m_textCache.erase(
        std::remove_if(m_textCache.begin(), m_textCache.end(),
            [&](MetalTextCacheEntry& e)
            {
                if (currentFrame - e.lastUsedFrame > kMetalTextCacheStaleFrames)
                {
                    DestroyMetalTexture(e.texture);
                    return true;
                }
                return false;
            }),
        m_textCache.end());
}

void MetalRenderer::FlushTextCache()
{
    for (MetalTextCacheEntry& e : m_textCache)
        DestroyMetalTexture(e.texture);
    m_textCache.clear();
}

// ---- Render Angle (see RenderAngle.h) -------------------------------------------------------------------------
// macOS path (iOS always latches 0).  The drawable keeps the physical size; the canvas, depth, MSAA, overlays,
// camera and iOrigWidth / iOrigHeight use the canvas size (portrait at 90 / 270).  Metal's framebuffer origin is
// top-left, so the D3D table in RenderAngle.h applies unchanged.

// Physical drawable size -> canvas size for everything the frame draws.  Identity at angle 0.
void MetalRenderer::ApplyRenderAngleSize(uint32_t physW, uint32_t physH)
{
    m_anglePhysW = physW;
    m_anglePhysH = physH;
    RenderAngle::SetPresentSize(static_cast<int>(physW), static_cast<int>(physH));     // for the pointer mapping (macOS)
    uint32_t cw = physW, ch = physH;
    if (m_angle != 0)
        RenderAngle::CanvasSize<uint32_t>(physW, physH, cw, ch);
    m_renderTargetWidth  = cw;
    m_renderTargetHeight = ch;
    iOrigWidth  = static_cast<int>(cw);
    iOrigHeight = static_cast<int>(ch);
}

// Canvas texture at m_renderTargetWidth x m_renderTargetHeight (+ the rotate pipeline, built once).  Returns false
// only when the angle had to be dropped; the caller then rebuilds at the physical size.
bool MetalRenderer::CreateRenderAngleResources()
{
    if (m_angle == 0) return true;
    MTL::Device* device = static_cast<MTL::Device*>(m_device);
    if (!device) return true;

    if (!m_anglePipeline)
    {
        const std::string src =
            "#include <metal_stdlib>\n"
            "using namespace metal;\n"
            "#define ANGLE " + std::to_string(m_angle & 3) + "\n"
            "struct AngleVOut { float4 pos [[position]]; };\n"
            "vertex AngleVOut angleVS(uint vid [[vertex_id]])\n"
            "{\n"
            "    float2 uv = float2(float((vid << 1) & 2), float(vid & 2));\n"
            "    AngleVOut o; o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0); return o;\n"
            "}\n"
            // rect = the picture rectangle in window pixels (x, y, w, h); w <= 0 = the unscaled exact copy
            "fragment float4 angleFS(AngleVOut in [[stage_in]], texture2d<float> canvas [[texture(0)]], constant float4& rect [[buffer(0)]])\n"
            "{\n"
            "    int cw = int(canvas.get_width()), ch = int(canvas.get_height());\n"
            "    if (rect.z > 0.0)\n"                                           // BASE RESOLUTION: letterboxed bilinear scale (4 reads)
            "    {\n"
            "        float2 uv = (in.pos.xy - rect.xy) / rect.zw;\n"
            "        if (uv.x < 0.0 || uv.y < 0.0 || uv.x >= 1.0 || uv.y >= 1.0) return float4(0.0, 0.0, 0.0, 1.0);\n"
            "#if ANGLE == 1\n"
            "        float2 st = float2(uv.y, 1.0 - uv.x);\n"
            "#elif ANGLE == 2\n"
            "        float2 st = float2(1.0 - uv.x, 1.0 - uv.y);\n"
            "#elif ANGLE == 3\n"
            "        float2 st = float2(1.0 - uv.y, uv.x);\n"
            "#else\n"
            "        float2 st = uv;\n"
            "#endif\n"
            "        float2 q = st * float2(float(cw), float(ch)) - 0.5;\n"
            "        int2 q0 = int2(floor(q)); float2 f = q - float2(q0);\n"
            "        int2 mx = int2(cw - 1, ch - 1);\n"
            "        int2 a = clamp(q0, int2(0), mx), b = clamp(q0 + 1, int2(0), mx);\n"
            "        float4 c00 = canvas.read(uint2(a.x, a.y)), c10 = canvas.read(uint2(b.x, a.y));\n"
            "        float4 c01 = canvas.read(uint2(a.x, b.y)), c11 = canvas.read(uint2(b.x, b.y));\n"
            "        return mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y);\n"
            "    }\n"
            "    int2 p = int2(in.pos.xy);\n"                                    // exact 1:1 copy, rotated by ANGLE (0 = plain copy)
            "#if ANGLE == 1\n"
            "    int2 c = int2(p.y, ch - 1 - p.x);\n"                            // 90 CW : canvas top -> window right
            "#elif ANGLE == 2\n"
            "    int2 c = int2(cw - 1 - p.x, ch - 1 - p.y);\n"
            "#elif ANGLE == 3\n"
            "    int2 c = int2(cw - 1 - p.y, p.x);\n"                            // 270 CW: canvas top -> window left
            "#else\n"
            "    int2 c = p;\n"
            "#endif\n"
            "    return canvas.read(uint2(c));\n"
            "}\n";
        NS::Error* error = nullptr;
        MTL::Library* lib = device->newLibrary(NS::String::string(src.c_str(), NS::UTF8StringEncoding), nullptr, &error);
        MTL::Function* vs = lib ? lib->newFunction(NS::String::string("angleVS", NS::UTF8StringEncoding)) : nullptr;
        MTL::Function* fs = lib ? lib->newFunction(NS::String::string("angleFS", NS::UTF8StringEncoding)) : nullptr;
        if (vs && fs)
        {
            MTL::RenderPipelineDescriptor* pd = MTL::RenderPipelineDescriptor::alloc()->init();
            pd->setVertexFunction(vs);
            pd->setFragmentFunction(fs);
            pd->colorAttachments()->object(0)->setPixelFormat(MTL::PixelFormatBGRA8Unorm);   // the layer's format
            pd->setSampleCount(1);
            m_anglePipeline = device->newRenderPipelineState(pd, &error);
            pd->release();
        }
        if (vs)  vs->release();
        if (fs)  fs->release();
        if (lib) lib->release();
    }

    if (m_angleCanvas) { static_cast<MTL::Texture*>(m_angleCanvas)->release(); m_angleCanvas = nullptr; }
    if (m_anglePipeline)
    {
        MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(
            MTL::PixelFormatBGRA8Unorm, m_renderTargetWidth, m_renderTargetHeight, false);
        desc->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
        desc->setStorageMode(MTL::StorageModePrivate);
        m_angleCanvas = device->newTexture(desc);
        desc->release();
    }
    if (m_anglePipeline && m_angleCanvas) return true;

    debug.logLevelMessage(LogLevel::LOG_ERROR, L"[MetalRenderer] Render Angle resources unavailable - rendering unrotated.");
    ReleaseRenderAngleResources();
    m_angle = RenderAngle::Disable();                                           // no canvas: angle AND base resolution off for this run
    ApplyRenderAngleSize(m_anglePhysW, m_anglePhysH);                           // back to the physical size
    return false;
}

// Rotated copy of the finished canvas into the drawable, in its own encoder on the frame's command buffer (after the
// main encoder, before presentDrawable / the recorder read-back).
void MetalRenderer::EncodeRenderAngle(void* commandBuffer, void* drawableTexture)
{
    if (m_angle == 0 || !m_angleCanvas || !m_anglePipeline || !commandBuffer || !drawableTexture) return;
    MTL::CommandBuffer* cmd = static_cast<MTL::CommandBuffer*>(commandBuffer);
    MTL::RenderPassDescriptor* rpd = MTL::RenderPassDescriptor::renderPassDescriptor();      // autoreleased (frame pool)
    MTL::RenderPassColorAttachmentDescriptor* ca = rpd->colorAttachments()->object(0);
    ca->setTexture(static_cast<MTL::Texture*>(drawableTexture));
    ca->setLoadAction(MTL::LoadActionDontCare);                                 // every pixel is written
    ca->setStoreAction(MTL::StoreActionStore);
    MTL::RenderCommandEncoder* enc = cmd->renderCommandEncoder(rpd);
    if (!enc) return;
    enc->setRenderPipelineState(static_cast<MTL::RenderPipelineState*>(m_anglePipeline));
    enc->setFragmentTexture(static_cast<MTL::Texture*>(m_angleCanvas), 0);
    {   // base resolution: the letterboxed picture rectangle in drawable pixels (w = 0: the unscaled exact copy).  Same maths as RenderAngle::GetLayout.
        const RenderAngle::Layout lay = RenderAngle::GetLayout(static_cast<int>(m_anglePhysW), static_cast<int>(m_anglePhysH), m_angle);
        const float rect[4] = { static_cast<float>(lay.rectX), static_cast<float>(lay.rectY), lay.scaled ? static_cast<float>(lay.rectW) : 0.0f, static_cast<float>(lay.rectH) };
        enc->setFragmentBytes(rect, sizeof(rect), 0);
    }
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    enc->endEncoding();
}

// LIVE Render Angle change (Video tab preview; Close restores the old angle).  Top of a frame, before the drawable is taken.  The rotate
// pipeline has the angle compiled in, so it is released with the canvas; the size-dependent targets are then rebuilt for the new angle from the
// physical drawable size (ApplyRenderAngleSize), exactly as Resize does.
void MetalRenderer::ApplyRenderAngleChange()
{
    if (m_anglePhysW == 0 || m_anglePhysH == 0) return;
    WaitForGPUToFinish();
    m_angle = RenderAngle::Mode();                                              // angle + base-resolution bit
    ReleaseRenderAngleResources();
    ApplyRenderAngleSize(m_anglePhysW, m_anglePhysH);
    CreateDepthResources();                                                     // depth + MSAA + canvas (CreateRenderAngleResources)
    CreateOverlayResources(m_renderTargetWidth, m_renderTargetHeight);
    myCamera.UpdateResolution(m_renderTargetWidth, m_renderTargetHeight,
        (m_renderTargetHeight > 0) ? static_cast<float>(m_renderTargetWidth) / static_cast<float>(m_renderTargetHeight) : (16.0f / 9.0f));
}

void MetalRenderer::ReleaseRenderAngleResources()
{
    if (m_angleCanvas)   { static_cast<MTL::Texture*>(m_angleCanvas)->release();                m_angleCanvas   = nullptr; }
    if (m_anglePipeline) { static_cast<MTL::RenderPipelineState*>(m_anglePipeline)->release(); m_anglePipeline = nullptr; }
}

#pragma warning(pop)

#endif // __USE_METAL__
