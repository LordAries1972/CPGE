// -------------------------------------------------------------------------------------------------------------
// Notes Last Modified: 07-03-2025
//
// This is the implementation of the DX11Renderer class, which is a concrete implementation of the Renderer.
// It uses DirectX 11 for rendering 3D graphics and Direct2D/DirectWrite for 2D graphics and text rendering.
// The class is responsible for initializing the rendering pipeline, loading shaders, and rendering 3D/2D objects.
// 
// The DX11Renderer class is designed to be used in a multithreaded environment, where the rendering is done.
// in a separate thread to avoid blocking the main thread. The class provides methods for rendering 2D and 3D
// objects, as well as text rendering and texture loading.
// 
// ============
// PLEASE NOTE:
// ============
// This implementation is to maintain support for the older video cards and for Win10 OS systems.  For newer systems,
// Please refer to the DX12Renderer or respective class implementations such as VulKAN and OpenGL2/3.
// -------------------------------------------------------------------------------------------------------------
#pragma once

//-----------------------------------------------
// DX11Renderer.h - DirectX 11 Renderer Interface
//-----------------------------------------------
#include "Includes.h"
#include "Renderer.h"                                                           // We must include the abstract base class here!!!!

#if defined(__USE_DIRECTX_11__)
#include "DXCamera.h"
#include "Vectors.h"
#include "Color.h"
#include "Models.h"
#include "Lights.h"                                                             // ShadowFrameData / ShadowBufferData
//#include "SceneManager.h"
#include "ThreadManager.h"
#include "ConstantBuffer.h"

#include <dxgi1_2.h>

#ifndef RENDERER_NAME_DEFINED
#define RENDERER_NAME_DEFINED
const std::string RENDERER_NAME = "DX11Renderer";
#endif

// Forward declarations
class Debug;
class SystemUtils;
class GUIManager;
class FXManager;
class Camera;
class Model;

using namespace DirectX;

#define DDS_MAGIC 0x20534444  // "DDS "

typedef struct {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwHeight;
    DWORD dwWidth;
    DWORD dwPitchOrLinearSize;
    DWORD dwDepth;                                                              // Only if DDS_HEADER_FLAGS_VOLUME is set in dwFlags.
    DWORD dwMipMapCount;
    DWORD dwReserved1[11];

    struct {
        DWORD dwSize;
        DWORD dwFlags;
        DWORD dwFourCC;
        DWORD dwRGBBitCount;
        DWORD dwRBitMask;
        DWORD dwGBitMask;
        DWORD dwBBitMask;
        DWORD dwABitMask;
    } ddspf; // Pixel format structure

    DWORD dwCaps;
    DWORD dwCaps2;
    DWORD dwCaps3;
    DWORD dwCaps4;
    DWORD dwReserved2;
} DDS_HEADER;

// AvailModes / AvailScreenModes moved to Renderer.h (shared by all renderer backends).

// DELTA TIME SMOOTHING IMPLEMENTATION - Add this to DX11Renderer.h private section
class DeltaTimeSmoothing
{
    private:
        static constexpr int HISTORY_SIZE = 8;                                          // Number of previous deltas to track
        static constexpr float MAX_DELTA_VARIANCE = 0.004f;                             // Maximum allowed variance (4ms)
        float deltaHistory[HISTORY_SIZE];                                               // Circular buffer for delta history
        int historyIndex;                                                               // Current position in circular buffer
        float smoothedDelta;                                                            // Current smoothed delta value
        float frameTargetTime;                                                          // Target frame time based on refresh rate
        float accumulatedError;                                                         // Accumulated timing error for correction
        bool isInitialized;                                                             // Whether smoothing is initialized

    public:
        DeltaTimeSmoothing() : historyIndex(0), smoothedDelta(0.0f), frameTargetTime(1.0f / 60.0f),
            accumulatedError(0.0f), isInitialized(false)
        {
            
            // Initialize delta history with target frame time
            for (int i = 0; i < HISTORY_SIZE; ++i)
            {
                deltaHistory[i] = frameTargetTime;
            }

        #if defined(_DEBUG_RENDERER_)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[DX11Renderer] Delta time smoothing initialized");
        #endif
        }

        // Process raw delta time and return smoothed value
        float ProcessDelta(float rawDelta, float refreshRate)
        {
            // Update target frame time based on actual refresh rate
            frameTargetTime = 1.0f / refreshRate;

            // Clamp extreme delta values to prevent animation jumps
            float clampedDelta = std::clamp(rawDelta, frameTargetTime * 0.5f, frameTargetTime * 2.0f);

            // Add to history
            deltaHistory[historyIndex] = clampedDelta;
            historyIndex = (historyIndex + 1) % HISTORY_SIZE;

            if (!isInitialized)
            {
                // For first few frames, just use the clamped delta
                if (historyIndex >= HISTORY_SIZE - 1)
                {
                    isInitialized = true;
                }
                smoothedDelta = clampedDelta;
                return smoothedDelta;
            }

            // Calculate weighted average with emphasis on recent frames
            float weightedSum = 0.0f;
            float totalWeight = 0.0f;

            for (int i = 0; i < HISTORY_SIZE; ++i)
            {
                // More weight for recent frames
                float weight = static_cast<float>(i + 1) / static_cast<float>(HISTORY_SIZE);
                int index = (historyIndex - 1 - i + HISTORY_SIZE) % HISTORY_SIZE;
                weightedSum += deltaHistory[index] * weight;
                totalWeight += weight;
            }

            float averageDelta = weightedSum / totalWeight;

            // Apply frame target correction to minimize drift
            float targetDifference = frameTargetTime - averageDelta;
            accumulatedError += targetDifference * 0.1f;                    // Gradual error correction

            // Apply correction but limit its impact to prevent overcorrection
            float correctedDelta = averageDelta + std::clamp(accumulatedError, -MAX_DELTA_VARIANCE, MAX_DELTA_VARIANCE);

            smoothedDelta = correctedDelta;

            #if defined(_DEBUG_RENDERER_)
                static int debugCounter = 0;
                if (++debugCounter % 300 == 0)                               // Log every 5 seconds at 60fps
                {
                    debug.logDebugMessage(LogLevel::LOG_DEBUG,
                        L"[DX11Renderer] Delta smoothing: Raw=%.4f, Smoothed=%.4f, Target=%.4f, Error=%.4f",
                        rawDelta * 1000.0f, smoothedDelta * 1000.0f, frameTargetTime * 1000.0f, accumulatedError * 1000.0f);
                }
            #endif

            return smoothedDelta;
        }

        // Get current smoothed delta without processing
        float GetSmoothedDelta() const { return smoothedDelta; }

        // Reset smoothing state
        void Reset()
        {
            historyIndex = 0;
            accumulatedError = 0.0f;
            isInitialized = false;
            for (int i = 0; i < HISTORY_SIZE; ++i)
            {
                deltaHistory[i] = frameTargetTime;
            }
        }
};

// -----------------------------------
// Our Main DirectX 11 Renderer Class
// -----------------------------------
class DX11Renderer : public Renderer {
public:
    DX11Renderer();
    ~DX11Renderer();

    // Instantiate our required classes & structures.
    GFXObjQueue My2DBlitQueue[MAX_2D_IMG_QUEUE_OBJS];                           // Our 2D Blit Queue
    AvailScreenModes screenModes[MAX_SCREEN_MONITORS];

    // Smart Pointers - ComPtrs
    ComPtr<ID3D11Device> m_d3dDevice{ nullptr };
    ComPtr<ID3D11DeviceContext> m_d3dContext{ nullptr };

    ComPtr<IDXGIAdapter1> adapter{ nullptr };
    ComPtr<ID3D11RenderTargetView> m_renderTargetView{ nullptr };
    ComPtr<IDXGISwapChain1> m_swapChain{ nullptr };                             // Corrected declaration
    ComPtr<ID2D1Bitmap> m_d2dTextures[MAX_TEXTURE_BUFFERS] = {};
    ComPtr<ID3D11ShaderResourceView> m_d3dTextures[MAX_TEXTURE_BUFFERS_3D] = {};
    ComPtr<ID3D11Buffer> m_globalLightBuffer{ nullptr };
	ComPtr<ID3D11Buffer> m_cameraConstantBuffer{ nullptr };
    ComPtr<ID3D11Buffer> m_debugBuffer{ nullptr };

    ComPtr<ID2D1RenderTarget> m_d2dRenderTarget{ nullptr };
    ComPtr<IDXGISurface> dxgiSurface{ nullptr };
    ComPtr<ID2D1Device> m_d2dDevice{ nullptr };                                 // Direct2D Device
    ComPtr<ID2D1DeviceContext> m_d2dContext{ nullptr };                         // Direct2D Device Context
    ComPtr<ID2D1Factory1> m_d2dFactory{ nullptr };                              // Direct2D Factory
    ComPtr<ID2D1SolidColorBrush> m_pixelBrush{ nullptr };                       // Reusable brush for Blit2DColoredPixel

    ComPtr<ID3D11DeviceContext> GetImmediateContext() const;

    std::chrono::steady_clock::time_point lastFrameTime = std::chrono::steady_clock::now();

    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
        void TestDrawTriangle();                                                // Used to test pipeline functionality only!
    #endif

    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG) && defined(_DEBUG_PIXSHADER_)
        void SetDebugMode(int mode);
    #endif

    // Override all pure virtual functions from the base class Renderer
    void Initialize(HWND hwnd, HINSTANCE hInstance) override;
    bool StartRendererThreads();
    void RenderFrame() override;
    void LoaderTaskThread() override;
    void Cleanup() override;

    // Internal Help functions
    void* GetDevice() override;                                                 // Returns m_device.Get() as void* pointer
    void* GetDeviceContext() override;                                          // Returns m_deviceContext.Get() as void* pointer  
    void* GetSwapChain() override;                                              // Returns m_swapChain.Get() as void* pointer

    // Our function and procedure definitions for this class.
    bool LoadTexture(int textureId, const std::wstring& filename, bool is2D);
    bool LoadAllKnownTextures();
    bool Place2DBlitObjectToQueue(BlitObj2DIndexType iIndex, BlitPhaseLevel BlitPhaseLvl, BlitObj2DType objType, BlitObj2DDetails objDetails, CanBlitType BlitType);
    // Draws a single X x Y sized pixel at the specified position with the given RGBA color.
    void Blit2DColoredPixel(int x, int y, float pixelSize, XMFLOAT4 color);

    bool Resize(uint32_t width, uint32_t height) override;
    void WaitForGPUToFinish() override;
    void UnloadTexture(int textureId, bool is2D);
    void RenderBackgroundImage();
    void Blit2DObject(BlitObj2DIndexType iIndex, int iX, int iY);
    void Blit2DObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight);
    void Blit2DObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY, int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY);
    void Blit2DWrappedObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY, int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY);
    void Blit2DCenteredZoom(BlitObj2DIndexType iIndex, int iDestX, int iDestY, int iDestW, int iDestH, float zoomFactor);
    void Blit2DObjectToSizeWithAlpha(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float alpha);
    void Blit2DAtlasTile(BlitObj2DIndexType iIndex, int iTileIndex, int iTileSizeX, int iTileSizeY, int iDestX, int iDestY);
    void Blit2DScrollingObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float scrollFraction, bool reverseDirection);
    void Clear2DBlitQueue();
    void ResumeLoader(bool isResizing = false) override;

    // Video Frame Rendering.
    void DrawVideoFrame(const Vector2& position, const Vector2& size, const MyColor& tintColor, ComPtr<ID3D11Texture2D> texture);

    // CPU-path video frame render — reads from a pre-decoded BGRA CPU buffer instead of mapping
    // the D3D11 staging texture. Use this inside D2D BeginDraw to avoid SEH exception 0x87D
    // (D3D11 debug layer: context->Map() forbidden between BeginDraw and EndDraw).
    void DrawVideoFrameFromCPU(const Vector2& position, const Vector2& size, const MyColor& tintColor,
        const BYTE* pPixels, UINT width, UINT height, UINT rowPitch);

    // GuiManager Render functions.
    void DrawMyTextCentered(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize, float controlWidth, float controlHeight, bool bold = false) override;

    // 2D clip rect — scissors all D2D drawing to the specified screen rectangle.
    void PushClipRect(float x, float y, float w, float h) override;
    void PopClipRect() override;
    
    // Fast 2D path for heavy vector scenes (DX11Gpu2D.inl): shapes are queued as triangles and drawn by Direct3D.
    bool BeginGpu2D() override;
    bool BeginInset(float x, float y, float scaleX, float scaleY) override;
    void EndInset() override;
    // Title-screen TV: a copy of the finished frame, redrawn small.  The owner is the target it was made on.
    float m_insetX = 0.0f, m_insetY = 0.0f, m_insetSX = 1.0f, m_insetSY = 1.0f;
    ComPtr<ID2D1Bitmap> m_insetCopy;
    void* m_insetOwner = nullptr;
    void EndGpu2D() override;

    // Helper Functions
    bool SetFullScreen(void) override;
    bool SetFullExclusive(uint32_t width, uint32_t height) override;
    bool SetWindowedScreen(void) override;
    bool SetDisplayMode(DisplayMode mode, int width, int height, int refreshHz) override;
    bool SetDisplayMode() override;  // Reads mode/width/height/refreshHz from config
    
    // Window resize management function - waits for renderer completion then pauses render thread
    void WaitToFinishThenPauseThread() override;
	
    // Base class overrides
    void DrawRectangle(const Vector2& position, const Vector2& size, const MyColor& color, bool is2D) override;
    void DrawCircle(const Vector2& center, float radius, const MyColor& color, bool filled = true) override;
    void DrawCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY,
                    const MyColor& color, float thickness = 2.0f, bool is2D = true) override;
    void DrawFilledPolygon(const Vector2* points, int count, const MyColor& color) override;
    void DrawFilledPolygonBatch(const Vector2* const* polys, const int* counts, int n, const MyColor& color) override;
    void DrawFilledEllipse(float cx, float cy, float rx, float ry, float rotRad, const MyColor& color, int segments = 22) override;
    void DrawMyText(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize) override;
    void DrawMyText(const std::wstring& text, const Vector2& position, const Vector2& size, const MyColor& color, const float FontSize) override;
    void DrawMyTextWithFont(const std::wstring& text, const Vector2& position, const MyColor& color,
        const float FontSize, const std::wstring& fontName) override;
    void DrawMyTextStyled(const std::wstring& text, const Vector2& position,
        const MyColor& color, const TextRenderStyle& style) override;

    bool DrawTextureQuad(int textureId, const Vector2* quad, float u0, float v0, float u1, float v1) override;
    bool LoadSlotImage(int slot, const std::wstring& assetName) override;
    void DrawTexture(int textureId, const Vector2& position, const Vector2& size, const MyColor& tintColor, bool is2D) override;
    void RendererName(std::string sThisName) override;

    float GetCharacterWidth(wchar_t character, float FontSize) override;
    float GetCharacterWidth(wchar_t character, float FontSize, const std::wstring& fontName) override;
    float GetCharacterWidth(wchar_t character, float FontSize, bool bold) override;
    float CalculateTextWidth(const std::wstring& text, float FontSize, float containerWidth) override;
    float CalculateTextHeight(const std::wstring& text, float FontSize, float containerHeight) override;

    // Make render mutex accessible to other components that need D3D11 synchronization
    static std::mutex& GetRenderMutex() { return s_renderMutex; }

    // Mutexes & Atomics for thread safety
    std::mutex globalMutex;
    static std::mutex s_renderMutex;
    std::atomic<bool> wasResizing{ false };
    std::atomic<bool> D2DBusy{ false };

private:
    bool bHasCleanedUp = false;
    bool m_supportsEffects = true;

    // GPU capability flags — populated during swap-chain creation, used for adaptive quality
    UINT64 m_dedicatedVRAMMB   = 0;
    UINT64 m_sharedSystemMemMB = 0;
    bool   m_isUMA             = false;   // true for integrated/UMA architectures
    bool   m_isLowEndGPU       = false;   // true when VRAM < 2 GB or UMA
    std::string sName;
    std::chrono::steady_clock::time_point lastTime;
    int frameCount = 0;
    int m_renderTargetWidth  = 0;   // Seeded from config.resolutionWidth in Initialize(); updated from swap chain back buffer thereafter
    int m_renderTargetHeight = 0;
    int m_renderTargetSampleCount = 0;
    int m_renderTargetSampleQuality = 0;
    int delay = 0;
    int loadIndex = 0;
    int iPosX = 0;
    float fps = 0.0f;
    uint32_t prevWindowedWidth = 0;
    uint32_t prevWindowedHeight = 0;
    bool m_isExclusiveFullscreen = false;           // True while in DXGI exclusive fullscreen
    DEVMODE m_originalDesktopMode = {};             // Desktop display mode captured before entering exclusive fullscreen
    D3D_FEATURE_LEVEL m_featureLevel;

    // Timing
    DeltaTimeSmoothing deltaTimeSmoothing;

    // Thread Lock Names
    std::string renderFrameLockName = "renderer_frame_lock";
    std::string D2DLockName = "d2d_render_lock";

    // Our private function and procedure definitions for this class.
    ComPtr<IDXGIAdapter1> SelectBestAdapter();
    void CreateDeviceAndSwapChain(HWND hwnd);
    void CreateDirect2DResources();
    void CreateRenderTargetViews();
    void CreateDepthStencilBuffer();

    // --- Multisampled anti-aliasing (Video settings: Anti-Aliasing + MSAA + MSAA Samples) ---
    // The flip-model swap chain (and the D2D UI drawn on it) must stay single-sample, so with MSAA on the 3D
    // pass renders into m_msaaColorTex + a multisampled depth buffer and is resolved into the back buffer
    // before the D2D overlay.  The D2D background drawn first is copied (m_msaaBgTex) and blitted into the
    // MSAA target so 3D edges blend against it.  Sample count is picked at Initialize() (restart to change).
    UINT  m_msaaSampleCount = 1;                                   // 1 = MSAA off
    UINT  m_msaaQuality     = 0;
    ComPtr<ID3D11Texture2D>          m_msaaColorTex;               // multisampled colour target of the 3D pass
    ComPtr<ID3D11RenderTargetView>   m_msaaRTV;
    ComPtr<ID3D11Texture2D>          m_msaaBgTex;                  // single-sample copy of the back buffer (D2D background)
    ComPtr<ID3D11ShaderResourceView> m_msaaBgSRV;
    ComPtr<ID3D11VertexShader>       m_msaaBlitVS;
    ComPtr<ID3D11PixelShader>        m_msaaBlitPS;
    ComPtr<ID3D11DepthStencilState>  m_msaaBlitDS;                 // depth off
    ComPtr<ID3D11RasterizerState>    m_msaaBlitRS;                 // no cull, no scissor
    void ChooseMsaaSampleCount();                                  // Fills m_msaaSampleCount / m_msaaQuality from config + device support
    bool CreateMsaaTargets(UINT width, UINT height);               // (Re)creates the MSAA colour target + bg copy (no-op while MSAA is off)
    bool CreateMsaaBlitResources();                                // Blit shaders + states (once)
    void BindMainRenderTargets();                                  // MSAA colour (or back buffer) + depth for the 3D pass
    void BeginMsaaScenePass();                                     // Copies the D2D background into the MSAA target, binds it
    void ResolveMsaaScenePass();                                   // MSAA colour -> back buffer, rebinds the back buffer (no depth)

    // ---- Render Angle (RenderAngle.h).  All of this stays empty at angle 0 (zero cost). ----
    // While an angle is latched every "back buffer" the renderer draws into (3D RTV, D2D target, MSAA resolve)
    // is m_angleCanvasTex instead; PresentRenderAngle() rotates it into the real swap-chain buffer.
    int                              m_angle = 0;                  // latched at Initialize(): 0..3
    ComPtr<ID3D11Texture2D>          m_angleCanvasTex;             // logical frame (portrait at 90 / 270)
    ComPtr<ID3D11ShaderResourceView> m_angleCanvasSRV;
    ComPtr<ID3D11RenderTargetView>   m_anglePresentRTV;            // RTV on the REAL back buffer; released before every ResizeBuffers
    uint64_t                         m_angleLayoutKey = 0;         // the picture rectangle the present shader was compiled for (base resolution): 0 = unscaled
    ComPtr<ID3D11PixelShader>        m_anglePS;                    // rotate copy (angle baked in by a #define)
    UINT                             m_angleCanvasW = 0, m_angleCanvasH = 0;
    UINT                             m_anglePresentW = 0, m_anglePresentH = 0;
    HRESULT GetFrameBuffer(ComPtr<ID3D11Texture2D>& out);           // swap-chain buffer, or the canvas when rotated
    void    SyncRenderAngleTargets();                              // per frame: depth / viewport / iOrig / camera follow the canvas
    void    PresentRenderAngle();                                  // canvas -> back buffer, rotated (before capture + Present)
    void    ApplyRenderAngleChange();                              // LIVE change (Video tab preview): rebuild every frame target for the new angle
public:
    bool UsingMsaa() const { return m_msaaSampleCount > 1 && m_msaaColorTex != nullptr; }
    UINT GetMsaaSampleCount() const { return m_msaaSampleCount; }
private:
    // --- GPU 2D queue (DX11Gpu2D.inl) ---
    struct Gpu2DVertex { float x, y; uint32_t rgba; };            // position in Direct2D units + packed colour
    bool  m_gpu2d = false;                                         // between BeginGpu2D() and EndGpu2D()
    bool  m_g2Feather = false;                                     // soft 1 px polygon edges (anti-aliasing on)
    std::vector<Gpu2DVertex>         m_g2Vertices;                 // this frame's queue (only grows)
    size_t                           m_g2BufferCapacity = 0;       // vertices the GPU buffer holds
    ID3D11Device*                    m_g2Device = nullptr;         // device the resources below belong to (not owned)
    std::vector<D2D1_RECT_F>         m_g2ClipRects;                // the clip rectangles currently pushed (Direct2D units)
    ComPtr<ID3D11VertexShader>       m_g2VS;
    ComPtr<ID3D11PixelShader>        m_g2PS;
    ComPtr<ID3D11InputLayout>        m_g2Layout;
    ComPtr<ID3D11Buffer>             m_g2Constants;
    ComPtr<ID3D11Buffer>             m_g2Buffer;
    ComPtr<ID3D11BlendState>         m_g2Blend;
    ComPtr<ID3D11DepthStencilState>  m_g2Depth;
    ComPtr<ID3D11RasterizerState>    m_g2Raster;
    ID3D11Device*        Gpu2DDevice() const  { return m_d3dDevice.Get(); }
    ID3D11DeviceContext* Gpu2DContext() const { return m_d3dContext.Get(); }
    ID2D1RenderTarget*   Gpu2DTarget() const  { return m_d2dRenderTarget.Get(); }
    ComPtr<ID3D11RenderTargetView> Gpu2DTargetView() { return m_renderTargetView; }
    bool Gpu2DEnsureResources();
    void Gpu2DRelease();
    void Gpu2DFlush();                                             // draw the queue now (before any Direct2D drawing inside the bracket)
    Gpu2DVertex* Gpu2DAdd(size_t count);
    void Gpu2DQuad(uint32_t rgba, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3);
    void Gpu2DSegment(uint32_t rgba, float x0, float y0, float x1, float y1, float thickness);
    void Gpu2DPolygon(const Vector2* points, int count, const MyColor& color);
    void Gpu2DEllipse(float cx, float cy, float rx, float ry, float rotRad, const MyColor& color, bool filled);
    void Gpu2DRectangle(const Vector2& position, const Vector2& size, const MyColor& color);
    void Gpu2DCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY, const MyColor& color, float thickness);

    void SetupViewport();
    void SetupPipelineStates();
    void LoadShaders();
    void UpdateConstantBuffers();
    void Clean2DTextures();
    XMFLOAT4 ConvertColor(uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    inline void ThrowError(const std::string& message);

    // Game Scene Rendering Functions
    inline void RenderGamePlay(float deltaTime);
    inline void RenderIntroMovie();

    // Our private ComPtr definitions
    std::atomic<bool> playing{ false };

    ComPtr<ID3D11DepthStencilView> m_depthStencilView;
    ComPtr<ID3D11Texture2D> m_depthStencilBuffer;

    ComPtr<IDWriteFactory> m_dwriteFactory;

    ComPtr<ID3D11RasterizerState> m_rasterizerState;
    ComPtr<ID3D11SamplerState> m_samplerState;
    ComPtr<ID3D11BlendState> blendState;
    ComPtr<ID3D11RasterizerState> m_wireframeState;

    // --- Shadow mapping (shared planner in Lights.h) ---
    // t8 = directional depth map, t9 = spot/point depth array, b6 = ShadowBufferData, s2 = PCF sampler.
    ComPtr<ID3D11Texture2D>          m_shadowDirTex;
    ComPtr<ID3D11DepthStencilView>   m_shadowDirDSV;
    ComPtr<ID3D11ShaderResourceView> m_shadowDirSRV;
    ComPtr<ID3D11Texture2D>          m_shadowLocalTex;
    ComPtr<ID3D11DepthStencilView>   m_shadowLocalDSV[MAX_LOCAL_SHADOW_SLICES];
    ComPtr<ID3D11ShaderResourceView> m_shadowLocalSRV;
    ComPtr<ID3D11VertexShader>       m_shadowVS;                                // Depth-only VS (no pixel shader)
    ComPtr<ID3D11InputLayout>        m_shadowInputLayout;                       // POSITION only
    ComPtr<ID3D11Buffer>             m_shadowPassCB;                            // b0 for the depth pass: worldLightVP + scale
    ComPtr<ID3D11Buffer>             m_shadowFrameCB;                           // b6: ShadowBufferData
    ComPtr<ID3D11RasterizerState>    m_shadowRasterState;                       // Slope-scaled depth bias, no culling
    ComPtr<ID3D11SamplerState>       m_shadowCmpSampler;                        // s2: LESS_EQUAL comparison, border = lit
    int                              m_shadowDirSize   = 0;
    int                              m_shadowLocalSize = 0;
    bool                             m_shadowResourcesReady = false;
    ShadowFrameData                  m_shadowFrame;
    std::vector<ShadowCaster>        m_shadowCasters;
    std::vector<int>                 m_shadowCasterModels;                      // scene_models[] index per caster

    bool CreateShadowResources();                                               // Called from Initialize()
    void ReleaseShadowResources();                                              // Called from Cleanup()
    void RenderShadowPass(const std::vector<LightStruct>& lights);              // Depth passes + b6/t8/t9 binding

    // --- Scene reflections (shared probe builder in Lights.h) ---
    // t5 = scene probe cube map for models without their own environment map (useEnvMap = 2).
    // The texture is created lazily on the first upload, at the probe's size.
    ReflectionProbe                  m_reflProbe;
    ComPtr<ID3D11Texture2D>          m_reflTex;
    ComPtr<ID3D11ShaderResourceView> m_reflSRV;
    uint64_t                         m_reflUploadedVersion = 0;

    // --- Planar reflections (shared planner in Lights.h): t11 = mirror render of the scene ---
    ComPtr<ID3D11Texture2D>          m_planarColorTex;                                      // Texture2DArray, MAX_PLANAR_PLANES slices
    ComPtr<ID3D11RenderTargetView>   m_planarRTV[MAX_PLANAR_PLANES];                        // One per slice
    ComPtr<ID3D11ShaderResourceView> m_planarSRV;
    ComPtr<ID3D11Texture2D>          m_planarDepthTex;
    ComPtr<ID3D11DepthStencilView>   m_planarDSV;
    int                              m_planarW = 0;
    int                              m_planarH = 0;
    bool                             m_planarFailed = false;                                // creation failed - do not retry every frame

    bool CreatePlanarResources();                                                           // Lazy; sized from config planarQuality
    void ReleasePlanarResources();                                                          // Called from Cleanup()
    void PlanarPlan();                                                                      // Finds + registers reflectors, decides active (BEFORE RenderShadowPass)
    void RenderPlanarPass();                                                                // Mirror render of every plane + t11 binding (AFTER RenderShadowPass)

    // --- Live scene capture (see "Live scene capture" in Lights.h): the capture cube is the sky cube with the real
    // scene drawn over it, one face per frame; t10 switches to it after the first full cycle. ---
    ComPtr<ID3D11Texture2D>          m_capTex;                                              // Cube, full mip chain, GENERATE_MIPS
    ComPtr<ID3D11ShaderResourceView> m_capSRV;
    ComPtr<ID3D11RenderTargetView>   m_capRTV[6];                                           // Mip 0 of each face
    ComPtr<ID3D11Texture2D>          m_capDepthTex;
    ComPtr<ID3D11DepthStencilView>   m_capDSV;
    bool                             m_capFailed = false;
    bool CreateCaptureResources();                                                          // Lazy, at the sky probe's size
    void ReleaseCaptureResources();
    void RenderReflectionCapture(float deltaTime);                                          // AFTER RenderShadowPass: draws one face + binds t10

    void UpdateReflectionProbe(const std::vector<LightStruct>& lights, float deltaTime);   // Rebuild + upload + publish g_reflectionFrame
    void ReleaseReflectionResources();                                                      // Called from Cleanup()

    // Mutexes for thread safety
    static std::mutex s_loaderMutex;

    // --- Perf: Text format cache (avoids CreateTextFormat every draw call) ---
    struct TextFormatKey {
        std::wstring       fontName;
        float              fontSize;
        DWRITE_FONT_WEIGHT weight;
        bool operator==(const TextFormatKey& o) const noexcept {
            return fontSize == o.fontSize && fontName == o.fontName && weight == o.weight;
        }
    };
    struct TextFormatKeyHash {
        size_t operator()(const TextFormatKey& k) const noexcept {
            size_t h = std::hash<std::wstring>()(k.fontName);
            h ^= std::hash<float>()(k.fontSize)                    + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<uint32_t>()(static_cast<uint32_t>(k.weight)) + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h;
        }
    };
    std::unordered_map<TextFormatKey, ComPtr<IDWriteTextFormat>, TextFormatKeyHash> m_textFormatCache;
    IDWriteTextFormat* GetOrCreateTextFormat(const wchar_t* fontName, float fontSize,
                                             DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL);
    void               InvalidateTextFormatCache();

    // --- Perf: Video staging texture + D2D bitmap cache (avoids per-frame GPU alloc) ---
    ComPtr<ID3D11Texture2D> m_videoStagingTex;
    ComPtr<ID2D1Bitmap>     m_videoBitmap;
    UINT m_videoStagingW = 0;
    UINT m_videoStagingH = 0;

    // --- Perf: Persistent dynamic quad vertex buffers (avoids per-call CreateBuffer) ---
    ComPtr<ID3D11Buffer> m_quadTexVB;   // DrawTexture  3D: {XMFLOAT3 pos, XMFLOAT2 uv}  x4 = 80 B
    ComPtr<ID3D11Buffer> m_quadRectVB;  // DrawRectangle 3D: {XMFLOAT3 pos, XMFLOAT4 col} x4 = 112 B

    // --- Perf: O(1) blit-queue duplicate check ---
    std::unordered_set<int> m_blitActiveIDs;
};

// We must do this so that our renderers know of our global reference
// and for type casting to the desired interface we intend to use.
extern std::shared_ptr<Renderer> renderer;
// Other main base external references.
extern Debug debug;

extern std::atomic<bool> bResizeInProgress;                                    // Prevents multiple resize operations
extern std::atomic<bool> bFullScreenTransition;                                // Prevents handling during fullscreen transitions

#endif