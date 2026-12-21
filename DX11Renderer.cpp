#define NOMINMAX

#include "Includes.h"
#include "VectorAA.h"

// Perform Renderer to USE Test.
// This is done to ensure we only include required code.
// Meaning, if we are NOT using this Renderer, forget it
// and DO NOT include its code.
#if defined(__USE_DIRECTX_11__)
    // DirectX 11 Required Headers & Linking
    #include "Renderer.h"

    #include "DX11Renderer.h"
    #include "Debug.h"
    #include "ExceptionHandler.h"
    #include "WinSystem.h"
    #include "Configuration.h"
    #include "AssetCache.h"
    #include "FXManager.h"
    #include "GUIManager.h"
    #include "Models.h"
    #include "Lights.h"
    #include "SceneManager.h"
    #include "ShaderManager.h"
    #include "assembly.h"

    #include <d3dcompiler.h>

    #pragma comment(lib, "d3dcompiler.lib")
    #pragma comment(lib, "dxgi.lib")

    #pragma warning(push)
    #pragma warning(disable: 4101)

// Static member initialization
std::mutex DX11Renderer::s_renderMutex;

extern HWND hwnd;
extern HINSTANCE hInst;
extern GUIManager guiManager;
extern Debug debug;
extern ExceptionHandler exceptionHandler;
extern SystemUtils sysUtils;
extern SceneManager scene;
extern ThreadManager threadManager;
extern ShaderManager shadeManager;
extern FXManager fxManager;
extern Vector2 myMouseCoords;
extern Model models[MAX_MODELS];
extern LightsManager lightsManager;
extern WindowMetrics winMetrics;

extern bool bResizing;
extern std::atomic<bool> bResizeInProgress;                    // Prevents multiple resize operations
extern std::atomic<bool> bFullScreenTransition;                // Prevents handling during fullscreen transitions

// Constructor/Destructor
DX11Renderer::DX11Renderer() : m_featureLevel(D3D_FEATURE_LEVEL_11_0)
{ 
    // IMPORTANT: Set the RendererType to DirectX 11 SO that the Engine knows which renderer to use and refer too.
    sName = threadManager.getThreadName(THREAD_RENDERER);
    RenderType = RendererType::RT_DirectX11;
	SecureZeroMemory(&m_d2dTextures, sizeof(m_d2dTextures));
	SecureZeroMemory(&m_d3dTextures, sizeof(m_d3dTextures));
    SecureZeroMemory(&My2DBlitQueue, sizeof(My2DBlitQueue));
    SecureZeroMemory(&screenModes, sizeof(screenModes));
}

DX11Renderer::~DX11Renderer() 
{ 
    if (bIsDestroyed.load()) return;

    Cleanup(); 
    debug.logLevelMessage(LogLevel::LOG_INFO, L"Renderer Cleaned up and Destroyed!");
    bIsDestroyed.store(true);
}

//-----------------------------------------
// Core Rendering Interface
//-----------------------------------------
void DX11Renderer::Initialize(HWND hwnd, HINSTANCE hInstance) {
	// Set the Renderer Name
    RendererName(RENDERER_NAME);
    
    // Seed all render-target dimensions from the config — the authoritative source for
    // the intended back-buffer size regardless of display mode.  winMetrics.clientWidth/Height
    // reflect the windowed window at this point; using them would create a windowed-size
    // swap chain even when fullscreen exclusive is requested in the config.
    m_renderTargetWidth  = config.myConfig.resolutionWidth;
    m_renderTargetHeight = config.myConfig.resolutionHeight;
    iOrigWidth  = config.myConfig.resolutionWidth;
    iOrigHeight = config.myConfig.resolutionHeight;

    // Render Angle is fixed for this renderer's lifetime (a change in the Video tab restarts video).  Latch it BEFORE the
    // swap chain so CreateRenderTargetViews() / CreateDirect2DResources() already target the canvas.
    m_angle = RenderAngle::Latch(config.myConfig.renderAngle);

    // Initilize Direct2D & Direct3D 11 Device and Swap Chain
    CreateDeviceAndSwapChain(hwnd);
    CreateDirect2DResources();
    SyncRenderAngleTargets();                                       // iOrigWidth / iOrigHeight = canvas before the camera is set up below
    CreateRenderTargetViews();
    ChooseMsaaSampleCount();            // Before the depth buffer + pipeline states, which depend on the sample count
    CreateDepthStencilBuffer();
    SetupViewport();
    SetupPipelineStates();

    // Camera Constant Buffer creation
    D3D11_BUFFER_DESC camBufferDesc = {};
    camBufferDesc.Usage = D3D11_USAGE_DYNAMIC;
    camBufferDesc.ByteWidth = sizeof(ConstantBuffer);
    camBufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    camBufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    camBufferDesc.MiscFlags = 0;
    camBufferDesc.StructureByteStride = 0;

    HRESULT hrCam = m_d3dDevice->CreateBuffer(&camBufferDesc, nullptr, m_cameraConstantBuffer.GetAddressOf());
    if (FAILED(hrCam))
    {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"Failed to create Camera Constant Buffer. HRESULT = 0x%08X", hrCam);
        return;
    }

    // Initialize our Camera to default values
    if (!threadManager.threadVars.bIsResizing.load())
    {
        myCamera.SetupDefaultCamera(iOrigWidth, iOrigHeight);
    }

    // Create Global Light Buffer.
    // The runtime-compiled ModelPixel shader requires at least 1728 bytes for b3
    // (same constraint as the per-model b1 buffer).  sizeof(GlobalLightBuffer) is
    // only 1296 bytes, which triggers DEVICE_DRAW_CONSTANT_BUFFER_TOO_SMALL and
    // causes the shader to read zeros for all light data → grey ship.
    static const UINT kGlobalLightCBMinBytes = 1728;
    const UINT globalLightCBBytes = sizeof(GlobalLightBuffer) > kGlobalLightCBMinBytes
        ? ((static_cast<UINT>(sizeof(GlobalLightBuffer)) + 15u) & ~15u)
        : kGlobalLightCBMinBytes;

    D3D11_BUFFER_DESC lightCBDesc = {};
    lightCBDesc.ByteWidth = globalLightCBBytes;
    lightCBDesc.Usage = D3D11_USAGE_DYNAMIC;
    lightCBDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    lightCBDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    HRESULT hr = m_d3dDevice->CreateBuffer(&lightCBDesc, nullptr, &m_globalLightBuffer);
    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"DX11Renderer: Failed to create global light buffer.");
        return;
    }

    // Shadow maps + depth-pass pipeline (non-fatal: shadows stay off if this fails).
    if (!CreateShadowResources())
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"DX11Renderer: Shadow resources unavailable - rendering without shadows.");

#if defined(_DEBUG_RENDERER_) && defined(_DEBUG) && defined(_DEBUG_PIXSHADER_)
    // Create Debug Constant Buffer
    D3D11_BUFFER_DESC debugCBDesc = {};
    debugCBDesc.ByteWidth = sizeof(DebugBuffer);
    debugCBDesc.Usage = D3D11_USAGE_DYNAMIC;
    debugCBDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    debugCBDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    hr = m_d3dDevice->CreateBuffer(&debugCBDesc, nullptr, &m_debugBuffer);
    if (FAILED(hr)) 
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"DX11Renderer: Failed to create Debug Constant Buffer.");
        return;
    }
#endif

    // Create persistent dynamic quad vertex buffers so DrawTexture/DrawRectangle
    // don't call CreateBuffer every frame — we Map/Unmap these instead.
    {
        D3D11_BUFFER_DESC qvb = {};
        qvb.Usage          = D3D11_USAGE_DYNAMIC;
        qvb.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
        qvb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        qvb.ByteWidth      = 80;   // sizeof({XMFLOAT3,XMFLOAT2}) * 4
        m_d3dDevice->CreateBuffer(&qvb, nullptr, m_quadTexVB.GetAddressOf());
        qvb.ByteWidth      = 112;  // sizeof({XMFLOAT3,XMFLOAT4}) * 4
        m_d3dDevice->CreateBuffer(&qvb, nullptr, m_quadRectVB.GetAddressOf());
    }

    sysUtils.DisableMouseCursor();

    bIsInitialized.store(true);
    if (threadManager.threadVars.bIsResizing.load())
    {
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Rendering Engine Initialised and Activated.");
    }
    else
    {
        // We are resizing the window, so restart the loading sequence.
        threadManager.ResumeThread(THREAD_LOADER);
    }

    threadManager.threadVars.bIsResizing.store(false);
}

bool DX11Renderer::StartRendererThreads()
{
    bool result = true;
    try
    {
        // Pre-load cursor and loader-ring before the loader thread runs so
        // the ring is visible immediately during the first load.
        const int cursorIdx = int(BlitObj2DIndexType::BLIT_ALWAYS_CURSOR);
        const int ringIdx   = int(BlitObj2DIndexType::BG_LOADER_CIRCLE);
        LoadTexture(cursorIdx, AssetsDir / texFilename[cursorIdx], true);
        LoadTexture(ringIdx,   AssetsDir / texFilename[ringIdx],   true);

        // Initialise and Start the Loader Thread
        threadManager.SetThread(THREAD_LOADER, [this]() { LoaderTaskThread(); }, true);
        threadManager.StartThread(THREAD_LOADER);
        // Initialize & start the renderer thread
        #ifdef RENDERER_IS_THREAD
            threadManager.SetThread(THREAD_RENDERER, [this]() { RenderFrame(); }, true);
            threadManager.StartThread(THREAD_RENDERER);
        #endif
    }
    catch (const std::exception& e)
    {
        result = false;
    }

    return result;
}

ComPtr<ID3D11DeviceContext> DX11Renderer::GetImmediateContext() const {
    return m_d3dContext;
}

IDWriteTextFormat* DX11Renderer::GetOrCreateTextFormat(const wchar_t* fontName, float fontSize,
                                                        DWRITE_FONT_WEIGHT weight)
{
    if (!m_dwriteFactory) return nullptr;
    TextFormatKey key{ fontName, fontSize, weight };
    auto it = m_textFormatCache.find(key);
    if (it != m_textFormatCache.end()) return it->second.Get();

    ComPtr<IDWriteTextFormat> fmt;
    HRESULT hr = m_dwriteFactory->CreateTextFormat(
        fontName, nullptr, weight,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        fontSize, L"en-us", &fmt);
    if (FAILED(hr)) return nullptr;

    IDWriteTextFormat* raw = fmt.Get();
    m_textFormatCache.emplace(std::move(key), std::move(fmt));
    return raw;
}

void DX11Renderer::InvalidateTextFormatCache()
{
    m_textFormatCache.clear();
}

void DX11Renderer::Clear2DBlitQueue()
{
    SecureZeroMemory(My2DBlitQueue, sizeof(My2DBlitQueue));
    m_blitActiveIDs.clear();
}

bool DX11Renderer::Place2DBlitObjectToQueue(BlitObj2DIndexType iIndex, BlitPhaseLevel BlitPhaseLvl, BlitObj2DType objType, BlitObj2DDetails objDetails, CanBlitType BlitType)
{
    // O(1) duplicate check via hash set (replaces the old O(N) linear scan)
    if (BlitType == CanBlitType::CAN_BLIT_SINGLE)
    {
        if (m_blitActiveIDs.count(int(iIndex)))
            return FALSE;
    }

    // Find an empty slot in the queue
    for (int iX = 0; iX < MAX_2D_IMG_QUEUE_OBJS; iX++)
    {
        if (!My2DBlitQueue[iX].bInUse)
        {
            My2DBlitQueue[iX].bInUse = TRUE;
            My2DBlitQueue[iX].BlitPhase = BlitPhaseLvl;
            My2DBlitQueue[iX].BlitObjType = objType;
            My2DBlitQueue[iX].BlitObjDetails = objDetails;
            My2DBlitQueue[iX].BlitObjDetails.iBlitID = iIndex;
            m_blitActiveIDs.insert(int(iIndex));
            return TRUE;
        }
    }

    // No empty slots found / LOGIC ERROR!
    return FALSE;
}

void DX11Renderer::Blit2DObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    // Check if the object is valid
    if (int(iIndex) < 0 || int(iIndex) > MAX_TEXTURE_BUFFERS)
    {
        // Handle the error case where the index is out of bounds
        ThrowError("Out of Range Error: Invalid index in Blit2DObject");
        exit(EXIT_FAILURE);
    }

    // Snapshot ComPtrs to hold ref counts — prevents dangling pointer if resize
    // thread calls Clean2DTextures() concurrently between the null check and DrawBitmap.
    ComPtr<ID2D1Bitmap>       bitmap = m_d2dTextures[int(iIndex)];
    ComPtr<ID2D1RenderTarget> rt     = m_d2dRenderTarget;

    if (!bitmap || !rt)
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Invalid texture or render target in Blit2DObject()");
        return;
    }

    D2D1_SIZE_F bitmapSize = bitmap->GetSize();

    D2D1_RECT_F destRect = D2D1::RectF(
        static_cast<float>(iX),
        static_cast<float>(iY),
        static_cast<float>(iX + iWidth),
        static_cast<float>(iY + iHeight)
    );

    D2D1_RECT_F srcRect = D2D1::RectF(
        0.0f,
        0.0f,
        bitmapSize.width,
        bitmapSize.height
    );

    rt->DrawBitmap(bitmap.Get(), destRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, srcRect);
}

void DX11Renderer::Blit2DObjectToSizeWithAlpha(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float alpha)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    // Validate index
    if (int(iIndex) < 0 || int(iIndex) > MAX_TEXTURE_BUFFERS)
        return;

    ComPtr<ID2D1Bitmap>       bitmap = m_d2dTextures[int(iIndex)];
    ComPtr<ID2D1RenderTarget> rt     = m_d2dRenderTarget;

    if (!bitmap || !rt)
        return;

    D2D1_SIZE_F bitmapSize = bitmap->GetSize();

    D2D1_RECT_F destRect = D2D1::RectF(
        static_cast<float>(iX),
        static_cast<float>(iY),
        static_cast<float>(iX + iWidth),
        static_cast<float>(iY + iHeight)
    );

    D2D1_RECT_F srcRect = D2D1::RectF(0.0f, 0.0f, bitmapSize.width, bitmapSize.height);

    // Clamp alpha to valid range then blit at the requested opacity
    float clampedAlpha = std::clamp(alpha, 0.0f, 1.0f);
    rt->DrawBitmap(bitmap.Get(), destRect, clampedAlpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, srcRect);
}

void DX11Renderer::Blit2DObject(BlitObj2DIndexType iIndex, int iX, int iY)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    // Check if the object is valid
	if (int(iIndex) < 0 || int(iIndex) > MAX_TEXTURE_BUFFERS)
	{
		// Handle the error case where the index is out of bounds
		ThrowError("Out of Range Error: Invalid index in Blit2DObject");
		exit (EXIT_FAILURE);
	}

    ComPtr<ID2D1Bitmap>       bitmap = m_d2dTextures[int(iIndex)];
    ComPtr<ID2D1RenderTarget> rt     = m_d2dRenderTarget;

    if (!bitmap || !rt)
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Invalid texture or render target in Blit2DObject()");
        return;
    }

    D2D1_SIZE_F bitmapSize = bitmap->GetSize();

    D2D1_RECT_F destRect = D2D1::RectF(
        static_cast<float>(iX),
        static_cast<float>(iY),
        static_cast<float>(iX) + bitmapSize.width,
        static_cast<float>(iY) + bitmapSize.height
    );

    D2D1_RECT_F srcRect = D2D1::RectF(0.0f, 0.0f, bitmapSize.width, bitmapSize.height);

    rt->DrawBitmap(bitmap.Get(), destRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, srcRect);
}

//-------------------------------------------------------------------------------------------------
// Blit2DColoredPixel - Renders a single 1x1 pixel at (x, y) using the specified RGBA color.
// Utilizes Direct2D render target for immediate 2D pixel output.
//-------------------------------------------------------------------------------------------------
void DX11Renderer::Blit2DColoredPixel(int x, int y, float pixelSize, XMFLOAT4 color)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (!m_d2dRenderTarget || threadManager.threadVars.bIsResizing.load()) return;

    // m_pixelBrush is a member reset during D2D cleanup (Resize/Cleanup), so it is
    // always bound to the current render target's factory — no aliasing risk.
    if (!m_pixelBrush)
    {
        m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(color.x, color.y, color.z, color.w), &m_pixelBrush);
    }
    else
    {
        m_pixelBrush->SetColor(D2D1::ColorF(color.x, color.y, color.z, color.w));
    }

    D2D1_RECT_F pixelRect = D2D1::RectF((FLOAT)x, (FLOAT)y, (FLOAT)x + pixelSize, (FLOAT)y + pixelSize);
    m_d2dRenderTarget->FillRectangle(&pixelRect, m_pixelBrush.Get());
}

void DX11Renderer::Blit2DObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY, int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    // Check if the object is valid
    if (int(iIndex) < 0 || int(iIndex) > MAX_TEXTURE_BUFFERS)
    {
        // Handle the error case where the index is out of bounds
        ThrowError("Out of Range Error: Invalid index in Blit2DObject");
        exit(EXIT_FAILURE);
    }

    ComPtr<ID2D1Bitmap>       bitmap = m_d2dTextures[int(iIndex)];
    ComPtr<ID2D1RenderTarget> rt     = m_d2dRenderTarget;

    if (!bitmap || !rt)
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Invalid texture or render target in Blit2DObject()");
        return;
    }

    D2D1_SIZE_F bitmapSize = bitmap->GetSize();

    D2D1_RECT_F destRect = D2D1::RectF(
        static_cast<float>(iBlitX),
        static_cast<float>(iBlitY),
        static_cast<float>(iBlitX + iTileSizeX),
        static_cast<float>(iBlitY + iTileSizeY)
    );

    float fXOffset = float(iXOffset);
    float fYOffset = float(iYOffset);
    D2D1_RECT_F srcRect = D2D1::RectF(
        fXOffset,
        fYOffset,
        static_cast<float>(fXOffset + iTileSizeX),
        static_cast<float>(fYOffset + iTileSizeY)
    );

    rt->DrawBitmap(bitmap.Get(), destRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, srcRect);
}

// Blit2DCenteredZoom — renders a 2D image with a center-cropped zoom.
// At zoomFactor 0.0 the full image is shown; at 0.75 only the centre 25% (per axis) is shown, scaled to fill the dest rect.
void DX11Renderer::Blit2DCenteredZoom(BlitObj2DIndexType iIndex, int iDestX, int iDestY, int iDestW, int iDestH, float zoomFactor)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (int(iIndex) < 0 || int(iIndex) >= MAX_TEXTURE_BUFFERS) return;

    ComPtr<ID2D1Bitmap>       bitmap = m_d2dTextures[int(iIndex)];
    ComPtr<ID2D1RenderTarget> rt     = m_d2dRenderTarget;
    if (!bitmap || !rt) return;

    // Clamp zoom factor to valid range (0.0–0.75)
    float z = std::clamp(zoomFactor, 0.0f, 0.75f);

    D2D1_SIZE_F sz = bitmap->GetSize();
    float srcW  = sz.width  * (1.0f - z);                                  // Cropped source width
    float srcH  = sz.height * (1.0f - z);                                  // Cropped source height
    float srcX  = (sz.width  - srcW) * 0.5f;                              // Centre-aligned source X
    float srcY  = (sz.height - srcH) * 0.5f;                              // Centre-aligned source Y

    D2D1_RECT_F srcRect  = D2D1::RectF(srcX, srcY, srcX + srcW, srcY + srcH);
    D2D1_RECT_F destRect = D2D1::RectF(
        static_cast<float>(iDestX),
        static_cast<float>(iDestY),
        static_cast<float>(iDestX + iDestW),
        static_cast<float>(iDestY + iDestH)
    );

    rt->DrawBitmap(bitmap.Get(), destRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, srcRect);
}

// This call is handy for tiled image scrolling.
void DX11Renderer::Blit2DWrappedObjectAtOffset(
    BlitObj2DIndexType iIndex,
    int iBlitX,
    int iBlitY,
    int iXOffset,
    int iYOffset,
    int iTileSizeX,
    int iTileSizeY)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (int(iIndex) < 0 || int(iIndex) >= MAX_TEXTURE_BUFFERS) return;

    ComPtr<ID2D1Bitmap>       bitmap = m_d2dTextures[int(iIndex)];
    ComPtr<ID2D1RenderTarget> rt     = m_d2dRenderTarget;
    if (!bitmap || !rt) return;

    D2D1_SIZE_F bmpSize = bitmap->GetSize();
    int bmpW = static_cast<int>(bmpSize.width);
    int bmpH = static_cast<int>(bmpSize.height);

    if (bmpW <= 0 || bmpH <= 0) return;

    // Normalize offsets to wrap within source image bounds
    iXOffset = ((iXOffset % bmpW) + bmpW) % bmpW;
    iYOffset = ((iYOffset % bmpH) + bmpH) % bmpH;

    // First tile region (from offset to edge)
    int srcW1 = bmpW - iXOffset;
    int srcH1 = bmpH - iYOffset;

    // Corresponding dest size based on full stretch
    float scaleX = static_cast<float>(iTileSizeX) / bmpW;
    float scaleY = static_cast<float>(iTileSizeY) / bmpH;

    int destW1 = static_cast<int>(srcW1 * scaleX);
    int destH1 = static_cast<int>(srcH1 * scaleY);

    // Always render all 4 possible tiles
    // Part 1: Bottom-right (main part)
    D2D1_RECT_F src1 = D2D1::RectF((float)iXOffset, (float)iYOffset, (float)bmpW, (float)bmpH);
    D2D1_RECT_F dest1 = D2D1::RectF((float)iBlitX, (float)iBlitY, (float)(iBlitX + destW1), (float)(iBlitY + destH1));
    rt->DrawBitmap(bitmap.Get(), dest1, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src1);

    // Part 2: Bottom-left (wrap X)
    if (destW1 < iTileSizeX)
    {
        int wrapW = iTileSizeX - destW1;
        D2D1_RECT_F src2 = D2D1::RectF(0, (float)iYOffset, (float)(bmpW - srcW1), (float)bmpH);
        D2D1_RECT_F dest2 = D2D1::RectF((float)(iBlitX + destW1), (float)iBlitY, (float)(iBlitX + iTileSizeX), (float)(iBlitY + destH1));
        rt->DrawBitmap(bitmap.Get(), dest2, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src2);
    }

    // Part 3: Top-right (wrap Y)
    if (destH1 < iTileSizeY)
    {
        int wrapH = iTileSizeY - destH1;
        D2D1_RECT_F src3 = D2D1::RectF((float)iXOffset, 0, (float)bmpW, (float)(bmpH - srcH1));
        D2D1_RECT_F dest3 = D2D1::RectF((float)iBlitX, (float)(iBlitY + destH1), (float)(iBlitX + destW1), (float)(iBlitY + iTileSizeY));
        rt->DrawBitmap(bitmap.Get(), dest3, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src3);
    }

    // Part 4: Top-left corner (wrap X and Y)
    if (destW1 < iTileSizeX && destH1 < iTileSizeY)
    {
        D2D1_RECT_F src4 = D2D1::RectF(0, 0, (float)(bmpW - srcW1), (float)(bmpH - srcH1));
        D2D1_RECT_F dest4 = D2D1::RectF((float)(iBlitX + destW1), (float)(iBlitY + destH1), (float)(iBlitX + iTileSizeX), (float)(iBlitY + iTileSizeY));
        rt->DrawBitmap(bitmap.Get(), dest4, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src4);
    }
}

// Blits one tile out of a tileset atlas image, selected by tileIndex (0-based, row-major).
// Tiles-per-row is derived from the atlas bitmap width / iTileSizeX.
void DX11Renderer::Blit2DAtlasTile(BlitObj2DIndexType iIndex, int iTileIndex, int iTileSizeX, int iTileSizeY, int iDestX, int iDestY)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (int(iIndex) < 0 || int(iIndex) >= MAX_TEXTURE_BUFFERS) return;
    if (iTileIndex < 0 || iTileSizeX <= 0 || iTileSizeY <= 0) return;

    ComPtr<ID2D1Bitmap>       bitmap = m_d2dTextures[int(iIndex)];
    ComPtr<ID2D1RenderTarget> rt     = m_d2dRenderTarget;
    if (!bitmap || !rt) return;

    D2D1_SIZE_F bmpSize = bitmap->GetSize();
    int bmpW = static_cast<int>(bmpSize.width);
    int bmpH = static_cast<int>(bmpSize.height);
    if (bmpW <= 0 || bmpH <= 0) return;

    int tilesPerRow = bmpW / iTileSizeX;
    int tilesPerCol = bmpH / iTileSizeY;
    if (tilesPerRow <= 0 || tilesPerCol <= 0) return;

    int tileCol = iTileIndex % tilesPerRow;
    int tileRow = iTileIndex / tilesPerRow;
    if (tileRow >= tilesPerCol) return;                                        // Out-of-range index — guard against corrupt map data

    int srcX = tileCol * iTileSizeX;
    int srcY = tileRow * iTileSizeY;

    D2D1_RECT_F src  = D2D1::RectF((float)srcX, (float)srcY, (float)(srcX + iTileSizeX), (float)(srcY + iTileSizeY));
    D2D1_RECT_F dest = D2D1::RectF((float)iDestX, (float)iDestY, (float)(iDestX + iTileSizeX), (float)(iDestY + iTileSizeY));
    rt->DrawBitmap(bitmap.Get(), dest, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src);
}

// Stretches the image to iWidth x iHeight while shifting its sampled content HORIZONTALLY by
// scrollFraction * bitmap-width pixels, wrapping around the bitmap width, so the image's own
// colour banding appears to travel sideways across the fixed destination rect. Drawn as two
// DrawBitmap calls (right part of the source at the left of the dest, wrapped left part after
// it). reverseDirection=false travels left->right, true travels right->left.
void DX11Renderer::Blit2DScrollingObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float scrollFraction, bool reverseDirection)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (int(iIndex) < 0 || int(iIndex) >= MAX_TEXTURE_BUFFERS) return;

    ComPtr<ID2D1Bitmap>       bitmap = m_d2dTextures[int(iIndex)];
    ComPtr<ID2D1RenderTarget> rt     = m_d2dRenderTarget;
    if (!bitmap || !rt) return;

    D2D1_SIZE_F bmpSize = bitmap->GetSize();
    int bmpW = static_cast<int>(bmpSize.width);
    int bmpH = static_cast<int>(bmpSize.height);
    if (bmpW <= 0 || bmpH <= 0 || iWidth <= 0 || iHeight <= 0) return;

    float wrappedFrac = scrollFraction - std::floor(scrollFraction);
    // xOffFrac is the fraction of the source width sampled at the destination's LEFT edge.
    float xOffFrac = reverseDirection ? wrappedFrac : (1.0f - wrappedFrac);
    xOffFrac -= std::floor(xOffFrac);
    int xOff = static_cast<int>(xOffFrac * static_cast<float>(bmpW));

    int srcW1 = bmpW - xOff;
    float scaleX = static_cast<float>(iWidth) / static_cast<float>(bmpW);
    int destW1 = static_cast<int>(srcW1 * scaleX);

    // Part 1: source columns [xOff, bmpW) drawn at the left of the destination rect
    D2D1_RECT_F src1  = D2D1::RectF((float)xOff, 0.0f, (float)bmpW, (float)bmpH);
    D2D1_RECT_F dest1 = D2D1::RectF((float)iX, (float)iY, (float)(iX + destW1), (float)(iY + iHeight));
    rt->DrawBitmap(bitmap.Get(), dest1, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src1);

    // Part 2: wrapped source columns [0, xOff) drawn to the right of part 1, filling the remainder
    if (destW1 < iWidth)
    {
        D2D1_RECT_F src2  = D2D1::RectF(0.0f, 0.0f, (float)xOff, (float)bmpH);
        D2D1_RECT_F dest2 = D2D1::RectF((float)(iX + destW1), (float)iY, (float)(iX + iWidth), (float)(iY + iHeight));
        rt->DrawBitmap(bitmap.Get(), dest2, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src2);
    }
}

void DX11Renderer::Cleanup() {
    // Prevent double-cleanup which can cause use-after-free on COM resources.
    if (bHasCleanedUp) {
        return;
    }

    // Mark engine shutdown intent as early as possible so threads can exit their loops.
    threadManager.threadVars.bIsShuttingDown.store(true);

    // Acquire an exclusive shutdown lock so no other code can manipulate DirectX resources during cleanup.
    ThreadLockHelper shutdownLock(threadManager, "exclusive_renderer_shutdown", 5000);
    if (!shutdownLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_CRITICAL, L"[RENDERER] Cleanup() - Failed to acquire exclusive shutdown lock");
        return;
    }

    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] Cleanup() - Beginning safe shutdown sequence");
    #endif

    // Ensure the renderer thread is paused and no frame is currently in-flight.
    #if defined(RENDERER_IS_THREAD)
        try {
            WaitToFinishThenPauseThread();                              // Safely pause renderer thread and flush GPU work
        }
        catch (...) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] Cleanup() - Exception while pausing renderer thread");
        }
    #endif

    // Request the loader thread to stop first, then join it via ThreadManager to avoid detach races.
    try {
        threadManager.StopThread(THREAD_LOADER);                        // Request loader stop
        threadManager.TerminateThread(THREAD_LOADER);                   // Join loader thread safely
    }
    catch (...) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] Cleanup() - Exception while terminating loader thread");
    }

    // Request the renderer thread to stop and join it next.
    #if defined(RENDERER_IS_THREAD)
        try {
            threadManager.StopThread(THREAD_RENDERER);                  // Request render stop
            threadManager.TerminateThread(THREAD_RENDERER);             // Join render thread safely
        }
        catch (...) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] Cleanup() - Exception while terminating renderer thread");
        }
    #endif

    // From this point forward, no engine threads should be touching DirectX objects.
    // Take the render mutex to protect against any stray access in non-threaded code paths.
    {
        std::lock_guard<std::mutex> renderGuard(s_renderMutex);

        // If we still have a context, unbind everything to release references to swap chain buffers.
        if (m_d3dContext) {
            ID3D11RenderTargetView* nullRTV[1] = { nullptr };           // Null RTV binding array
            ID3D11ShaderResourceView* nullSRV[16] = { nullptr };        // Null SRV array for unbinding
            ID3D11Buffer* nullVB[1] = { nullptr };                      // Null vertex buffer
            UINT nullStride = 0;                                        // Null stride
            UINT nullOffset = 0;                                        // Null offset

            // Unbind render targets.
            m_d3dContext->OMSetRenderTargets(1, nullRTV, nullptr);

            // Unbind shader resources to remove texture references.
            m_d3dContext->PSSetShaderResources(0, 16, nullSRV);
            m_d3dContext->VSSetShaderResources(0, 16, nullSRV);

            // Unbind input assembler buffers.
            m_d3dContext->IASetVertexBuffers(0, 1, nullVB, &nullStride, &nullOffset);
            m_d3dContext->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);

            // Clear state and flush to ensure the driver releases internal references.
            m_d3dContext->ClearState();
            m_d3dContext->Flush();
        }

        // Release our 2D textures.
        for (int i = 0; i < MAX_TEXTURE_BUFFERS; i++) {
            m_d2dTextures[i].Reset();
            m_d2dTextures[i] = nullptr;
        }

        // Release our 3D textures.
        for (int i = 0; i < MAX_TEXTURE_BUFFERS_3D; i++) {
            m_d3dTextures[i].Reset();
            m_d3dTextures[i] = nullptr;
        }

        // Release Direct2D and related resources.
        m_pixelBrush.Reset();
        m_videoBitmap.Reset();
        m_videoStagingTex.Reset(); m_videoStagingW = 0; m_videoStagingH = 0;
        m_quadTexVB.Reset();
        m_quadRectVB.Reset();
        InvalidateTextFormatCache();
        m_d2dDevice.Reset();
        m_d2dContext.Reset();
        m_insetCopy.Reset();
        m_d2dRenderTarget.Reset();
        m_dwriteFactory.Reset();
        m_d2dFactory.Reset();

        // Release Direct3D render target and depth resources.
        m_renderTargetView.Reset();
        m_anglePresentRTV.Reset();                                              // Render Angle: real back buffer ref must go before ResizeBuffers
        m_depthStencilView.Reset();
        m_depthStencilBuffer.Reset();
        m_msaaRTV.Reset();
        m_msaaColorTex.Reset();
        m_msaaBgSRV.Reset();
        m_msaaBgTex.Reset();
        m_msaaBlitVS.Reset();
        m_msaaBlitPS.Reset();
        m_msaaBlitDS.Reset();
        m_msaaBlitRS.Reset();
        Gpu2DRelease();

        // Release pipeline state objects and constant buffers.
        m_wireframeState.Reset();
        m_globalLightBuffer.Reset();
        m_cameraConstantBuffer.Reset();
        ReleaseShadowResources();
        ReleaseReflectionResources();
        ReleasePlanarResources();

        // Only ever included during development debugging.
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG) && defined(_DEBUG_RENDER_WIREFRAME_)
            m_wireframeState.Reset();
        #endif

        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG) && defined(_DEBUG_PIXSHADER_)
            m_debugBuffer.Reset();
        #endif

        // DXGI mandates SetFullscreenState(FALSE) before swap chain release when in exclusive fullscreen.
        // Skipping this leaves the display locked at the exclusive resolution until the next reboot.
        if (m_isExclusiveFullscreen && m_swapChain) {
            m_swapChain->SetFullscreenState(FALSE, nullptr);
            m_isExclusiveFullscreen = false;
            if (m_originalDesktopMode.dmSize > 0)
                ChangeDisplaySettingsEx(nullptr, &m_originalDesktopMode, nullptr, 0, nullptr);
        }

        // Release swap chain last, then device context and device.
        m_swapChain.Reset();
        m_d3dContext.Reset();
        m_d3dDevice.Reset();
    }

    // Restore OS cursor state.
    sysUtils.EnableMouseCursor();

    // Update base renderer state flags.
    bIsInitialized.store(false);
    bIsDestroyed.store(true);
    Renderer::bHasCleanedUp.store(true);

    // Update DX11Renderer local cleanup guard.
    bHasCleanedUp = true;

    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] Cleanup() - Completed safe shutdown sequence");
    #endif
}


//-----------------------------------------
// Device Management
//-----------------------------------------
void DX11Renderer::CreateDeviceAndSwapChain(HWND hwnd) {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    #ifdef _DEBUG
        flags |= D3D11_CREATE_DEVICE_DEBUG;
    #endif

    adapter = SelectBestAdapter();

    D3D_FEATURE_LEVEL featureLevels[] = { D3D_FEATURE_LEVEL_11_0 };
    D3D_FEATURE_LEVEL selectedFeatureLevel = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = D3D11CreateDevice(
        adapter.Get(),                // Adapter chosen above
        D3D_DRIVER_TYPE_UNKNOWN,      // Must use UNKNOWN when providing adapter
        nullptr,
        flags,
        featureLevels,
        ARRAYSIZE(featureLevels),
        D3D11_SDK_VERSION,
        &m_d3dDevice,
        &selectedFeatureLevel,
        &m_d3dContext
    );
	if (FAILED(hr)) throw std::runtime_error("CRITICAL: Failed to create D3D11 device");

    // Enable D3D11 immediate-context multi-thread protection at device creation time.
    // The loader thread (LoaderTaskThread) accesses D3D11 resources concurrently with
    // the render thread from SCENE_INTRO onward — before OpenMovie() is ever called.
    // Without this, the D3D11 debug layer (D3D11_3SDKLayers.dll) raises SEH 0x87D
    // ("same time" concurrent context access) as soon as any two threads touch the
    // immediate context simultaneously, even if D2D's MULTI_THREADED factory serialises
    // its own internal calls. Must be set before any loader thread activity, not deferred.
    {
        ComPtr<ID3D10Multithread> pMultithread;
        if (SUCCEEDED(m_d3dDevice.As(&pMultithread)))
        {
            pMultithread->SetMultithreadProtected(TRUE);
            debug.logLevelMessage(LogLevel::LOG_INFO, L"D3D11 immediate-context multi-thread protection enabled at device creation");
        }
    }

    // Swap chain setup
    ComPtr<IDXGIDevice> dxgiDevice;
    hr = m_d3dDevice.As(&dxgiDevice);
    if (FAILED(hr)) throw std::runtime_error("CRITICAL: Failed to retrieve DXGI device");

    ComPtr<IDXGIAdapter> dxgiAdapter;
    hr = dxgiDevice->GetAdapter(&dxgiAdapter);
    if (FAILED(hr)) throw std::runtime_error("CRITICAL: Failed to get DXGI adapter");

    // GPU capability detection — same fields logged by DX12 for parity
    {
        DXGI_ADAPTER_DESC adDesc{};
        if (SUCCEEDED(dxgiAdapter->GetDesc(&adDesc)))
        {
            m_dedicatedVRAMMB   = static_cast<UINT64>(adDesc.DedicatedVideoMemory / (1024 * 1024));
            m_sharedSystemMemMB = static_cast<UINT64>(adDesc.SharedSystemMemory   / (1024 * 1024));
            m_isUMA             = (m_dedicatedVRAMMB == 0);
            m_isLowEndGPU       = (m_dedicatedVRAMMB < 2048 || m_isUMA);
            std::wstring gpuName(adDesc.Description, adDesc.Description + wcslen(adDesc.Description));
            debug.logDebugMessage(LogLevel::LOG_INFO,
                L"DX11Renderer: GPU Caps: %s, VRAM: %llu MB, Shared: %llu MB, UMA: %s, LowEnd: %s",
                gpuName.c_str(), m_dedicatedVRAMMB, m_sharedSystemMemMB,
                m_isUMA ? L"Yes" : L"No", m_isLowEndGPU ? L"Yes" : L"No");
            if (m_isLowEndGPU)
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"DX11Renderer: Low-end GPU detected — reduced VRAM or integrated/UMA architecture.");
        }
    }

    ComPtr<IDXGIFactory2> dxgiFactory;
    hr = dxgiAdapter->GetParent(IID_PPV_ARGS(&dxgiFactory));
    if (FAILED(hr)) throw std::runtime_error("CRITICAL: Failed to get DXGI factory");

    DXGI_SWAP_CHAIN_DESC1 swapDesc = {};
    swapDesc.Width = 0; // Automatic sizing
    swapDesc.Height = 0;
    swapDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    // The flip-model swap chain below only accepts 1 sample (a multisampled flip swap chain makes
    // CreateSwapChainForHwnd fail), so the back buffer is always single-sample here.
    // MSAA is done with an offscreen multisampled target resolved into this back buffer (see CreateMsaaTargets).
    swapDesc.SampleDesc.Count = 1;
    swapDesc.SampleDesc.Quality = 0;
    swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapDesc.BufferCount = config.myConfig.buffering ? 3 : 2;   // 3=triple / 2=double per config
    swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
//    swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    swapDesc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    swapDesc.Scaling = DXGI_SCALING_STRETCH;
    swapDesc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;  // Required: lets ResizeTarget actually switch the display mode in exclusive fullscreen

    hr = dxgiFactory->CreateSwapChainForHwnd(
        m_d3dDevice.Get(),
        hwnd,
        &swapDesc,
        nullptr,
        nullptr,
        &m_swapChain
    );
    if (FAILED(hr)) throw std::runtime_error("CRITICAL: Failed to create swap chain");
}

void DX11Renderer::CreateDirect2DResources() {
    // D2D factory
    D2D1_FACTORY_OPTIONS options = {};
    #ifdef _DEBUG
        options.debugLevel = D2D1_DEBUG_LEVEL_INFORMATION;
    #endif

    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory1), &options, reinterpret_cast<void**>(m_d2dFactory.ReleaseAndGetAddressOf()));
    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to create D2D1Factory1");
        ThrowError("Failed to create D2D1Factory1");
    }

    // DWrite factory
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(m_dwriteFactory.ReleaseAndGetAddressOf()));
    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to create DWriteFactory");
        ThrowError("Failed to create DWriteFactory");
    }

    // Obtain DXGI device from Direct3D device
    ComPtr<IDXGIDevice> dxgiDevice;
    hr = m_d3dDevice.As(&dxgiDevice);
    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to get IDXGIDevice from Direct3D device");
        ThrowError("Failed to get IDXGIDevice from Direct3D device");
    }

    // Use D2D1CreateDevice for compatibility
    hr = D2D1CreateDevice(dxgiDevice.Get(), nullptr, &m_d2dDevice);
    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to create Direct2D device");
        ThrowError("Failed to create Direct2D device");
    }

    // Create Direct2D device context
    hr = m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dContext);
    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to create Direct2D device context");
        ThrowError("Failed to create Direct2D device context");
    }

    // Obtain DXGI surface from swap chain
    // Render Angle: D2D draws into the canvas (not the swap-chain buffer) while an angle is latched.
    ComPtr<IDXGISurface1> dxgiSurface;
    {
        ComPtr<ID3D11Texture2D> frameTex;
        hr = GetFrameBuffer(frameTex);
        if (SUCCEEDED(hr)) hr = frameTex.As(&dxgiSurface);
    }
    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to get DXGI surface from swap chain");
        ThrowError("Failed to get DXGI surface from swap chain");
    }

    // Create Direct2D render target from DXGI surface
    ComPtr<ID2D1RenderTarget> d2dRenderTarget;
    D2D1_RENDER_TARGET_PROPERTIES renderTargetProperties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, // Default render target type
        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED),          // Pixel format
        0, // Default DPI for X
        0, // Default DPI for Y
        D2D1_RENDER_TARGET_USAGE_NONE, // No special usage
        D2D1_FEATURE_LEVEL_DEFAULT // Default feature level
    );

    // Create the Direct2D render target from the DXGI surface
    hr = m_d2dFactory->CreateDxgiSurfaceRenderTarget(
        dxgiSurface.Get(),                                                              // DXGI surface
        &renderTargetProperties,                                                        // Render target properties
        &d2dRenderTarget                                                                // Output render target
    );

    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to create Direct2D render target from DXGI surface");
        ThrowError("Failed to create Direct2D render target from DXGI surface");
        return;
    }

    // Store the render target
    m_d2dRenderTarget = d2dRenderTarget;

    // Log success
    debug.logLevelMessage(LogLevel::LOG_INFO, L"Direct2D render target created successfully");
}

//-----------------------------------------
// Rendering Operations
//-----------------------------------------
XMFLOAT4 DX11Renderer::ConvertColor(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return {
        r / 255.0f,
        g / 255.0f,
        b / 255.0f,
        a / 255.0f
    };
}

float DX11Renderer::GetCharacterWidth(wchar_t character, float FontSize) {
    if (!m_dwriteFactory) { ThrowError("DirectWrite factory is not initialized."); return 0.0f; }

    IDWriteTextFormat* fmt = GetOrCreateTextFormat(FontName, FontSize);
    if (!fmt) { ThrowError("Failed to get text format for character width."); return 0.0f; }

    ComPtr<IDWriteTextLayout> textLayout;
    HRESULT hr = m_dwriteFactory->CreateTextLayout(&character, 1, fmt, 1000.0f, 1000.0f, &textLayout);
    if (FAILED(hr)) { ThrowError("Failed to create text layout for character width."); return 0.0f; }

    DWRITE_TEXT_METRICS textMetrics;
    if (FAILED(textLayout->GetMetrics(&textMetrics))) { ThrowError("Failed to get text metrics."); return 0.0f; }
    // widthIncludingTrailingWhitespace, not width — DWRITE_TEXT_METRICS::width excludes
    // trailing whitespace, and since this layout holds exactly one character, a lone space
    // is always "trailing" and would otherwise measure as ~0, throwing off cursor placement
    // for every space in the string (e.g. the console command line).
    return textMetrics.widthIncludingTrailingWhitespace;
}

float DX11Renderer::GetCharacterWidth(wchar_t character, float FontSize, bool bold) {
    if (!m_dwriteFactory) { ThrowError("DirectWrite factory is not initialized."); return 0.0f; }
    auto weight = bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
    IDWriteTextFormat* fmt = GetOrCreateTextFormat(FontName, FontSize, weight);
    if (!fmt) { ThrowError("Failed to get text format for character width."); return 0.0f; }
    ComPtr<IDWriteTextLayout> textLayout;
    HRESULT hr = m_dwriteFactory->CreateTextLayout(&character, 1, fmt, 1000.0f, 1000.0f, &textLayout);
    if (FAILED(hr)) { ThrowError("Failed to create text layout for character width."); return 0.0f; }
    DWRITE_TEXT_METRICS textMetrics;
    if (FAILED(textLayout->GetMetrics(&textMetrics))) { ThrowError("Failed to get text metrics."); return 0.0f; }
    return textMetrics.widthIncludingTrailingWhitespace; // see note above re. trailing-whitespace exclusion
}

float DX11Renderer::GetCharacterWidth(wchar_t character, float FontSize, const std::wstring& fontName) {
    if (!m_dwriteFactory) { ThrowError("DirectWrite factory is not initialized."); return 0.0f; }

    IDWriteTextFormat* fmt = GetOrCreateTextFormat(fontName.c_str(), FontSize);
    if (!fmt) { ThrowError("Failed to get text format for character width with custom font."); return 0.0f; }

    ComPtr<IDWriteTextLayout> textLayout;
    HRESULT hr = m_dwriteFactory->CreateTextLayout(
        &character, 1, fmt, 1000.0f, 1000.0f, &textLayout
    );

    // Check if text layout creation was successful
    if (FAILED(hr)) {
        ThrowError("Failed to create text layout for character width calculation with custom font.");
        return 0.0f;
    }

    // Get the metrics of the text layout
    DWRITE_TEXT_METRICS textMetrics;
    hr = textLayout->GetMetrics(&textMetrics);
    if (FAILED(hr)) {
        ThrowError("Failed to get text metrics for character width calculation with custom font.");
        return 0.0f;
    }

    // Return the width of the character using the specified font
    return textMetrics.widthIncludingTrailingWhitespace; // see note above re. trailing-whitespace exclusion
}

float DX11Renderer::CalculateTextWidth(const std::wstring& text, float FontSize, float containerWidth)
{
    if (!m_dwriteFactory) { ThrowError("DirectWrite factory is not initialized."); return 0.0f; }

    IDWriteTextFormat* fmt = GetOrCreateTextFormat(FontName, FontSize);
    if (!fmt) { ThrowError("Failed to get text format for width calculation."); return 0.0f; }

    ComPtr<IDWriteTextLayout> textLayout;
    HRESULT hr = m_dwriteFactory->CreateTextLayout(
        text.c_str(), static_cast<UINT32>(text.length()), fmt, containerWidth, 1000.0f, &textLayout);
    if (FAILED(hr)) { ThrowError("Failed to create text layout for width calculation."); return 0.0f; }

    DWRITE_TEXT_METRICS textMetrics;
    if (FAILED(textLayout->GetMetrics(&textMetrics))) { ThrowError("Failed to get text metrics."); return 0.0f; }

    float centerX = (containerWidth - textMetrics.width) / 2.0f;
    return (centerX < 0.0f) ? 0.0f : centerX;
}

float DX11Renderer::CalculateTextHeight(const std::wstring& text, float FontSize, float containerHeight) {
    if (!m_dwriteFactory) { ThrowError("DirectWrite factory is not initialized."); return 0.0f; }

    IDWriteTextFormat* fmt = GetOrCreateTextFormat(FontName, FontSize);
    if (!fmt) { ThrowError("Failed to get text format for height calculation."); return 0.0f; }

    ComPtr<IDWriteTextLayout> textLayout;
    HRESULT hr = m_dwriteFactory->CreateTextLayout(
        text.c_str(), static_cast<UINT32>(text.length()), fmt, 1000.0f, 1000.0f, &textLayout);
    if (FAILED(hr)) { ThrowError("Failed to create text layout for height calculation."); return 0.0f; }

    DWRITE_TEXT_METRICS textMetrics;
    if (FAILED(textLayout->GetMetrics(&textMetrics))) { ThrowError("Failed to get text metrics."); return 0.0f; }

    return textMetrics.height;
}

void DX11Renderer::DrawRectangle(const Vector2& position, const Vector2& size, const MyColor& color, bool is2D) {
#ifdef RENDERER_IS_THREAD
    std::lock_guard<std::mutex> lock(s_renderMutex);
#endif
    if (is2D) {
        if (m_gpu2d) { Gpu2DRectangle(position, size, color); return; }
        if (!m_d2dRenderTarget) return;
        DirectX::XMFLOAT4 c = ConvertColor(color.r, color.g, color.b, color.a);
        if (!m_pixelBrush)
            m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(c.x, c.y, c.z, c.w), &m_pixelBrush);
        else
            m_pixelBrush->SetColor(D2D1::ColorF(c.x, c.y, c.z, c.w));
        m_d2dRenderTarget->FillRectangle(
            D2D1::RectF(position.x, position.y, position.x + size.x, position.y + size.y),
            m_pixelBrush.Get());
    }
    else {
        if (!m_quadRectVB) return;
        struct Vertex { DirectX::XMFLOAT3 pos; DirectX::XMFLOAT4 color; };
        DirectX::XMFLOAT4 c = ConvertColor(color.r, color.g, color.b, color.a);
        Vertex vertices[] = {
            { { position.x,          position.y,          0.0f }, c },
            { { position.x + size.x, position.y,          0.0f }, c },
            { { position.x + size.x, position.y + size.y, 0.0f }, c },
            { { position.x,          position.y + size.y, 0.0f }, c }
        };

        D3D11_MAPPED_SUBRESOURCE ms = {};
        if (FAILED(m_d3dContext->Map(m_quadRectVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
        MemoryCopy(vertices, ms.pData, sizeof(vertices));
        m_d3dContext->Unmap(m_quadRectVB.Get(), 0);

        UINT stride = sizeof(Vertex), offset = 0;
        m_d3dContext->IASetVertexBuffers(0, 1, m_quadRectVB.GetAddressOf(), &stride, &offset);
        m_d3dContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_d3dContext->Draw(4, 0);
    }
}

void DX11Renderer::DrawCircle(const Vector2& center, float radius, const MyColor& color, bool filled) {
    if (m_gpu2d) { Gpu2DEllipse(center.x, center.y, radius, radius, 0.0f, color, filled); return; }
    if (!m_d2dRenderTarget) return;
    float fr = color.r / 255.0f, fg = color.g / 255.0f, fb = color.b / 255.0f, fa = color.a / 255.0f;
    if (!m_pixelBrush)                                                       // the shared brush: recolouring it is far cheaper than creating a COM brush for every circle
        m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(fr, fg, fb, fa), &m_pixelBrush);
    else
        m_pixelBrush->SetColor(D2D1::ColorF(fr, fg, fb, fa));
    if (!m_pixelBrush) return;
    D2D1_ELLIPSE ellipse = D2D1::Ellipse(D2D1::Point2F(center.x, center.y), radius, radius);
    const D2D1_ANTIALIAS_MODE prevAA = m_d2dRenderTarget->GetAntialiasMode();
    m_d2dRenderTarget->SetAntialiasMode(VectorAAEnabled() ? D2D1_ANTIALIAS_MODE_PER_PRIMITIVE : D2D1_ANTIALIAS_MODE_ALIASED);       // Video settings: Anti-Aliasing (VectorAA.h)
    if (filled) m_d2dRenderTarget->FillEllipse(ellipse, m_pixelBrush.Get());
    else        m_d2dRenderTarget->DrawEllipse(ellipse, m_pixelBrush.Get());
    m_d2dRenderTarget->SetAntialiasMode(prevAA);
}

// Native filled convex polygon: one D2D path geometry, filled with the shared pixel brush.
// Antialiasing is switched off for the fill so neighbouring faces of a mesh meet without the
// background-coloured seams that per-edge AA would leave between them.
void DX11Renderer::DrawFilledPolygon(const Vector2* points, int count, const MyColor& color) {
    if (m_gpu2d) { Gpu2DPolygon(points, count, color); return; }
    if (!points || count < 3 || !m_d2dRenderTarget || !m_d2dFactory) return;
    if (count > 32) count = 32;                                              // fixed stack buffer; faces are small convex polys

    ComPtr<ID2D1PathGeometry> pathGeometry;
    if (FAILED(m_d2dFactory->CreatePathGeometry(&pathGeometry)) || !pathGeometry) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(pathGeometry->Open(&sink)) || !sink) return;

    D2D1_POINT_2F pts[32];
    for (int i = 0; i < count; ++i) pts[i] = D2D1::Point2F(points[i].x, points[i].y);
    sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLines(pts + 1, static_cast<UINT32>(count - 1));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return;

    DirectX::XMFLOAT4 c = ConvertColor(color.r, color.g, color.b, color.a);
    if (!m_pixelBrush)
        m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(c.x, c.y, c.z, c.w), &m_pixelBrush);
    else
        m_pixelBrush->SetColor(D2D1::ColorF(c.x, c.y, c.z, c.w));
    if (!m_pixelBrush) return;

    const D2D1_ANTIALIAS_MODE previousAA = m_d2dRenderTarget->GetAntialiasMode();
    m_d2dRenderTarget->SetAntialiasMode(VectorAAEnabled() ? D2D1_ANTIALIAS_MODE_PER_PRIMITIVE : D2D1_ANTIALIAS_MODE_ALIASED);       // the Video settings' Anti-Aliasing (see VectorAA.h)
    m_d2dRenderTarget->FillGeometry(pathGeometry.Get(), m_pixelBrush.Get());
    if (const float seam = VectorSeamStroke()) m_d2dRenderTarget->DrawGeometry(pathGeometry.Get(), m_pixelBrush.Get(), seam);        // MSAA level: a hairline in the fill colour covers the seams AA would open between faces
    m_d2dRenderTarget->SetAntialiasMode(previousAA);
}

// Batched fill: all polygons share one colour, so they become ONE path geometry (many figures) and ONE FillGeometry.
// A native ellipse fill (no path geometry): rotated through the render target's transform, which is restored afterwards.
void DX11Renderer::DrawFilledEllipse(float cx, float cy, float rx, float ry, float rotRad, const MyColor& color, int) {
    if (m_gpu2d) { Gpu2DEllipse(cx, cy, rx, ry, rotRad, color, true); return; }
    if (!m_d2dRenderTarget) return;
    DirectX::XMFLOAT4 c = ConvertColor(color.r, color.g, color.b, color.a);
    if (!m_pixelBrush)
        m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(c.x, c.y, c.z, c.w), &m_pixelBrush);
    else
        m_pixelBrush->SetColor(D2D1::ColorF(c.x, c.y, c.z, c.w));
    if (!m_pixelBrush) return;
    const bool rotated = (rotRad > 0.0005f || rotRad < -0.0005f);
    D2D1_MATRIX_3X2_F old = D2D1::Matrix3x2F::Identity();
    if (rotated)
    {
        m_d2dRenderTarget->GetTransform(&old);
        m_d2dRenderTarget->SetTransform(D2D1::Matrix3x2F::Rotation(rotRad * 57.2957795f, D2D1::Point2F(cx, cy)) * old);
    }
    const D2D1_ANTIALIAS_MODE prevAA = m_d2dRenderTarget->GetAntialiasMode();
    m_d2dRenderTarget->SetAntialiasMode(VectorAAEnabled() ? D2D1_ANTIALIAS_MODE_PER_PRIMITIVE : D2D1_ANTIALIAS_MODE_ALIASED);
    m_d2dRenderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), m_pixelBrush.Get());
    m_d2dRenderTarget->SetAntialiasMode(prevAA);
    if (rotated) m_d2dRenderTarget->SetTransform(old);
}

void DX11Renderer::DrawFilledPolygonBatch(const Vector2* const* polys, const int* counts, int n, const MyColor& color) {
    if (m_gpu2d) { if (polys && counts) for (int i = 0; i < n; ++i) Gpu2DPolygon(polys[i], counts[i], color); return; }
    if (!polys || !counts || n <= 0 || !m_d2dRenderTarget || !m_d2dFactory) return;
    ComPtr<ID2D1PathGeometry> pathGeometry;
    if (FAILED(m_d2dFactory->CreatePathGeometry(&pathGeometry)) || !pathGeometry) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(pathGeometry->Open(&sink)) || !sink) return;
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);                               // overlapping figures of equal winding are UNIONED
    D2D1_POINT_2F pts[32];
    int figures = 0;
    for (int i = 0; i < n; ++i)
    {
        int c = counts[i];
        const Vector2* p = polys[i];
        if (c < 3 || !p) continue;
        if (c > 32) c = 32;
        float area = 0.0f;                                                   // signed area: normalise every figure to one winding,
        for (int k = 0; k < c; ++k) { const Vector2& a = p[k]; const Vector2& b = p[(k + 1) % c]; area += a.x * b.y - b.x * a.y; }
        for (int k = 0; k < c; ++k)                                          // otherwise a figure and its mirror image would cancel
        {
            const Vector2& q = (area >= 0.0f) ? p[k] : p[c - 1 - k];
            pts[k] = D2D1::Point2F(q.x, q.y);
        }
        sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLines(pts + 1, static_cast<UINT32>(c - 1));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        ++figures;
    }
    if (FAILED(sink->Close()) || figures == 0) return;

    DirectX::XMFLOAT4 c = ConvertColor(color.r, color.g, color.b, color.a);
    if (!m_pixelBrush)
        m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(c.x, c.y, c.z, c.w), &m_pixelBrush);
    else
        m_pixelBrush->SetColor(D2D1::ColorF(c.x, c.y, c.z, c.w));
    if (!m_pixelBrush) return;

    const D2D1_ANTIALIAS_MODE previousAA = m_d2dRenderTarget->GetAntialiasMode();
    m_d2dRenderTarget->SetAntialiasMode(VectorAAEnabled() ? D2D1_ANTIALIAS_MODE_PER_PRIMITIVE : D2D1_ANTIALIAS_MODE_ALIASED);       // the Video settings' Anti-Aliasing (see VectorAA.h)
    m_d2dRenderTarget->FillGeometry(pathGeometry.Get(), m_pixelBrush.Get());
    if (const float seam = VectorSeamStroke()) m_d2dRenderTarget->DrawGeometry(pathGeometry.Get(), m_pixelBrush.Get(), seam);        // MSAA level: a hairline in the fill colour covers the seams AA would open between faces
    m_d2dRenderTarget->SetAntialiasMode(previousAA);
}

void DX11Renderer::DrawCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY,
                              const MyColor& color, float thickness, bool is2D) {
    if (m_gpu2d) { if (is2D) Gpu2DCurve(startX, startY, ctrlX, ctrlY, endX, endY, color, thickness); return; }
    if (!is2D || !m_d2dRenderTarget || !m_d2dFactory) return;

    ComPtr<ID2D1PathGeometry> pathGeometry;
    if (FAILED(m_d2dFactory->CreatePathGeometry(&pathGeometry)) || !pathGeometry) return;

    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(pathGeometry->Open(&sink)) || !sink) return;

    // AddBezier only takes a cubic segment, so lift the quadratic control point to the
    // equivalent cubic control points (standard degree-elevation formula).
    const D2D1_POINT_2F p0 = D2D1::Point2F(startX, startY);
    const D2D1_POINT_2F p2 = D2D1::Point2F(endX, endY);
    const D2D1_POINT_2F c  = D2D1::Point2F(ctrlX, ctrlY);
    D2D1_BEZIER_SEGMENT seg;
    seg.point1 = D2D1::Point2F(p0.x + (2.0f / 3.0f) * (c.x - p0.x), p0.y + (2.0f / 3.0f) * (c.y - p0.y));
    seg.point2 = D2D1::Point2F(p2.x + (2.0f / 3.0f) * (c.x - p2.x), p2.y + (2.0f / 3.0f) * (c.y - p2.y));
    seg.point3 = p2;

    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddBezier(seg);
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) return;

    float fr = color.r / 255.0f, fg = color.g / 255.0f, fb = color.b / 255.0f, fa = color.a / 255.0f;
    ComPtr<ID2D1SolidColorBrush> brush;
    m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(fr, fg, fb, fa), &brush);
    if (!brush) return;

    m_d2dRenderTarget->DrawGeometry(pathGeometry.Get(), brush.Get(), thickness);
}

void DX11Renderer::PushClipRect(float x, float y, float w, float h) {
    if (!m_d2dRenderTarget) return;
    Gpu2DFlush();                                                            // shapes queued so far belong to the previous clip
    const D2D1_RECT_F rect = D2D1::RectF(x, y, x + w, y + h);
    m_d2dRenderTarget->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);
    m_g2ClipRects.push_back(rect);                                           // remembered: a GPU flush applies it as a scissor
}

void DX11Renderer::PopClipRect() {
    if (!m_d2dRenderTarget) return;
    Gpu2DFlush();                                                            // shapes queued inside the clip are drawn under it
    m_d2dRenderTarget->PopAxisAlignedClip();
    if (!m_g2ClipRects.empty()) m_g2ClipRects.pop_back();
}

void DX11Renderer::DrawMyTextCentered(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize, float controlWidth, float controlHeight, bool /*bold*/) {
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (!m_d2dRenderTarget || !m_dwriteFactory) return;
    if (text.empty() || FontSize <= 0.0f) return;

    // Bold weight matches the DX12/Vulkan pipeline treatment.
    // Format is cached per (font, size, weight) — only the layout (which captures the text
    // string) is created per call, which is unavoidable for metric measurement.
    IDWriteTextFormat* textFormat = GetOrCreateTextFormat(FontName, FontSize, DWRITE_FONT_WEIGHT_BOLD);
    if (!textFormat) return;

    // Measure actual text extents via TextLayout so the centred position is
    // exact at any DPI.  DWRITE_PARAGRAPH_ALIGNMENT_CENTER alone is unreliable
    // on ID2D1RenderTarget (DXGI surface) at non-96-DPI system scales.
    ComPtr<IDWriteTextLayout> textLayout;
    HRESULT hr = m_dwriteFactory->CreateTextLayout(
        text.c_str(), static_cast<UINT32>(text.size()),
        textFormat, 10000.0f, 1000.0f, &textLayout);
    if (FAILED(hr)) return;

    DWRITE_TEXT_METRICS metrics;
    if (FAILED(textLayout->GetMetrics(&metrics))) return;

    // Compute the pixel-perfect centred origin within the control rect
    float centredX = position.x + (controlWidth  * 0.5f) - (metrics.width  * 0.5f);
    float centredY = position.y + (controlHeight * 0.5f) - (metrics.height * 0.5f);

    float r = color.r / 255.0f, g = color.g / 255.0f, b = color.b / 255.0f, a = color.a / 255.0f;
    if (!m_pixelBrush)
        m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), &m_pixelBrush);
    else
        m_pixelBrush->SetColor(D2D1::ColorF(r, g, b, a));

    // Draw at the exact measured rect — horizontal and vertical centering is guaranteed
    m_d2dRenderTarget->DrawText(
        text.c_str(), static_cast<UINT32>(text.size()), textFormat,
        D2D1::RectF(centredX, centredY, centredX + metrics.width + 4.0f, centredY + metrics.height),
        m_pixelBrush.Get()
    );
}

void DX11Renderer::DrawMyText(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize) {
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (!m_d2dRenderTarget || !m_dwriteFactory) return;
    if (text.empty() || FontSize <= 0.0f) return;

    IDWriteTextFormat* textFormat = GetOrCreateTextFormat(FontName, FontSize);
    if (!textFormat) return;

    float r = color.r / 255.0f, g = color.g / 255.0f, b = color.b / 255.0f, a = color.a / 255.0f;
    if (!m_pixelBrush)
        m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), &m_pixelBrush);
    else
        m_pixelBrush->SetColor(D2D1::ColorF(r, g, b, a));

    m_d2dRenderTarget->DrawText(
        text.c_str(), static_cast<UINT32>(text.size()), textFormat,
        D2D1::RectF(position.x, position.y, position.x + 10000.0f, position.y + 1000.0f),
        m_pixelBrush.Get()
    );
}

void DX11Renderer::DrawMyText(const std::wstring& text, const Vector2& position, const Vector2& size, const MyColor& color, const float FontSize) {
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (!m_d2dRenderTarget || !m_dwriteFactory) return;
    if (text.empty() || FontSize <= 0.0f) return;

    IDWriteTextFormat* fmt = GetOrCreateTextFormat(FontName, FontSize);
    if (!fmt) return;

    float r = color.r / 255.0f, g = color.g / 255.0f, b = color.b / 255.0f, a = color.a / 255.0f;
    if (!m_pixelBrush)
        m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), &m_pixelBrush);
    else
        m_pixelBrush->SetColor(D2D1::ColorF(r, g, b, a));

    m_d2dRenderTarget->DrawText(
        text.c_str(), static_cast<UINT32>(text.size()), fmt,
        D2D1::RectF(position.x, position.y, position.x + size.x, position.y + size.y),
        m_pixelBrush.Get()
    );
}

void DX11Renderer::DrawMyTextWithFont(const std::wstring& text, const Vector2& position, const MyColor& color,
    const float FontSize, const std::wstring& fontName) {
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (!m_d2dRenderTarget || !m_dwriteFactory) return;
    if (text.empty() || FontSize <= 0.0f) return;

    IDWriteTextFormat* textFormat = GetOrCreateTextFormat(fontName.c_str(), FontSize);
    if (!textFormat) return;

    float r = color.r / 255.0f, g = color.g / 255.0f, b = color.b / 255.0f, a = color.a / 255.0f;
    if (!m_pixelBrush)
        m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), &m_pixelBrush);
    else
        m_pixelBrush->SetColor(D2D1::ColorF(r, g, b, a));

    m_d2dRenderTarget->DrawText(
        text.c_str(), static_cast<UINT32>(text.size()), textFormat,
        D2D1::RectF(position.x, position.y, position.x + 10000.0f, position.y + 1000.0f),
        m_pixelBrush.Get()
    );
}

void DX11Renderer::DrawMyTextStyled(const std::wstring& text, const Vector2& position,
    const MyColor& color, const TextRenderStyle& style)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (!m_d2dRenderTarget || !m_dwriteFactory) return;
    if (text.empty() || style.fontSize <= 0.0f) return;

    // Create a text format with the requested weight and style.
    // Not cached because weight/style vary per call.
    ComPtr<IDWriteTextFormat> fmt;
    HRESULT hr = m_dwriteFactory->CreateTextFormat(
        style.fontName.empty() ? L"Arial" : style.fontName.c_str(),
        nullptr,
        style.bold   ? DWRITE_FONT_WEIGHT_BOLD   : DWRITE_FONT_WEIGHT_NORMAL,
        style.italic ? DWRITE_FONT_STYLE_ITALIC   : DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        style.fontSize,
        L"en-us",
        &fmt);
    if (FAILED(hr) || !fmt) return;

    // Create a text layout so we can apply underline / strikethrough per-range.
    UINT32 textLen = static_cast<UINT32>(text.size());

    float layoutWidth = 2000.0f;
    float drawX = position.x;
    if (style.centered) {
        float rtWidth = (m_renderTargetWidth > 0)
                        ? static_cast<float>(m_renderTargetWidth)
                        : 1920.0f;
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        layoutWidth = rtWidth;
        drawX = 0.0f;
    }

    ComPtr<IDWriteTextLayout> layout;
    hr = m_dwriteFactory->CreateTextLayout(
        text.c_str(), textLen, fmt.Get(), layoutWidth, 500.0f, &layout);
    if (FAILED(hr) || !layout) return;

    DWRITE_TEXT_RANGE all{ 0, textLen };
    if (style.underline)      layout->SetUnderline(TRUE,  all);
    if (style.strikethrough)  layout->SetStrikethrough(TRUE, all);

    float r = color.r / 255.0f, g = color.g / 255.0f, b = color.b / 255.0f, a = color.a / 255.0f;
    if (!m_pixelBrush)
        m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), &m_pixelBrush);
    else
        m_pixelBrush->SetColor(D2D1::ColorF(r, g, b, a));

    m_d2dRenderTarget->DrawTextLayout(
        D2D1::Point2F(drawX, position.y),
        layout.Get(),
        m_pixelBrush.Get());
}

void DX11Renderer::DrawTexture(int textureIndex, const Vector2& position, const Vector2& size, const MyColor& tintColor, bool is2D) {
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
#ifdef RENDERER_IS_THREAD
    std::lock_guard<std::mutex> lock(s_renderMutex);
#endif

    if (is2D) {
        if (textureIndex < 0 || textureIndex >= MAX_TEXTURE_BUFFERS) return;
        ComPtr<ID2D1Bitmap>       bitmap = m_d2dTextures[textureIndex];
        ComPtr<ID2D1RenderTarget> rt     = m_d2dRenderTarget;
        if (!bitmap || !rt) return;

        rt->DrawBitmap(
            bitmap.Get(),
            D2D1::RectF(position.x, position.y, position.x + size.x, position.y + size.y),
            tintColor.a / 255.0f,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
            nullptr
        );
    }
    else {
        if (textureIndex < 0 || textureIndex >= MAX_TEXTURE_BUFFERS_3D || !m_d3dTextures[textureIndex]) return;
        if (!m_quadTexVB) return;

        struct Vertex { DirectX::XMFLOAT3 pos; DirectX::XMFLOAT2 uv; };
        Vertex vertices[] = {
            { { position.x,          position.y,          0.0f }, { 0.0f, 0.0f } },
            { { position.x + size.x, position.y,          0.0f }, { 1.0f, 0.0f } },
            { { position.x + size.x, position.y + size.y, 0.0f }, { 1.0f, 1.0f } },
            { { position.x,          position.y + size.y, 0.0f }, { 0.0f, 1.0f } }
        };

        D3D11_MAPPED_SUBRESOURCE ms = {};
        if (FAILED(m_d3dContext->Map(m_quadTexVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
        MemoryCopy(vertices, ms.pData, sizeof(vertices));
        m_d3dContext->Unmap(m_quadTexVB.Get(), 0);

        m_d3dContext->PSSetShaderResources(0, 1, m_d3dTextures[textureIndex].GetAddressOf());
        UINT stride = sizeof(Vertex), offset = 0;
        m_d3dContext->IASetVertexBuffers(0, 1, m_quadTexVB.GetAddressOf(), &stride, &offset);
        m_d3dContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_d3dContext->Draw(4, 0);
    }
}

// Perspective texture quad (Direct2D 1.1): the bitmap part is drawn into a square which a projective
// transform maps onto the screen quad.
bool DX11Renderer::DrawTextureQuad(int textureId, const Vector2* quad, float u0, float v0, float u1, float v1)
{
    Gpu2DFlush();                                                   // keep painter's order
    if (!quad || textureId < 0 || textureId >= MAX_TEXTURE_BUFFERS || !m_d2dTextures[textureId]) return false;
    ComPtr<ID2D1DeviceContext> dc;
    if (!m_d2dRenderTarget || FAILED(m_d2dRenderTarget.As(&dc))) return false;
    float m[8];
    QuadHomography(quad, m);
    constexpr float kS = 256.0f;                                    // size of the intermediate square
    D2D1_MATRIX_4X4_F p = {};
    p._11 = m[0] / kS; p._12 = m[3] / kS; p._14 = m[6] / kS;
    p._21 = m[1] / kS; p._22 = m[4] / kS; p._24 = m[7] / kS;
    p._33 = 1.0f;
    p._41 = m[2];      p._42 = m[5];      p._44 = 1.0f;
    const D2D1_SIZE_F sz = m_d2dTextures[textureId]->GetSize();
    const D2D1_RECT_F dst = D2D1::RectF(0.0f, 0.0f, kS, kS);
    const D2D1_RECT_F src = D2D1::RectF(u0 * sz.width, v0 * sz.height, u1 * sz.width, v1 * sz.height);
    const D2D1_ANTIALIAS_MODE aa = dc->GetAntialiasMode();
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);              // no hairline seams between neighbouring tiles
    dc->DrawBitmap(m_d2dTextures[textureId].Get(), &dst, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &src, &p);
    dc->SetAntialiasMode(aa);
    return true;
}

// Snapshot the frame drawn so far and draw it again, scaled into the inset rectangle.
bool DX11Renderer::BeginInset(float x, float y, float scaleX, float scaleY)
{
    m_insetX = x; m_insetY = y; m_insetSX = scaleX; m_insetSY = scaleY;
    return m_d2dRenderTarget != nullptr;
}

void DX11Renderer::EndInset()
{
    Gpu2DFlush();                                                   // everything queued must be on the target first
    if (!m_d2dRenderTarget) return;
    ID2D1RenderTarget* rt = m_d2dRenderTarget.Get();
    const D2D1_SIZE_U px = rt->GetPixelSize();
    // Re-made only when the target or its size changes (never per frame).
    if (!m_insetCopy || m_insetOwner != rt || m_insetCopy->GetPixelSize().width != px.width || m_insetCopy->GetPixelSize().height != px.height)
    {
        float dpiX = 96.0f, dpiY = 96.0f;
        rt->GetDpi(&dpiX, &dpiY);
        m_insetCopy.Reset();
        if (FAILED(rt->CreateBitmap(px, nullptr, 0, D2D1::BitmapProperties(rt->GetPixelFormat(), dpiX, dpiY), &m_insetCopy))) return;
        m_insetOwner = rt;
    }
    if (FAILED(m_insetCopy->CopyFromRenderTarget(nullptr, rt, nullptr))) return;
    const D2D1_SIZE_F size = rt->GetSize();
    rt->DrawBitmap(m_insetCopy.Get(), D2D1::RectF(m_insetX, m_insetY, m_insetX + size.width * m_insetSX, m_insetY + size.height * m_insetSY),
                   1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

bool DX11Renderer::LoadSlotImage(int slot, const std::wstring& assetName)
{
    const std::filesystem::path file = AssetsDir / assetName;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return false;
    return LoadTexture(slot, file.wstring(), true);
}

void DX11Renderer::RendererName(std::string sThisName)
{
    sName = sThisName;
}

//DrawVideoFrame method
void DX11Renderer::DrawVideoFrame(const Vector2& position, const Vector2& size, const MyColor& tintColor, ComPtr<ID3D11Texture2D> videoTexture)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    // Early exit if no valid texture
    if (!videoTexture || !m_d2dRenderTarget || !m_d3dContext) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Missing D2D resources in DrawVideoFrame");
        return;
    }

    // We're already in the renderer mutex scope from the caller
    // No need to acquire it again to avoid deadlocks

    try {
        D3D11_TEXTURE2D_DESC textureDesc = {};
        videoTexture->GetDesc(&textureDesc);

        // Reset the D2D bitmap only when video dimensions change
        if (m_videoStagingW != textureDesc.Width || m_videoStagingH != textureDesc.Height)
        {
            m_videoBitmap.Reset();
            m_videoStagingW = textureDesc.Width;
            m_videoStagingH = textureDesc.Height;
        }

        // The video texture is STAGING (CPU_ACCESS_READ) — map directly.
        // Previously used CopyResource(STAGING, DYNAMIC) which the D3D11 spec forbids
        // (CopyResource source must not be DYNAMIC); that triggered an SDK Layer exception.
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        HRESULT hr = m_d3dContext->Map(videoTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) { debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to map video texture"); return; }

        ThreadLockHelper d2dLock(threadManager, "d2d_draw_lock", 1000);
        if (!d2dLock.IsLocked()) {
            m_d3dContext->Unmap(videoTexture.Get(), 0);
            return;
        }

        // Reuse the D2D bitmap across frames — update pixels via CopyFromMemory instead of recreating
        if (!m_videoBitmap)
        {
            D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            hr = m_d2dRenderTarget->CreateBitmap(
                D2D1::SizeU(textureDesc.Width, textureDesc.Height),
                mapped.pData, mapped.RowPitch, props, &m_videoBitmap);
        }
        else
        {
            D2D1_RECT_U updateRect = D2D1::RectU(0, 0, textureDesc.Width, textureDesc.Height);
            hr = m_videoBitmap->CopyFromMemory(&updateRect, mapped.pData, mapped.RowPitch);
        }

        m_d3dContext->Unmap(videoTexture.Get(), 0);

        if (FAILED(hr)) { debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to update video bitmap"); return; }

        m_d2dRenderTarget->DrawBitmap(
            m_videoBitmap.Get(),
            D2D1::RectF(position.x, position.y, position.x + size.x, position.y + size.y),
            tintColor.a,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR
        );
    }
    catch (const std::exception& e) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Exception in DrawVideoFrame: " +
            std::wstring(e.what(), e.what() + strlen(e.what())));
    }
}

// DrawVideoFrameFromCPU — pure D2D path, no D3D11 context calls.
// UpdateVideoTexture() populates m_cpuFrameBuffer before the D2D BeginDraw block;
// this function just updates the cached D2D bitmap and blits it. Safe inside BeginDraw.
void DX11Renderer::DrawVideoFrameFromCPU(const Vector2& position, const Vector2& size,
    const MyColor& tintColor, const BYTE* pPixels, UINT width, UINT height, UINT rowPitch)
{
    Gpu2DFlush();                                                            // keep painter's order with any queued GPU shapes
    if (!pPixels || !m_d2dRenderTarget || width == 0 || height == 0)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"DrawVideoFrameFromCPU: Invalid parameters");
        return;
    }

    try
    {
        // Reset cached D2D bitmap when video dimensions change.
        if (m_videoStagingW != width || m_videoStagingH != height)
        {
            m_videoBitmap.Reset();
            m_videoStagingW = width;
            m_videoStagingH = height;
        }

        HRESULT hr = S_OK;

        // Reuse the D2D bitmap across frames — update pixels via CopyFromMemory.
        // CopyFromMemory is a D2D-only operation, never calls the D3D11 context.
        if (!m_videoBitmap)
        {
            D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            hr = m_d2dRenderTarget->CreateBitmap(
                D2D1::SizeU(width, height),
                pPixels, rowPitch, props, &m_videoBitmap);
        }
        else
        {
            D2D1_RECT_U updateRect = D2D1::RectU(0, 0, width, height);
            hr = m_videoBitmap->CopyFromMemory(&updateRect, pPixels, rowPitch);
        }

        if (FAILED(hr))
        {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"DrawVideoFrameFromCPU: Failed to update D2D bitmap");
            return;
        }

        m_d2dRenderTarget->DrawBitmap(
            m_videoBitmap.Get(),
            D2D1::RectF(position.x, position.y, position.x + size.x, position.y + size.y),
            tintColor.a,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR
        );
    }
    catch (const std::exception& e)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"DrawVideoFrameFromCPU: Exception: " +
            std::wstring(e.what(), e.what() + strlen(e.what())));
    }
}

//-----------------------------------------
// Utility Functions
//-----------------------------------------
bool DX11Renderer::Resize(uint32_t width, uint32_t height)
{
    // Acquire comprehensive resize lock to prevent conflicts with other subsystems
    ThreadLockHelper comprehensiveResizeLock(threadManager, "comprehensive_resize_lock", 5000);
    if (!comprehensiveResizeLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"[RESIZE] Could not acquire comprehensive resize lock - aborting resize operation");
        return false;
    }

    // Acquire exclusive DirectX access lock to prevent concurrent DirectX usage (render thread, loader thread, etc.)
    ThreadLockHelper exclusiveDirectXLock(threadManager, "exclusive_directx_access", 10000);
    if (!exclusiveDirectXLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"[RESIZE] Could not acquire exclusive DirectX lock - aborting resize operation");
        return false;
    }

    // Serialize renderer-side DirectX entry points that use s_renderMutex (RenderFrame, loader, etc.)
    std::lock_guard<std::mutex> renderGuard(s_renderMutex);

    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"[RESIZE] Beginning resize operation to %dx%d", width, height);
    #endif

    // Validate critical DirectX interfaces
    if (!m_swapChain || !m_d3dDevice || !m_d3dContext) {
        debug.logDiagLevelMessage(LogLevel::LOG_CRITICAL, L"[RESIZE] Missing critical DirectX interfaces - cannot resize");
        return false;
    }

    // Save current dimensions for comparison and rollback
    UINT oldWidth = iOrigWidth;
    UINT oldHeight = iOrigHeight;

    // Validate resize parameters
    if (width < 1 || height < 1) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RESIZE] Invalid dimensions - skipping resize");
        return false;
    }

    // Check if resize is actually needed
    if (width == oldWidth && height == oldHeight) {
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Dimensions unchanged - skipping resize operation");
        #endif
        return false;
    }

    try {
        // Ensure all GPU operations are complete before tearing down resources
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 1: Flushing GPU and waiting for completion");
        #endif

        m_d3dContext->Flush();
        WaitForGPUToFinish();

        // Release Direct2D references that might hold swap chain buffers.
        // Order matters: release all resources derived FROM the device first,
        // then the render target, then the context and device itself.
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 2: Releasing Direct2D references");
        #endif

        if (m_d2dContext) {
            m_d2dContext->SetTarget(nullptr);
            m_d2dContext->Flush();
        }

        // Step 3 (moved up): release D2D bitmaps and brush BEFORE the render target
        // so that no derived resource holds the render target's ref count above zero.
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 3: Cleaning 2D textures and brushes");
        #endif
        Clean2DTextures();
        m_pixelBrush.Reset();
        m_videoBitmap.Reset();  // tied to m_d2dRenderTarget — must release before it

        // Now release the render target (no derived resources alive → ref count reaches 0
        // immediately, releasing the internal IDXGISurface ref on the swap chain back buffer).
        m_insetCopy.Reset();
        m_d2dRenderTarget.Reset();

        // Release the device context and D2D device last; the device may hold internal
        // GPU caches tied to the DXGI device — flushing it here releases those.
        m_d2dContext.Reset();
        m_d2dDevice.Reset();
        dxgiSurface.Reset();

        // Flush GPU again now that all D2D objects (which wrap the DXGI surface) are released,
        // ensuring the driver processes the releases before we unbind the D3D pipeline.
        m_d3dContext->Flush();
        WaitForGPUToFinish();

        // Unbind everything from the pipeline so no outstanding references remain
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 4: Clearing D3D pipeline bindings");
        #endif

        // Unbind all render targets
        m_d3dContext->OMSetRenderTargets(0, nullptr, nullptr);

        // Clear SRVs across all shader stages and all slots
        ID3D11ShaderResourceView* nullSRV[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = { nullptr };
        m_d3dContext->VSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRV);
        m_d3dContext->PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRV);
        m_d3dContext->GSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRV);
        m_d3dContext->HSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRV);
        m_d3dContext->DSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRV);
        m_d3dContext->CSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRV);

        // Clear vertex and index buffers
        ID3D11Buffer* nullVB[1] = { nullptr };
        UINT nullStride = 0;
        UINT nullOffset = 0;
        m_d3dContext->IASetVertexBuffers(0, 1, nullVB, &nullStride, &nullOffset);
        m_d3dContext->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);

        // Clear full state to release internal references
        m_d3dContext->ClearState();
        m_d3dContext->Flush();
        WaitForGPUToFinish();

        // Release RTV/DSV resources
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 5: Releasing RTV/DSV resources");
        #endif

        m_renderTargetView.Reset();
        m_anglePresentRTV.Reset();                                              // Render Angle: real back buffer ref must go before ResizeBuffers
        m_depthStencilView.Reset();
        m_depthStencilBuffer.Reset();

        // Resize swap chain buffers
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 6: Resizing swap chain buffers to %dx%d", width, height);
        #endif

        HRESULT hr = m_swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            debug.logDiagMessage(LogLevel::LOG_CRITICAL, L"[RESIZE] ResizeBuffers failed with HRESULT: 0x%08X", hr);
            throw std::runtime_error("DirectX ResizeBuffers operation failed");
        }

        // Recreate RTV
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 7: Recreating render target view");
        #endif

        ComPtr<ID3D11Texture2D> backBuffer;
        hr = GetFrameBuffer(backBuffer);
        if (FAILED(hr)) {
            debug.logDiagMessage(LogLevel::LOG_CRITICAL, L"[RESIZE] Failed to get new back buffer: 0x%08X", hr);
            throw std::runtime_error("Failed to retrieve new back buffer");
        }

        hr = m_d3dDevice->CreateRenderTargetView(backBuffer.Get(), nullptr, m_renderTargetView.GetAddressOf());
        if (FAILED(hr)) {
            debug.logDiagMessage(LogLevel::LOG_CRITICAL, L"[RESIZE] Failed to create new render target view: 0x%08X", hr);
            throw std::runtime_error("Failed to create new render target view");
        }

        // Update tracked render target settings from new back buffer
        D3D11_TEXTURE2D_DESC backDesc = {};
        backBuffer->GetDesc(&backDesc);
        m_renderTargetWidth = backDesc.Width;
        m_renderTargetHeight = backDesc.Height;
        m_renderTargetSampleCount = backDesc.SampleDesc.Count;
        m_renderTargetSampleQuality = backDesc.SampleDesc.Quality;

        // Recreate depth stencil buffer matching back buffer
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 8: Recreating depth stencil buffer");
        #endif

        CreateDepthStencilBuffer();

        // Update viewport
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 9: Updating viewport");
        #endif

        D3D11_VIEWPORT vp = {};
        vp.Width = static_cast<float>(m_renderTargetWidth);
        vp.Height = static_cast<float>(m_renderTargetHeight);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        vp.TopLeftX = 0.0f;
        vp.TopLeftY = 0.0f;
        m_d3dContext->RSSetViewports(1, &vp);

        // Bind new targets
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 10: Binding new render targets");
        #endif

        BindMainRenderTargets();

        // Restore pipeline states cleared by ClearState() so models render again
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 11: Restoring pipeline states");
        #endif

        SetupPipelineStates();

        // Recreate Direct2D resources after swap chain is stable
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RESIZE] Step 12: Recreating Direct2D resources");
        #endif

        CreateDirect2DResources();

        // Update internal dimension tracking
        iOrigWidth = width;
        iOrigHeight = height;

        // Update camera and config with the correct canonical aspect ratio
        {
            float newAR = LookupAspectRatio(static_cast<int>(width), static_cast<int>(height));
            config.myConfig.aspectRatio = newAR;
            myCamera.UpdateResolution(width, height, newAR);
        }

        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[RESIZE] Resize completed successfully - Old: %dx%d, New: %dx%d",
                oldWidth, oldHeight, iOrigWidth, iOrigHeight);
        #endif
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_CRITICAL, L"[RESIZE] Exception occurred during resize operation: %hs", e.what());

        // Roll back internal dimensions on failure
        iOrigWidth = oldWidth;
        iOrigHeight = oldHeight;

        throw;
        return false;
    }

    return true;
}


// *-------------------------------------------------------------------------------------*
// WaitToFinishThenPauseThread - Safely waits for renderer to complete current operations
// then pauses the renderer thread to allow for safe resource cleanup during resize
// *-------------------------------------------------------------------------------------*
void DX11Renderer::WaitToFinishThenPauseThread() {
    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] WaitToFinishThenPauseThread() - Beginning enhanced safe thread pause sequence");
    #endif

    // Step 1: Acquire exclusive DirectX access lock to prevent concurrent operations
    ThreadLockHelper exclusiveDirectXLock(threadManager, "exclusive_directx_access", 10000);
    if (!exclusiveDirectXLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] WaitToFinishThenPauseThread() - Failed to acquire exclusive DirectX lock");
        return;
    }

    // Step 2: Wait for current rendering operations to complete with enhanced monitoring
    int waitAttempts = 0;                                               // Counter to prevent infinite waiting
    const int maxWaitAttempts = 500;                                    // Maximum wait cycles (5 seconds at 10ms intervals)
    
    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] WaitToFinishThenPauseThread() - Waiting for render operations to complete");
    #endif
    
    while (threadManager.threadVars.bIsRendering.load() && waitAttempts < maxWaitAttempts) {
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            if (waitAttempts % 100 == 0 && waitAttempts > 0) {          // Log every 1000ms to avoid spam
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[RENDERER] WaitToFinishThenPauseThread() - Still waiting for render completion, attempt %d", waitAttempts);
            }
        #endif
        
        std::this_thread::sleep_for(std::chrono::milliseconds(10));     // Small delay to prevent CPU spinning
        waitAttempts++;                                                 // Increment wait counter
    }

    // Step 3: Check if we timed out waiting for renderer
    if (waitAttempts >= maxWaitAttempts) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] WaitToFinishThenPauseThread() - Timeout waiting for renderer to finish, forcing pause");
    } else {
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[RENDERER] WaitToFinishThenPauseThread() - Renderer completed after %d wait cycles", waitAttempts);
        #endif
    }

    // Step 4: Additional DirectX-specific synchronization
    if (m_d3dContext) {
        try {
            // Flush all pending DirectX commands to ensure completion
            m_d3dContext->Flush();                                       // Force completion of all queued commands
            
            #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] WaitToFinishThenPauseThread() - DirectX context flushed");
            #endif
        }
        catch (const std::exception& e) {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERER] WaitToFinishThenPauseThread() - Exception during context flush: %hs", e.what());
        }
    }

    // Step 5: Ensure GPU operations are complete with timeout
    try {
        WaitForGPUToFinish();                                           // Use existing GPU synchronization method
        
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] WaitToFinishThenPauseThread() - GPU operations completed");
        #endif
    }
    catch (const std::exception& e) {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERER] WaitToFinishThenPauseThread() - Exception during GPU wait: %hs", e.what());
    }

    // Step 6: Pause the renderer thread safely
    ThreadStatus rendererStatus = threadManager.GetThreadStatus(THREAD_RENDERER);
    if (rendererStatus == ThreadStatus::Running) {
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] WaitToFinishThenPauseThread() - Pausing renderer thread");
        #endif
        
        threadManager.PauseThread(THREAD_RENDERER);                     // Pause the renderer thread
        
        // Step 7: Verify thread was successfully paused with extended timeout
        int pauseVerifyAttempts = 0;                                    // Counter for pause verification
        const int maxPauseVerifyAttempts = 200;                         // Maximum attempts to verify pause (2 seconds)
        
        while (threadManager.GetThreadStatus(THREAD_RENDERER) == ThreadStatus::Running && 
               pauseVerifyAttempts < maxPauseVerifyAttempts) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10)); // Brief wait for thread state change
            pauseVerifyAttempts++;                                      // Increment verification counter
        }
        
        if (pauseVerifyAttempts >= maxPauseVerifyAttempts) {
            debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] WaitToFinishThenPauseThread() - Thread pause verification timeout");
        } else {
            #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"[RENDERER] WaitToFinishThenPauseThread() - Thread successfully paused after %d verification cycles", pauseVerifyAttempts);
            #endif
        }
    } else {
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[RENDERER] WaitToFinishThenPauseThread() - Thread already in state: %d", static_cast<int>(rendererStatus));
        #endif
    }

    // Step 8: Final verification that no DirectX operations are active
    int finalVerifyAttempts = 0;                                        // Counter for final verification
    const int maxFinalVerifyAttempts = 50;                              // Maximum attempts for final verification
    
    while (threadManager.threadVars.bIsRendering.load() && finalVerifyAttempts < maxFinalVerifyAttempts) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));     // Brief wait for operations to cease
        finalVerifyAttempts++;                                          // Increment final verification counter
    }

    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
        if (finalVerifyAttempts > 0) {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[RENDERER] WaitToFinishThenPauseThread() - Final verification completed after %d cycles", finalVerifyAttempts);
        }
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] WaitToFinishThenPauseThread() - Enhanced safe thread pause sequence completed successfully");
    #endif

    // Note: exclusiveDirectXLock will be automatically released when it goes out of scope
}

void DX11Renderer::ResumeLoader(bool isResizing)
{
    // Track whether this resume is for a resize-only reload (textures only) or a full scene reload.
    if (isResizing) {
        wasResizing.store(true);
    } else {
        wasResizing.store(false);
    }

    // Ensure we clear any transient Direct2D busy state so the loader can proceed.
    D2DBusy.store(false);

    // Mark loader as not finished so RenderFrame can throttle rendering while assets are loading.
    threadManager.threadVars.bLoaderTaskFinished.store(false);

    // Acquire a loader control lock to prevent races with shutdown and other loader control paths.
    ThreadLockHelper loaderControlLock(threadManager, "loader_control_operation", 5000);
    if (!loaderControlLock.IsLocked()) {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"[LOADER] ResumeLoader() - Failed to acquire loader control lock");
        return;
    }

    // Query current loader thread state.
    ThreadStatus tstat = threadManager.GetThreadStatus(THREAD_LOADER);

    try
    {
        // If the loader thread exists and is paused, resume it.
        if (tstat == ThreadStatus::Running || tstat == ThreadStatus::Paused)
        {
            threadManager.ResumeThread(THREAD_LOADER);

            #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"[LOADER] ResumeLoader() - Loader thread resumed");
            #endif

            return;
        }

        // If the loader thread does not exist, create it again through ThreadManager and start it.
        if (tstat == ThreadStatus::Stopped || tstat == ThreadStatus::Terminated || !threadManager.DoesThreadExist(THREAD_LOADER))
        {
            threadManager.SetThread(THREAD_LOADER, [this]() { this->LoaderTaskThread(); }, true);
            threadManager.StartThread(THREAD_LOADER);

            #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"[LOADER] ResumeLoader() - Loader thread restarted");
            #endif

            return;
        }
    }
    catch (const std::exception& e)
    {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"[LOADER] ResumeLoader() - Exception: %hs", e.what());
    }
}


bool DX11Renderer::LoadAllKnownTextures()
{
    // Load in our required 2D textures
    bool result = true;
    for (int i = 0; i < MAX_TEXTURE_BUFFERS; i++)
    {
        auto fileName = AssetsDir / texFilename[i];
        // Load the texture
        if (!LoadTexture(i, fileName, true))
        {
            std::wstring msg = L"[LOADER]: Failed to load 2D Texture: " / AssetsDir / texFilename[i];
            debug.logLevelMessage(LogLevel::LOG_ERROR, msg);
            return false;
        }
    }

    return result;
}

bool DX11Renderer::LoadTexture(int textureIndex, const std::wstring& filename, bool is2D) {
    LoadTrack::Note(is2D ? LoadTrack::kImage2D : LoadTrack::kTexture3D, filename);   // loading-screen registry
#ifdef RENDERER_IS_THREAD
    std::lock_guard<std::mutex> lock(s_renderMutex);
#endif

    // Validate texture index
    if (textureIndex < 0 || textureIndex >= MAX_TEXTURE_BUFFERS) {
        ThrowError("Invalid texture index in LoadTexture");
        return false;
    }

    if (is2D) {
        // Ensure Direct2D render target is initialized
        if (!m_d2dRenderTarget) {
            ThrowError("Direct2D render target is not initialized");
            return false;
        }

        // Decoded-pixel cache (AssetCache: PUNPack-compressed, encrypted, checksum-verified): a picture decoded on an earlier run is read back as
        // ready premultiplied BGRA pixels, skipping the PNG decode.  Layout of the payload: width, height (uint32 each), then w * h * 4 bytes.
        // Any cache problem (missing, stale, corrupt) falls straight through to the normal WIC decode below.
        {
            std::vector<uint8_t> px;
            if (AssetCache::Load(filename, "img", 0, px) && px.size() > 8)
            {
                uint32_t cw = 0, ch = 0; std::memcpy(&cw, px.data(), 4); std::memcpy(&ch, px.data() + 4, 4);
                if (cw > 0 && ch > 0 && cw <= 16384 && ch <= 16384 && px.size() == 8 + static_cast<size_t>(cw) * ch * 4)
                {
                    const D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
                    ComPtr<ID2D1Bitmap> cached;
                    if (SUCCEEDED(m_d2dRenderTarget->CreateBitmap(D2D1::SizeU(cw, ch), px.data() + 8, cw * 4, &bp, &cached)) && cached)
                    {
                        m_d2dTextures[textureIndex] = cached;
                        return true;
                    }
                }
            }
        }

        // Initialize WIC factory
        ComPtr<IWICImagingFactory> wicFactory;
        HRESULT hr = CoCreateInstance(
            CLSID_WICImagingFactory,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&wicFactory)
        );

        if (FAILED(hr)) {
            ThrowError("Failed to create WIC factory");
            return false;
        }

        // Create decoder
        ComPtr<IWICBitmapDecoder> decoder;
        hr = wicFactory->CreateDecoderFromFilename(
            filename.c_str(),
            nullptr,
            GENERIC_READ,
            WICDecodeMetadataCacheOnLoad,
            &decoder
        );

        if (FAILED(hr)) {
            ThrowError("Failed to create WIC decoder");
            return false;
        }

        // Get the first frame
        ComPtr<IWICBitmapFrameDecode> frame;
        hr = decoder->GetFrame(0, &frame);
        if (FAILED(hr)) {
            ThrowError("Failed to get WIC frame");
            return false;
        }

        // Create format converter
        ComPtr<IWICFormatConverter> converter;
        hr = wicFactory->CreateFormatConverter(&converter);
        if (FAILED(hr)) {
            ThrowError("Failed to create WIC format converter");
            return false;
        }

        // Initialize the converter
        hr = converter->Initialize(
            frame.Get(),
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0f,
            WICBitmapPaletteTypeCustom
        );
        if (FAILED(hr)) {
            ThrowError("Failed to initialize WIC format converter");
            return false;
        }

        // First decode of a large picture: hand the pixels to the cache writer (one background worker; small UI images are not worth a file).
        {
            UINT iw = 0, ih = 0;
            if (SUCCEEDED(converter->GetSize(&iw, &ih)) && static_cast<size_t>(iw) * ih >= 65536u && iw <= 16384 && ih <= 16384)
            {
                std::vector<uint8_t> px(8 + static_cast<size_t>(iw) * ih * 4);
                const uint32_t uw = iw, uh = ih; std::memcpy(px.data(), &uw, 4); std::memcpy(px.data() + 4, &uh, 4);
                if (SUCCEEDED(converter->CopyPixels(nullptr, iw * 4, static_cast<UINT>(px.size() - 8), px.data() + 8)))
                    AssetCache::Store(filename, "img", px.data(), px.size());
            }
        }

        // Create Direct2D bitmap
        ComPtr<ID2D1Bitmap> bitmap;
        hr = m_d2dRenderTarget->CreateBitmapFromWicBitmap(converter.Get(), &bitmap);
        if (FAILED(hr)) {
            ThrowError("Failed to create Direct2D bitmap");
            return false;
        }

        // Save our Bitmap Texture.
        m_d2dTextures[textureIndex] = bitmap;
    }
    else 
    {
        // Ensure Direct3D device is initialized
        if (!m_d3dDevice) 
        {
            ThrowError("Direct3D device is not initialized");
            return false;
        }

        // Open the DDS file
        HANDLE file = CreateFileW(
            filename.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr
        );

        if (file == INVALID_HANDLE_VALUE) {
            ThrowError("Failed to open DDS file");
            return false;
        }

        // Get file size
        LARGE_INTEGER fileSize;
        if (!GetFileSizeEx(file, &fileSize)) {
            CloseHandle(file);
            ThrowError("Failed to get DDS file size");
            return false;
        }

        // Read file data
        std::vector<BYTE> fileData(fileSize.LowPart);
        DWORD bytesRead;
        if (!ReadFile(file, fileData.data(), fileSize.LowPart, &bytesRead, nullptr) || bytesRead != fileSize.LowPart) {
            CloseHandle(file);
            ThrowError("Failed to read DDS file");
            return false;
        }
        CloseHandle(file);

        // Validate DDS magic number
        DWORD magicNumber = *reinterpret_cast<DWORD*>(fileData.data());
        if (magicNumber != MAKEFOURCC('D', 'D', 'S', ' ')) {
            ThrowError("Invalid DDS file format");
            return false;
        }

        // Validate file size
        if (fileData.size() < (sizeof(DDS_HEADER) + sizeof(DWORD))) {
            ThrowError("DDS file is too small");
            return false;
        }

        // Parse DDS header
        DDS_HEADER* header = reinterpret_cast<DDS_HEADER*>(fileData.data() + sizeof(DWORD));

        // Determine DXGI format from DDS header
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        if (header->ddspf.dwFourCC == MAKEFOURCC('D', 'X', 'T', '1')) {
            format = DXGI_FORMAT_BC1_UNORM;
        }
        else if (header->ddspf.dwFourCC == MAKEFOURCC('D', 'X', 'T', '3')) {
            format = DXGI_FORMAT_BC2_UNORM;
        }
        else if (header->ddspf.dwFourCC == MAKEFOURCC('D', 'X', 'T', '5')) {
            format = DXGI_FORMAT_BC3_UNORM;
        }
        else {
            ThrowError("Unsupported DDS format");
            return false;
        }

        // Create texture description
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = header->dwWidth;
        desc.Height = header->dwHeight;
        desc.MipLevels = header->dwMipMapCount ? header->dwMipMapCount : 1;
        desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        // Create texture
        D3D11_SUBRESOURCE_DATA initData = {};
        initData.pSysMem = fileData.data() + sizeof(DWORD) + sizeof(DDS_HEADER);
        initData.SysMemPitch = static_cast<UINT>(((desc.Width + 3) >> 2) << 3);

        ComPtr<ID3D11Texture2D> texture;
        HRESULT hr = m_d3dDevice->CreateTexture2D(&desc, &initData, &texture);
        if (FAILED(hr)) {
            ThrowError("Failed to create D3D11 texture");
            return false;
        }

        // Create shader resource view
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
        srvDesc.Format = desc.Format;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MipLevels = desc.MipLevels;

        ComPtr<ID3D11ShaderResourceView> srv;
        hr = m_d3dDevice->CreateShaderResourceView(texture.Get(), &srvDesc, &srv);
        if (FAILED(hr)) {
            ThrowError("Failed to create shader resource view");
            return false;
        }

        // Store the SRV
        m_d3dTextures[textureIndex] = srv;
    }

    return true;
}

void DX11Renderer::UnloadTexture(int textureIndex, bool is2D) {
#ifdef RENDERER_IS_THREAD
    std::lock_guard<std::mutex> lock(s_renderMutex);
#endif
    if (is2D) m_d2dTextures[textureIndex].Reset();
    else m_d3dTextures[textureIndex].Reset();
}

//-----------------------------------------
// Internal Helpers
//-----------------------------------------
void DX11Renderer::CreateRenderTargetViews() {
    // Get the back buffer from the swap chain
    ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT hr = GetFrameBuffer(backBuffer);
    if (FAILED(hr)) {
        ThrowError("Failed to get back buffer from swap chain.");
        return;
    }

    // Create the render target view
    hr = m_d3dDevice->CreateRenderTargetView(backBuffer.Get(), nullptr, &m_renderTargetView);
    if (FAILED(hr)) {
        ThrowError("Failed to create render target view.");
        return;
    }

    // Get the back buffer description to ensure consistent dimensions and multisample settings
    D3D11_TEXTURE2D_DESC backBufferDesc;
    backBuffer->GetDesc(&backBufferDesc);

    // Store the dimensions and multisample settings for use in the depth stencil buffer
    m_renderTargetWidth = backBufferDesc.Width;
    m_renderTargetHeight = backBufferDesc.Height;
    m_renderTargetSampleCount = backBufferDesc.SampleDesc.Count;
    m_renderTargetSampleQuality = backBufferDesc.SampleDesc.Quality;
}

void DX11Renderer::CreateDepthStencilBuffer() {
    // MSAA colour target + background copy first: if it cannot be created the sample count drops to 1,
    // and the depth buffer below must match that.  No-op while MSAA is off.
    CreateMsaaTargets(static_cast<UINT>(m_renderTargetWidth), static_cast<UINT>(m_renderTargetHeight));

    // Use the same dimensions and multisample settings as the render target view
    D3D11_TEXTURE2D_DESC depthDesc = {};
    depthDesc.Width = m_renderTargetWidth;  // Use the same width as the render target
    depthDesc.Height = m_renderTargetHeight; // Use the same height as the render target
    depthDesc.MipLevels = 1;
    depthDesc.ArraySize = 1;
    depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    // The depth buffer matches the 3D pass target: the MSAA colour target when MSAA is on, else the back buffer.
    depthDesc.SampleDesc.Count = m_msaaSampleCount;
    depthDesc.SampleDesc.Quality = (m_msaaSampleCount > 1) ? m_msaaQuality : 0;
    depthDesc.Usage = D3D11_USAGE_DEFAULT;
    depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    // Create the depth stencil buffer
    HRESULT hr = m_d3dDevice->CreateTexture2D(&depthDesc, nullptr, &m_depthStencilBuffer);
    if (FAILED(hr)) {
        ThrowError("Failed to create depth stencil buffer.");
        return;
    }

    // Create the depth stencil view
    hr = m_d3dDevice->CreateDepthStencilView(m_depthStencilBuffer.Get(), nullptr, &m_depthStencilView);
    if (FAILED(hr)) {
        ThrowError("Failed to create depth stencil view.");
        return;
    }

}

// ---------------------------------------------------------------------------------------------------
// MSAA (Video settings: Anti-Aliasing + MSAA + MSAA Samples)
// ---------------------------------------------------------------------------------------------------

// Picks the largest supported sample count <= the requested one (2/4/8) for both the colour and depth
// formats.  Leaves m_msaaSampleCount = 1 when AA/MSAA is off or nothing is supported.
void DX11Renderer::ChooseMsaaSampleCount()
{
    m_msaaSampleCount = 1;
    m_msaaQuality = 0;
    if (!m_d3dDevice || !config.myConfig.antiAliasingEnabled || !config.myConfig.msaaEnabled)
        return;

    const UINT want = static_cast<UINT>(std::clamp(config.myConfig.msaaSamples, 2, 8));
    for (UINT s = want; s >= 2; s >>= 1)
    {
        UINT qColor = 0, qDepth = 0;
        if (SUCCEEDED(m_d3dDevice->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, s, &qColor)) && qColor > 0 &&
            SUCCEEDED(m_d3dDevice->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, s, &qDepth)) && qDepth > 0)
        {
            m_msaaSampleCount = s;
            m_msaaQuality = 0;      // standard pattern; quality level 0 is always valid when the count is supported
            break;
        }
    }

    if (m_msaaSampleCount == 1)
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"DX11Renderer: MSAA requested but no supported multisample count was found; rendering 1 sample.");
    else
        debug.logDebugMessage(LogLevel::LOG_INFO, L"DX11Renderer: MSAA enabled: %ux (requested %ux)", m_msaaSampleCount, want);
}

// Blit pipeline used to copy the (single-sample) D2D background into the MSAA target.
bool DX11Renderer::CreateMsaaBlitResources()
{
    if (m_msaaBlitVS && m_msaaBlitPS && m_msaaBlitDS && m_msaaBlitRS) return true;
    if (!m_d3dDevice) return false;

    static const char kVS[] =
        "float4 main(uint id : SV_VertexID) : SV_Position\n"
        "{\n"
        "    float2 uv = float2((id << 1) & 2, id & 2);\n"
        "    return float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);\n"
        "}\n";
    static const char kPS[] =
        "Texture2D<float4> srcTex : register(t0);\n"
        "float4 main(float4 pos : SV_Position) : SV_Target\n"
        "{\n"
        "    return srcTex.Load(int3(int2(pos.xy), 0));\n"
        "}\n";

    ComPtr<ID3DBlob> vsBlob, psBlob, err;
    HRESULT hr = D3DCompile(kVS, sizeof(kVS) - 1, "MsaaBlitVS", nullptr, nullptr, "main", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsBlob, &err);
    if (FAILED(hr))
    {
        if (err) debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] MSAA blit VS compile error: %hs", static_cast<const char*>(err->GetBufferPointer()));
        return false;
    }
    err.Reset();
    hr = D3DCompile(kPS, sizeof(kPS) - 1, "MsaaBlitPS", nullptr, nullptr, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psBlob, &err);
    if (FAILED(hr))
    {
        if (err) debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] MSAA blit PS compile error: %hs", static_cast<const char*>(err->GetBufferPointer()));
        return false;
    }
    if (FAILED(m_d3dDevice->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_msaaBlitVS))) return false;
    if (FAILED(m_d3dDevice->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &m_msaaBlitPS))) return false;

    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE;
    dsd.StencilEnable = FALSE;
    if (FAILED(m_d3dDevice->CreateDepthStencilState(&dsd, &m_msaaBlitDS))) return false;

    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (FAILED(m_d3dDevice->CreateRasterizerState(&rd, &m_msaaBlitRS))) return false;

    return true;
}

// (Re)creates the multisampled colour target and the single-sample background copy.  Called whenever the
// depth buffer is rebuilt (initial create + every resize / display-mode change path).
bool DX11Renderer::CreateMsaaTargets(UINT width, UINT height)
{
    m_msaaRTV.Reset();
    m_msaaColorTex.Reset();
    m_msaaBgSRV.Reset();
    m_msaaBgTex.Reset();

    if (m_msaaSampleCount <= 1 || !m_d3dDevice || width == 0 || height == 0)
        return false;

    auto fallBackToSingleSample = [this]() {
        // Without the MSAA target the depth buffer must be single-sample again, so the caller keeps a
        // consistent (non-MSAA) pipeline.  Subsequent resizes stay single-sample.
        m_msaaRTV.Reset(); m_msaaColorTex.Reset(); m_msaaBgSRV.Reset(); m_msaaBgTex.Reset();
        m_msaaSampleCount = 1; m_msaaQuality = 0;
    };

    if (!CreateMsaaBlitResources())
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"DX11Renderer: MSAA blit resources failed; falling back to 1 sample.");
        fallBackToSingleSample();
        return false;
    }

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = width;
    td.Height = height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = m_msaaSampleCount;
    td.SampleDesc.Quality = m_msaaQuality;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    HRESULT hr = m_d3dDevice->CreateTexture2D(&td, nullptr, &m_msaaColorTex);
    if (SUCCEEDED(hr)) hr = m_d3dDevice->CreateRenderTargetView(m_msaaColorTex.Get(), nullptr, &m_msaaRTV);
    if (FAILED(hr))
    {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"DX11Renderer: MSAA colour target creation failed (0x%08X); falling back to 1 sample.", hr);
        fallBackToSingleSample();
        return false;
    }

    D3D11_TEXTURE2D_DESC bd = {};
    bd.Width = width;
    bd.Height = height;
    bd.MipLevels = 1;
    bd.ArraySize = 1;
    bd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    bd.SampleDesc.Count = 1;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    hr = m_d3dDevice->CreateTexture2D(&bd, nullptr, &m_msaaBgTex);
    if (SUCCEEDED(hr)) hr = m_d3dDevice->CreateShaderResourceView(m_msaaBgTex.Get(), nullptr, &m_msaaBgSRV);
    if (FAILED(hr))
    {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"DX11Renderer: MSAA background copy creation failed (0x%08X); falling back to 1 sample.", hr);
        fallBackToSingleSample();
        return false;
    }
    return true;
}

// Binds the target of the 3D pass: the MSAA colour target when active, else the back buffer.
void DX11Renderer::BindMainRenderTargets()
{
    if (!m_d3dContext) return;
    if (UsingMsaa())
        m_d3dContext->OMSetRenderTargets(1, m_msaaRTV.GetAddressOf(), m_depthStencilView.Get());
    else
        m_d3dContext->OMSetRenderTargets(1, m_renderTargetView.GetAddressOf(), m_depthStencilView.Get());
}

// Start of the MSAA 3D pass.  The D2D background has already been drawn to the back buffer; copy it and
// blit it into the MSAA target so the 3D scene composes over it, then leave the MSAA target + depth bound.
void DX11Renderer::BeginMsaaScenePass()
{
    if (!UsingMsaa() || !m_d3dContext || !m_swapChain) { BindMainRenderTargets(); return; }

    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(GetFrameBuffer(backBuffer)))
    {
        BindMainRenderTargets();
        return;
    }

    ID3D11DeviceContext* ctx = m_d3dContext.Get();
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ctx->CopyResource(m_msaaBgTex.Get(), backBuffer.Get());

    // Save the state the blit touches
    ComPtr<ID3D11BlendState>        oldBlend;   FLOAT oldBlendFactor[4] = {}; UINT oldSampleMask = 0xffffffff;
    ComPtr<ID3D11DepthStencilState> oldDS;      UINT oldStencilRef = 0;
    ComPtr<ID3D11RasterizerState>   oldRS;
    ComPtr<ID3D11InputLayout>       oldLayout;
    ComPtr<ID3D11VertexShader>      oldVS;
    ComPtr<ID3D11PixelShader>       oldPS;
    ComPtr<ID3D11ShaderResourceView> oldSRV0;
    D3D11_PRIMITIVE_TOPOLOGY        oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ctx->OMGetBlendState(&oldBlend, oldBlendFactor, &oldSampleMask);
    ctx->OMGetDepthStencilState(&oldDS, &oldStencilRef);
    ctx->RSGetState(&oldRS);
    ctx->IAGetInputLayout(&oldLayout);
    ctx->IAGetPrimitiveTopology(&oldTopo);
    ctx->VSGetShader(&oldVS, nullptr, nullptr);
    ctx->PSGetShader(&oldPS, nullptr, nullptr);
    ctx->PSGetShaderResources(0, 1, &oldSRV0);

    ctx->OMSetRenderTargets(1, m_msaaRTV.GetAddressOf(), m_depthStencilView.Get());
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(m_msaaBlitDS.Get(), 0);
    ctx->RSSetState(m_msaaBlitRS.Get());
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(m_msaaBlitVS.Get(), nullptr, 0);
    ctx->PSSetShader(m_msaaBlitPS.Get(), nullptr, 0);
    ctx->PSSetShaderResources(0, 1, m_msaaBgSRV.GetAddressOf());
    ctx->Draw(3, 0);

    // Restore
    ID3D11ShaderResourceView* nullSRV = nullptr;
    ctx->PSSetShaderResources(0, 1, oldSRV0 ? oldSRV0.GetAddressOf() : &nullSRV);
    ctx->PSSetShader(oldPS.Get(), nullptr, 0);
    ctx->VSSetShader(oldVS.Get(), nullptr, 0);
    ctx->IASetInputLayout(oldLayout.Get());
    ctx->IASetPrimitiveTopology(oldTopo);
    ctx->RSSetState(oldRS.Get());
    ctx->OMSetDepthStencilState(oldDS.Get(), oldStencilRef);
    ctx->OMSetBlendState(oldBlend.Get(), oldBlendFactor, oldSampleMask);
}

// ---------------------------------------------------------------------------------------------------
// Render Angle (see RenderAngle.h)
// ---------------------------------------------------------------------------------------------------

// Every place that used to fetch swap-chain buffer 0 to DRAW into calls this instead.  At angle 0 it is exactly the old
// GetBuffer(0).  With an angle latched it returns the canvas texture, (re)creating it whenever the swap-chain size
// changed (only on resize / mode switch - steady-state frames just compare two sizes), and makes sure the RTV on the
// real back buffer used by PresentRenderAngle() exists.  If the canvas cannot be created the angle is dropped to 0
// for the rest of this run so the game still renders (un-rotated) instead of going black.
HRESULT DX11Renderer::GetFrameBuffer(ComPtr<ID3D11Texture2D>& out)
{
    ComPtr<ID3D11Texture2D> back;
    HRESULT hr = m_swapChain ? m_swapChain->GetBuffer(0, IID_PPV_ARGS(&back)) : E_FAIL;
    if (FAILED(hr) || m_angle == 0) { out = back; return hr; }

    D3D11_TEXTURE2D_DESC bd = {};
    back->GetDesc(&bd);
    UINT cw = 0, ch = 0;
    RenderAngle::CanvasSize<UINT>(bd.Width, bd.Height, cw, ch);

    if (!m_angleCanvasTex || m_angleCanvasW != cw || m_angleCanvasH != ch)
    {
        m_angleCanvasSRV.Reset();
        m_angleCanvasTex.Reset();

        D3D11_TEXTURE2D_DESC cd = {};
        cd.Width            = cw;
        cd.Height           = ch;
        cd.MipLevels        = 1;
        cd.ArraySize        = 1;
        cd.Format           = bd.Format;                                       // same as the swap chain (B8G8R8A8 for D2D)
        cd.SampleDesc.Count = 1;
        cd.Usage            = D3D11_USAGE_DEFAULT;
        cd.BindFlags        = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        HRESULT chr = m_d3dDevice->CreateTexture2D(&cd, nullptr, &m_angleCanvasTex);
        if (SUCCEEDED(chr)) chr = m_d3dDevice->CreateShaderResourceView(m_angleCanvasTex.Get(), nullptr, &m_angleCanvasSRV);
        if (FAILED(chr))
        {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"DX11Renderer: Render Angle canvas %ux%u failed (0x%08X) - rendering unrotated.", cw, ch, chr);
            m_angleCanvasSRV.Reset();
            m_angleCanvasTex.Reset();
            m_angle = RenderAngle::Disable();                                   // no canvas: angle AND base resolution off for this run
            out = back;
            return hr;
        }
        m_angleCanvasW = cw;
        m_angleCanvasH = ch;
    }

    m_anglePresentW = bd.Width;
    m_anglePresentH = bd.Height;
    RenderAngle::SetPresentSize(static_cast<int>(bd.Width), static_cast<int>(bd.Height));     // for the pointer mapping
    if (!m_anglePresentRTV)
        m_d3dDevice->CreateRenderTargetView(back.Get(), nullptr, &m_anglePresentRTV);

    out = m_angleCanvasTex;
    return S_OK;
}

// Called at the top of every frame (inside the exclusive render lock).  The resize / display-mode paths size their
// depth buffer, viewport, iOrigWidth / iOrigHeight and camera from the PHYSICAL window; when rotated those must follow
// the canvas instead.  Steady state is two compares; the rebuild only runs on the first frame after a size change.
void DX11Renderer::SyncRenderAngleTargets()
{
    if (m_angle == 0 || !m_angleCanvasTex) return;
    const int cw = static_cast<int>(m_angleCanvasW), ch = static_cast<int>(m_angleCanvasH);
    if (m_renderTargetWidth != cw || m_renderTargetHeight != ch)
    {
        m_renderTargetWidth  = cw;
        m_renderTargetHeight = ch;
        CreateDepthStencilBuffer();                                             // also rebuilds the MSAA targets at canvas size
        SetupViewport();
        BindMainRenderTargets();
    }
    if (static_cast<int>(iOrigWidth) != cw || static_cast<int>(iOrigHeight) != ch)
    {
        iOrigWidth  = cw;
        iOrigHeight = ch;
        // The camera gets the canvas aspect (portrait at 90 / 270).  config.myConfig.aspectRatio is left alone: it
        // describes the physical display and is saved to GameConfig.cfg.
        myCamera.UpdateResolution(static_cast<uint32_t>(cw), static_cast<uint32_t>(ch), static_cast<float>(cw) / static_cast<float>(ch));
    }
}

// LIVE Render Angle change (the Video tab previews the angle as it is chosen; Close puts the old one back).  Runs at the top of a frame on the
// render thread.  The window / swap chain size does NOT change, so the full Resize path (ResizeBuffers, D2D device rebuild, several named
// locks) is not used - it could give up on a lock and leave the picture unrotated.  Only what points at the frame buffer is rebuilt, in place:
//   the 3D render target view, depth / MSAA, viewport, and the Direct2D render target.  The new D2D target comes from the SAME factory on the
//   SAME Direct3D device, so every 2D bitmap / brush already loaded stays valid (Direct2D shares resources between DXGI surface render targets of
//   one device and factory) and nothing has to be reloaded.
// s_renderMutex keeps the loader thread's texture loads (LoadTexture / UnloadTexture lock it) out while the target is swapped.
void DX11Renderer::ApplyRenderAngleChange()
{
    std::lock_guard<std::mutex> guard(s_renderMutex);
    m_angle = RenderAngle::Mode();                                              // angle + base-resolution bit
    if (!m_swapChain || !m_d3dDevice || !m_d3dContext || !m_d2dFactory) return;
    try
    {
        // 1. Drop everything that refers to the old frame buffer (the old canvas, or the swap-chain buffer).
        m_d3dContext->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView* nullSRV = nullptr;
        m_d3dContext->PSSetShaderResources(0, 1, &nullSRV);
        m_pixelBrush.Reset();                                                   // re-created on first use (as after a resize)
        m_videoBitmap.Reset();                                                  // tied to the D2D target (the movie player re-creates it)
        m_insetCopy.Reset();
        m_d2dRenderTarget.Reset();
        dxgiSurface.Reset();
        m_renderTargetView.Reset();
        m_anglePresentRTV.Reset();
        m_anglePS.Reset();                                                      // the rotate shader has the old angle compiled in
        m_angleCanvasSRV.Reset();
        m_angleCanvasTex.Reset();
        m_angleCanvasW = m_angleCanvasH = 0;
        m_d3dContext->Flush();

        // 2. The frame buffer for the new angle (GetFrameBuffer: a new canvas, or the swap-chain buffer at 0 deg) and its RTV.
        //    CreateRenderTargetViews sets m_renderTargetWidth / Height from it; depth, MSAA and the viewport follow that size.
        CreateRenderTargetViews();
        CreateDepthStencilBuffer();
        SetupViewport();
        BindMainRenderTargets();

        // 3. A new Direct2D render target on the same surface.
        ComPtr<ID3D11Texture2D> frameTex;
        ComPtr<IDXGISurface1>   surface;
        HRESULT hr = GetFrameBuffer(frameTex);
        if (SUCCEEDED(hr)) hr = frameTex.As(&surface);
        if (SUCCEEDED(hr))
        {
            const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED),
                0, 0, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);       // the same properties as CreateDirect2DResources
            ComPtr<ID2D1RenderTarget> rt;
            hr = m_d2dFactory->CreateDxgiSurfaceRenderTarget(surface.Get(), &props, &rt);
            if (SUCCEEDED(hr)) m_d2dRenderTarget = rt;
        }
        if (FAILED(hr))
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Render Angle change: Direct2D target failed (0x%08X)", static_cast<unsigned int>(hr));

        // 4. The game screen is the new frame buffer: portrait at 90 / 270, the window size at 0 / 180.
        iOrigWidth  = m_renderTargetWidth;
        iOrigHeight = m_renderTargetHeight;
        if (m_renderTargetWidth > 0 && m_renderTargetHeight > 0)
            myCamera.UpdateResolution(static_cast<uint32_t>(m_renderTargetWidth), static_cast<uint32_t>(m_renderTargetHeight),
                                      static_cast<float>(m_renderTargetWidth) / static_cast<float>(m_renderTargetHeight));
        debug.logDebugMessage(LogLevel::LOG_INFO, L"[DX11Renderer] Render Angle changed live to %d (game screen %dx%d)", m_angle, m_renderTargetWidth, m_renderTargetHeight);
    }
    catch (const std::exception& e)
    {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Render Angle change failed: %hs", e.what());
    }
}

// Rotated copy of the finished canvas into the real back buffer.  Runs after D2D EndDraw and BEFORE the recorders
// capture, so recordings show the rotated picture.  One full-screen triangle, Load() of the exact source texel (the
// canvas and the window have the same pixel count, so no filtering is needed).
void DX11Renderer::PresentRenderAngle()
{
    if (m_angle == 0 || !m_angleCanvasSRV || !m_anglePresentRTV || !m_d3dContext) return;
    if (!CreateMsaaBlitResources()) return;                                     // shared full-screen VS + no-depth / no-cull states

    // The picture rectangle (base resolution: the canvas is scaled into a letterboxed 49:36 rectangle).  The shader has the rectangle baked in, so it
    // is rebuilt only when the rectangle changes (a window resize), never per frame.
    const RenderAngle::Layout lay = RenderAngle::GetLayout(static_cast<int>(m_anglePresentW), static_cast<int>(m_anglePresentH), m_angle);
    const uint64_t layKey = lay.scaled ? ((static_cast<uint64_t>(lay.rectX) << 48) | (static_cast<uint64_t>(lay.rectY) << 32) | (static_cast<uint64_t>(lay.rectW) << 16) | static_cast<uint64_t>(lay.rectH) | (1ull << 63)) : 0ull;
    if (m_anglePS && layKey != m_angleLayoutKey) m_anglePS.Reset();

    if (!m_anglePS)
    {
        // ANGLE and the rectangle are baked in at compile time, so the shader has no constant buffer.  GetDimensions gives the canvas size.
        //   SCALED = 0: the exact 1:1 copy (one Load per pixel), rotated by ANGLE (0 = plain copy).
        //   SCALED = 1: base resolution - black outside the rectangle, inside it a 4-tap bilinear read of the canvas (no sampler needed).
        static const char kPS[] =
        "Texture2D<float4> canvasTex : register(t0);\n"
        "float4 main(float4 pos : SV_Position) : SV_Target\n"
        "{\n"
        "    uint cw, ch; canvasTex.GetDimensions(cw, ch);\n"
        "#if SCALED\n"
        "        float2 uv = (pos.xy - float2(RECT_X, RECT_Y)) / float2(RECT_W, RECT_H);\n"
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
        "        float2 q = st * float2((float)cw, (float)ch) - 0.5;\n"
        "        int2 q0 = (int2)floor(q); float2 f = q - (float2)q0;\n"
        "        int2 mx = int2((int)cw - 1, (int)ch - 1);\n"
        "        int2 a = clamp(q0, int2(0, 0), mx), b = clamp(q0 + 1, int2(0, 0), mx);\n"
        "        float4 c00 = canvasTex.Load(int3(a.x, a.y, 0)), c10 = canvasTex.Load(int3(b.x, a.y, 0));\n"
        "        float4 c01 = canvasTex.Load(int3(a.x, b.y, 0)), c11 = canvasTex.Load(int3(b.x, b.y, 0));\n"
        "        return lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);\n"
        "#else\n"
        "    int2 p = int2(pos.xy);\n"
        "#if ANGLE == 1\n"
        "    int2 c = int2(p.y, (int)ch - 1 - p.x);\n"
        "#elif ANGLE == 2\n"
        "    int2 c = int2((int)cw - 1 - p.x, (int)ch - 1 - p.y);\n"
        "#elif ANGLE == 3\n"
        "    int2 c = int2((int)cw - 1 - p.y, p.x);\n"
        "#else\n"
        "    int2 c = p;\n"
        "#endif\n"
        "    return canvasTex.Load(int3(c, 0));\n"
        "#endif\n"
        "}\n";
        char angleText[2] = { static_cast<char>('0' + (m_angle & 3)), 0 };
        char sx[16], sy[16], sw[16], sh[16];
        _snprintf_s(sx, sizeof(sx), _TRUNCATE, "%d.0", lay.rectX);  _snprintf_s(sy, sizeof(sy), _TRUNCATE, "%d.0", lay.rectY);
        _snprintf_s(sw, sizeof(sw), _TRUNCATE, "%d.0", lay.rectW);  _snprintf_s(sh, sizeof(sh), _TRUNCATE, "%d.0", lay.rectH);
        const D3D_SHADER_MACRO defines[] = { { "ANGLE", angleText }, { "SCALED", lay.scaled ? "1" : "0" }, { "RECT_X", sx }, { "RECT_Y", sy }, { "RECT_W", sw }, { "RECT_H", sh }, { nullptr, nullptr } };
        ComPtr<ID3DBlob> psBlob, err;
        HRESULT hr = D3DCompile(kPS, sizeof(kPS) - 1, "RenderAnglePS", defines, nullptr, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psBlob, &err);
        if (FAILED(hr) || FAILED(m_d3dDevice->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &m_anglePS)))
        {
            if (err) debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Render Angle PS compile error: %hs", static_cast<const char*>(err->GetBufferPointer()));
            return;
        }
        m_angleLayoutKey = layKey;
    }

    ID3D11DeviceContext* ctx = m_d3dContext.Get();
    D3D11_VIEWPORT vp = {};
    vp.Width    = static_cast<float>(m_anglePresentW);
    vp.Height   = static_cast<float>(m_anglePresentH);
    vp.MaxDepth = 1.0f;

    ctx->OMSetRenderTargets(1, m_anglePresentRTV.GetAddressOf(), nullptr);
    ctx->RSSetViewports(1, &vp);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(m_msaaBlitDS.Get(), 0);
    ctx->RSSetState(m_msaaBlitRS.Get());
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(m_msaaBlitVS.Get(), nullptr, 0);
    ctx->PSSetShader(m_anglePS.Get(), nullptr, 0);
    ctx->PSSetShaderResources(0, 1, m_angleCanvasSRV.GetAddressOf());
    ctx->Draw(3, 0);

    // Unbind the canvas SRV (it is a render target again next frame) and put the canvas targets / viewport back so
    // the next frame starts in the same state as the unrotated path.  The frame re-binds its own shaders each pass.
    ID3D11ShaderResourceView* nullSRV = nullptr;
    ctx->PSSetShaderResources(0, 1, &nullSRV);
    SetupViewport();
    BindMainRenderTargets();
}

// End of the MSAA 3D pass: resolve into the back buffer (overwrites it; the background was blitted into the
// MSAA target, so nothing is lost) and rebind the back buffer without depth for the D2D overlay / fade passes.
void DX11Renderer::ResolveMsaaScenePass()
{
    if (!UsingMsaa() || !m_d3dContext || !m_swapChain) return;

    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(GetFrameBuffer(backBuffer))) return;

    ID3D11DeviceContext* ctx = m_d3dContext.Get();
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ctx->ResolveSubresource(backBuffer.Get(), 0, m_msaaColorTex.Get(), 0, DXGI_FORMAT_B8G8R8A8_UNORM);
    // The depth buffer is multisampled, so it cannot be bound together with the single-sample back buffer.
    ctx->OMSetRenderTargets(1, m_renderTargetView.GetAddressOf(), nullptr);
}

// ---------------------------------------------------------------------------------------------------
// Shadow mapping resources (see Lights.h for the shared planner / GPU layout).
//   t8 : directional depth map   (R32_TYPELESS, DSV D32_FLOAT, SRV R32_FLOAT)
//   t9 : spot / point depth array (MAX_LOCAL_SHADOW_SLICES slices, one DSV per slice)
// Sizes come from config.myConfig.shadowQuality and are fixed until the next Initialize().
// Failure is non-fatal: m_shadowResourcesReady stays false and shaders see useShadowMap = 0.
// ---------------------------------------------------------------------------------------------------
bool DX11Renderer::CreateShadowResources()
{
    ReleaseShadowResources();
    if (!m_d3dDevice) return false;

    m_shadowDirSize   = ShadowDirMapSizeFromConfig();
    m_shadowLocalSize = ShadowLocalMapSizeFromConfig();

    HRESULT hr;

    // --- Directional depth map ---
    D3D11_TEXTURE2D_DESC td = {};
    td.Width            = static_cast<UINT>(m_shadowDirSize);
    td.Height           = static_cast<UINT>(m_shadowDirSize);
    td.MipLevels        = 1;
    td.ArraySize        = 1;
    td.Format           = DXGI_FORMAT_R32_TYPELESS;
    td.SampleDesc.Count = 1;
    td.Usage            = D3D11_USAGE_DEFAULT;
    td.BindFlags        = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    hr = m_d3dDevice->CreateTexture2D(&td, nullptr, &m_shadowDirTex);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow: directional map creation failed (0x%08X)", hr); return false; }

    D3D11_DEPTH_STENCIL_VIEW_DESC dsvd = {};
    dsvd.Format        = DXGI_FORMAT_D32_FLOAT;
    dsvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    hr = m_d3dDevice->CreateDepthStencilView(m_shadowDirTex.Get(), &dsvd, &m_shadowDirDSV);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow: directional DSV failed (0x%08X)", hr); return false; }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
    srvd.Format                    = DXGI_FORMAT_R32_FLOAT;
    srvd.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvd.Texture2D.MipLevels       = 1;
    hr = m_d3dDevice->CreateShaderResourceView(m_shadowDirTex.Get(), &srvd, &m_shadowDirSRV);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow: directional SRV failed (0x%08X)", hr); return false; }

    // --- Spot / point depth array ---
    td.Width     = static_cast<UINT>(m_shadowLocalSize);
    td.Height    = static_cast<UINT>(m_shadowLocalSize);
    td.ArraySize = MAX_LOCAL_SHADOW_SLICES;
    hr = m_d3dDevice->CreateTexture2D(&td, nullptr, &m_shadowLocalTex);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow: local array creation failed (0x%08X)", hr); return false; }

    for (int s = 0; s < MAX_LOCAL_SHADOW_SLICES; ++s)
    {
        D3D11_DEPTH_STENCIL_VIEW_DESC adsv = {};
        adsv.Format                         = DXGI_FORMAT_D32_FLOAT;
        adsv.ViewDimension                  = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        adsv.Texture2DArray.MipSlice        = 0;
        adsv.Texture2DArray.FirstArraySlice = static_cast<UINT>(s);
        adsv.Texture2DArray.ArraySize       = 1;
        hr = m_d3dDevice->CreateDepthStencilView(m_shadowLocalTex.Get(), &adsv, &m_shadowLocalDSV[s]);
        if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow: local DSV %d failed (0x%08X)", s, hr); return false; }
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC asrv = {};
    asrv.Format                         = DXGI_FORMAT_R32_FLOAT;
    asrv.ViewDimension                  = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    asrv.Texture2DArray.MipLevels       = 1;
    asrv.Texture2DArray.FirstArraySlice = 0;
    asrv.Texture2DArray.ArraySize       = MAX_LOCAL_SHADOW_SLICES;
    hr = m_d3dDevice->CreateShaderResourceView(m_shadowLocalTex.Get(), &asrv, &m_shadowLocalSRV);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow: local SRV failed (0x%08X)", hr); return false; }

    // --- Depth-only vertex shader: clip = float4(pos * scale, 1) * (World * LightViewProj) ---
    static const char kShadowVS[] =
        "cbuffer ShadowPassCB : register(b0)\n"
        "{\n"
        "    float4x4 worldLightVP;\n"
        "    float4   modelScale;\n"
        "};\n"
        "float4 main(float3 pos : POSITION) : SV_POSITION\n"
        "{\n"
        "    return mul(float4(pos * modelScale.xyz, 1.0f), worldLightVP);\n"
        "}\n";

    ComPtr<ID3DBlob> vsBlob, errBlob;
    hr = D3DCompile(kShadowVS, sizeof(kShadowVS) - 1, "ShadowDepthVS", nullptr, nullptr,
                    "main", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsBlob, &errBlob);
    if (FAILED(hr))
    {
        if (errBlob)
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow VS compile error: %hs",
                static_cast<const char*>(errBlob->GetBufferPointer()));
        return false;
    }
    hr = m_d3dDevice->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_shadowVS);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow VS creation failed (0x%08X)", hr); return false; }

    // Only POSITION is read; stride comes from IASetVertexBuffers (sizeof(Vertex)).
    D3D11_INPUT_ELEMENT_DESC layout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    hr = m_d3dDevice->CreateInputLayout(layout, 1, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), &m_shadowInputLayout);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow input layout failed (0x%08X)", hr); return false; }

    // --- Constant buffers ---
    D3D11_BUFFER_DESC cbd = {};
    cbd.Usage          = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    cbd.ByteWidth      = 80;                                                        // float4x4 + float4
    hr = m_d3dDevice->CreateBuffer(&cbd, nullptr, &m_shadowPassCB);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow pass CB failed (0x%08X)", hr); return false; }

    cbd.ByteWidth      = static_cast<UINT>(sizeof(ShadowBufferData));               // 2288 (multiple of 16)
    hr = m_d3dDevice->CreateBuffer(&cbd, nullptr, &m_shadowFrameCB);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow frame CB failed (0x%08X)", hr); return false; }

    // --- Rasterizer: slope-scaled bias, no culling (single-sided geometry still casts) ---
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode             = D3D11_FILL_SOLID;
    rd.CullMode             = D3D11_CULL_NONE;
    rd.DepthClipEnable      = TRUE;
    rd.DepthBias            = 1000;                                                  // D32_FLOAT: scaled by 2^(exp(z)-23)
    rd.DepthBiasClamp       = 0.0f;
    rd.SlopeScaledDepthBias = 1.5f;
    hr = m_d3dDevice->CreateRasterizerState(&rd, &m_shadowRasterState);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow rasterizer failed (0x%08X)", hr); return false; }

    // --- s2: PCF comparison sampler (outside the map = lit) ---
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter         = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    sd.AddressU       = D3D11_TEXTURE_ADDRESS_BORDER;
    sd.AddressV       = D3D11_TEXTURE_ADDRESS_BORDER;
    sd.AddressW       = D3D11_TEXTURE_ADDRESS_BORDER;
    sd.BorderColor[0] = sd.BorderColor[1] = sd.BorderColor[2] = sd.BorderColor[3] = 1.0f;
    sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    sd.MaxLOD         = 0.0f;
    hr = m_d3dDevice->CreateSamplerState(&sd, &m_shadowCmpSampler);
    if (FAILED(hr)) { debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Shadow sampler failed (0x%08X)", hr); return false; }

    m_shadowResourcesReady = true;
    debug.logDebugMessage(LogLevel::LOG_INFO, L"[DX11Renderer] Shadow resources created (dir %d, local %d x %d slices)",
        m_shadowDirSize, m_shadowLocalSize, MAX_LOCAL_SHADOW_SLICES);
    return true;
}

void DX11Renderer::ReleaseShadowResources()
{
    m_shadowResourcesReady = false;
    m_shadowDirSRV.Reset();
    m_shadowDirDSV.Reset();
    m_shadowDirTex.Reset();
    for (auto& dsv : m_shadowLocalDSV) dsv.Reset();
    m_shadowLocalSRV.Reset();
    m_shadowLocalTex.Reset();
    m_shadowVS.Reset();
    m_shadowInputLayout.Reset();
    m_shadowPassCB.Reset();
    m_shadowFrameCB.Reset();
    m_shadowRasterState.Reset();
    m_shadowCmpSampler.Reset();
}

// ---------------------------------------------------------------------------------------------------
// Scene reflection probe (see "Scene Reflections" in Lights.h).
// Rebuilds the CPU sky cube when the lighting changed, uploads every face/mip with
// UpdateSubresource and publishes g_reflectionFrame for Model::Render + ShadowPackGPU.
// Failure is non-fatal: the probe stays off and models keep their per-model environment maps.
// ---------------------------------------------------------------------------------------------------
void DX11Renderer::UpdateReflectionProbe(const std::vector<LightStruct>& lights, float deltaTime)
{
    ID3D11DeviceContext* ctx = m_d3dContext.Get();
    if (!ctx || !m_d3dDevice) return;

    const bool changed = ReflectionProbeUpdate(lights, deltaTime, m_reflProbe);

    if (m_reflProbe.size > 0 && (!m_reflTex || (changed && m_reflUploadedVersion != m_reflProbe.version)))
    {
        if (!m_reflTex)
        {
            D3D11_TEXTURE2D_DESC td = {};
            td.Width            = static_cast<UINT>(m_reflProbe.size);
            td.Height           = static_cast<UINT>(m_reflProbe.size);
            td.MipLevels        = static_cast<UINT>(m_reflProbe.mipCount);
            td.ArraySize        = 6;
            td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage            = D3D11_USAGE_DEFAULT;
            td.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
            td.MiscFlags        = D3D11_RESOURCE_MISC_TEXTURECUBE;
            HRESULT hr = m_d3dDevice->CreateTexture2D(&td, nullptr, &m_reflTex);
            if (SUCCEEDED(hr))
            {
                D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
                srvd.Format                  = td.Format;
                srvd.ViewDimension           = D3D11_SRV_DIMENSION_TEXTURECUBE;
                srvd.TextureCube.MipLevels       = td.MipLevels;
                srvd.TextureCube.MostDetailedMip = 0;
                hr = m_d3dDevice->CreateShaderResourceView(m_reflTex.Get(), &srvd, &m_reflSRV);
            }
            if (FAILED(hr))
            {
                debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Reflection probe creation failed (0x%08X)", hr);
                m_reflSRV.Reset();
                m_reflTex.Reset();
                ReflectionFrameSet(m_reflProbe, false);
                return;
            }
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[DX11Renderer] Reflection probe created (%d px, %d mips)",
                m_reflProbe.size, m_reflProbe.mipCount);
        }

        for (int f = 0; f < 6; ++f)
        {
            for (int mip = 0; mip < m_reflProbe.mipCount; ++mip)
            {
                const std::vector<uint8_t>& px = m_reflProbe.data[f][mip];
                if (px.empty()) continue;
                const UINT sub = D3D11CalcSubresource(static_cast<UINT>(mip), static_cast<UINT>(f), static_cast<UINT>(m_reflProbe.mipCount));
                ctx->UpdateSubresource(m_reflTex.Get(), sub, nullptr, px.data(),
                                       static_cast<UINT>(ReflectionMipSize(m_reflProbe.size, mip) * 4), 0);
            }
        }
        m_reflUploadedVersion = m_reflProbe.version;
    }

    ReflectionFrameSet(m_reflProbe, m_reflTex != nullptr);

    // t10 stays bound for every model drawn this frame (models never touch it).  Bind it even
    // when the probe is off so a stale SRV from an earlier scene is never left in the slot.
    const bool liveReady = g_reflectionCapture.ready && config.myConfig.reflectionLive && m_capSRV;
    ID3D11ShaderResourceView* probeSRV = (g_reflectionFrame.active && m_reflSRV) ? (liveReady ? m_capSRV.Get() : m_reflSRV.Get()) : nullptr;
    ctx->PSSetShaderResources(SLOT_sceneProbe, 1, &probeSRV);
}

bool DX11Renderer::CreateCaptureResources()
{
    ReleaseCaptureResources();
    if (!m_d3dDevice || m_reflProbe.size <= 0) return false;

    const UINT size = static_cast<UINT>(m_reflProbe.size);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width            = size;
    td.Height           = size;
    td.MipLevels        = static_cast<UINT>(m_reflProbe.mipCount);
    td.ArraySize        = 6;
    td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage            = D3D11_USAGE_DEFAULT;
    td.BindFlags        = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags        = D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS;
    HRESULT hr = m_d3dDevice->CreateTexture2D(&td, nullptr, &m_capTex);
    if (SUCCEEDED(hr))
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
        srvd.Format                      = td.Format;
        srvd.ViewDimension               = D3D11_SRV_DIMENSION_TEXTURECUBE;
        srvd.TextureCube.MostDetailedMip = 0;
        srvd.TextureCube.MipLevels       = td.MipLevels;
        hr = m_d3dDevice->CreateShaderResourceView(m_capTex.Get(), &srvd, &m_capSRV);
    }
    for (int f = 0; f < 6 && SUCCEEDED(hr); ++f)
    {
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        rd.Format                         = td.Format;
        rd.ViewDimension                  = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        rd.Texture2DArray.MipSlice        = 0;
        rd.Texture2DArray.FirstArraySlice = static_cast<UINT>(f);
        rd.Texture2DArray.ArraySize       = 1;
        hr = m_d3dDevice->CreateRenderTargetView(m_capTex.Get(), &rd, &m_capRTV[f]);
    }
    if (SUCCEEDED(hr))
    {
        D3D11_TEXTURE2D_DESC dd = {};
        dd.Width            = size;
        dd.Height           = size;
        dd.MipLevels        = 1;
        dd.ArraySize        = 1;
        dd.Format           = DXGI_FORMAT_D32_FLOAT;
        dd.SampleDesc.Count = 1;
        dd.Usage            = D3D11_USAGE_DEFAULT;
        dd.BindFlags        = D3D11_BIND_DEPTH_STENCIL;
        hr = m_d3dDevice->CreateTexture2D(&dd, nullptr, &m_capDepthTex);
        if (SUCCEEDED(hr)) hr = m_d3dDevice->CreateDepthStencilView(m_capDepthTex.Get(), nullptr, &m_capDSV);
    }
    if (FAILED(hr))
    {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Live reflection capture creation failed (0x%08X)", hr);
        ReleaseCaptureResources();
        m_capFailed = true;
        return false;
    }
    debug.logDebugMessage(LogLevel::LOG_INFO, L"[DX11Renderer] Live reflection capture created (%d px)", m_reflProbe.size);
    return true;
}

void DX11Renderer::ReleaseCaptureResources()
{
    m_capDSV.Reset();
    m_capDepthTex.Reset();
    for (auto& rtv : m_capRTV) rtv.Reset();
    m_capSRV.Reset();
    m_capTex.Reset();
    m_capFailed = false;
    g_reflectionCapture.ready = false;
}

void DX11Renderer::ReleaseReflectionResources()
{
    ReleaseCaptureResources();
    ReflectionCaptureReset();
    g_reflectionFrame.active  = false;
    m_reflSRV.Reset();
    m_reflTex.Reset();
    m_reflProbe = ReflectionProbe{};
    m_reflUploadedVersion = 0;
}

// ---------------------------------------------------------------------------------------------------
// Planar reflection target (see "Planar Reflections" in Lights.h).  Created lazily the first time a
// reflector model exists, at the config planarQuality size (fixed until the next video restart).
// Failure is non-fatal: reflectors simply render without the mirror image.
// ---------------------------------------------------------------------------------------------------
bool DX11Renderer::CreatePlanarResources()
{
    ReleasePlanarResources();
    if (!m_d3dDevice) return false;

    m_planarW = PlanarWidthFromConfig();
    m_planarH = PlanarHeightFromConfig();

    // One array slice per reflection plane.
    D3D11_TEXTURE2D_DESC td = {};
    td.Width            = static_cast<UINT>(m_planarW);
    td.Height           = static_cast<UINT>(m_planarH);
    td.MipLevels        = 1;
    td.ArraySize        = MAX_PLANAR_PLANES;
    td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage            = D3D11_USAGE_DEFAULT;
    td.BindFlags        = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = m_d3dDevice->CreateTexture2D(&td, nullptr, &m_planarColorTex);
    for (int s = 0; s < MAX_PLANAR_PLANES && SUCCEEDED(hr); ++s)
    {
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        rd.Format                         = td.Format;
        rd.ViewDimension                  = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        rd.Texture2DArray.MipSlice        = 0;
        rd.Texture2DArray.FirstArraySlice = static_cast<UINT>(s);
        rd.Texture2DArray.ArraySize       = 1;
        hr = m_d3dDevice->CreateRenderTargetView(m_planarColorTex.Get(), &rd, &m_planarRTV[s]);
    }
    if (SUCCEEDED(hr))
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format                         = td.Format;
        sd.ViewDimension                  = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Texture2DArray.MostDetailedMip = 0;
        sd.Texture2DArray.MipLevels       = 1;
        sd.Texture2DArray.FirstArraySlice = 0;
        sd.Texture2DArray.ArraySize       = MAX_PLANAR_PLANES;
        hr = m_d3dDevice->CreateShaderResourceView(m_planarColorTex.Get(), &sd, &m_planarSRV);
    }

    if (SUCCEEDED(hr))
    {
        // One depth buffer shared by all planes (cleared at the start of every plane's pass).
        D3D11_TEXTURE2D_DESC dd = {};
        dd.Width            = static_cast<UINT>(m_planarW);
        dd.Height           = static_cast<UINT>(m_planarH);
        dd.MipLevels        = 1;
        dd.ArraySize        = 1;
        dd.Format           = DXGI_FORMAT_D32_FLOAT;
        dd.SampleDesc.Count = 1;
        dd.Usage            = D3D11_USAGE_DEFAULT;
        dd.BindFlags        = D3D11_BIND_DEPTH_STENCIL;
        hr = m_d3dDevice->CreateTexture2D(&dd, nullptr, &m_planarDepthTex);
        if (SUCCEEDED(hr)) hr = m_d3dDevice->CreateDepthStencilView(m_planarDepthTex.Get(), nullptr, &m_planarDSV);
    }

    if (FAILED(hr))
    {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] Planar reflection target creation failed (0x%08X)", hr);
        ReleasePlanarResources();
        m_planarFailed = true;
        return false;
    }
    debug.logDebugMessage(LogLevel::LOG_INFO, L"[DX11Renderer] Planar reflection target created (%d x %d x %d planes)",
        m_planarW, m_planarH, MAX_PLANAR_PLANES);
    return true;
}

void DX11Renderer::ReleasePlanarResources()
{
    g_planarFrame.active = false;
    g_planarFrame.hasImage = false;
    m_planarDSV.Reset();
    m_planarDepthTex.Reset();
    m_planarSRV.Reset();
    for (auto& rtv : m_planarRTV) rtv.Reset();
    m_planarColorTex.Reset();
    m_planarFailed = false;
}

void DX11Renderer::SetupViewport() {
    D3D11_VIEWPORT viewport = {};
    viewport.Width    = static_cast<float>(m_renderTargetWidth);
    viewport.Height   = static_cast<float>(m_renderTargetHeight);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    m_d3dContext->RSSetViewports(1, &viewport);
}

void DX11Renderer::SetupPipelineStates() {
    HRESULT hr;

    // --------------------------------
    // Rasterizer State
    // --------------------------------
    D3D11_RASTERIZER_DESC rasterDesc = {};
    rasterDesc.FillMode = D3D11_FILL_SOLID;                     // Solid fill mode
    rasterDesc.CullMode = D3D11_CULL_NONE;                      // Perfect for DEBUGGING Models

/*
    if (config.myConfig.BackCulling)
    {
//        rasterDesc.CullMode = D3D11_CULL_NONE;                  // Perfect for OBJ Models (Will look into this at a later date
        rasterDesc.CullMode = D3D11_CULL_BACK;                  // Cull back faces
    }
    else
    {
        rasterDesc.CullMode = D3D11_CULL_FRONT;                 // Cull front faces
    }
*/        
//    rasterDesc.FrontCounterClockwise = false;                   // Standard winding order
    rasterDesc.FrontCounterClockwise = true;                   // Standard winding order
    rasterDesc.DepthBias = 0;
    rasterDesc.DepthBiasClamp = 0.0f;
    rasterDesc.SlopeScaledDepthBias = 0.0f;
    rasterDesc.DepthClipEnable = true;                          // Enable depth clipping
    rasterDesc.ScissorEnable = false;                           // No scissor test
    // Multisample rasterization only means something when the render target really is multisampled
    rasterDesc.MultisampleEnable = config.myConfig.antiAliasingEnabled && config.myConfig.msaaEnabled && m_msaaSampleCount > 1;
    rasterDesc.AntialiasedLineEnable = config.myConfig.antiAliasingEnabled;

    // Create rasterizer state
    hr = m_d3dDevice->CreateRasterizerState(&rasterDesc, &m_rasterizerState);
    if (FAILED(hr)) {
        ThrowError("Failed to create rasterizer state!");
        return;
    }

    // Set rasterizer state
    m_d3dContext->RSSetState(m_rasterizerState.Get());

#if defined(_DEBUG_RENDER_WIREFRAME_)
    rasterDesc.FillMode = D3D11_FILL_WIREFRAME;
    rasterDesc.CullMode = D3D11_CULL_NONE;
    rasterDesc.MultisampleEnable = false; 
    rasterDesc.AntialiasedLineEnable = config.myConfig.antiAliasingEnabled;
    hr = m_d3dDevice->CreateRasterizerState(&rasterDesc, &m_wireframeState);
    if (FAILED(hr)) {
        ThrowError("Failed to create Wire-Frame Rasterizer State!");
        return;
    }

    // Set rasterizer state
    m_d3dContext->RSSetState(m_wireframeState.Get());
#endif

    // --------------------------------
    // Sampler State
    // --------------------------------
    D3D11_SAMPLER_DESC sampDesc = {};
    sampDesc.Filter = config.myConfig.MipMapping ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP; // Wrap texture coordinates
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sampDesc.MipLODBias = 0.0f;
    sampDesc.MaxAnisotropy = 16; // Max anisotropy for better texture quality
    sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER; // No comparison
    sampDesc.BorderColor[0] = 1.0f; // White border color
    sampDesc.BorderColor[1] = 1.0f;
    sampDesc.BorderColor[2] = 1.0f;
    sampDesc.BorderColor[3] = 1.0f;
    sampDesc.MinLOD = 0; // No minimum LOD
    sampDesc.MaxLOD = D3D11_FLOAT32_MAX; // No maximum LOD

    // Create sampler state
    hr = m_d3dDevice->CreateSamplerState(&sampDesc, &m_samplerState);
    if (FAILED(hr)) {
        ThrowError("Failed to create sampler state!");
        return;
    }

    // Set sampler state to pixel shader stage
    m_d3dContext->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());

    // --------------------------------
    // Depth-Stencil State (Optional)
    // --------------------------------
    D3D11_DEPTH_STENCIL_DESC depthStencilDesc = {};
    depthStencilDesc.DepthEnable = true;
    depthStencilDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depthStencilDesc.DepthFunc = D3D11_COMPARISON_LESS;
    depthStencilDesc.StencilEnable = false; // No stencil testing

    ComPtr<ID3D11DepthStencilState> depthStencilState;
    hr = m_d3dDevice->CreateDepthStencilState(&depthStencilDesc, &depthStencilState);
    if (FAILED(hr)) {
        ThrowError("Failed to create depth-stencil state!");
        return;
    }

    // Set depth-stencil state
    m_d3dContext->OMSetDepthStencilState(depthStencilState.Get(), 1);

    // --------------------------------
    // Blend State (Optional)
    // --------------------------------
    D3D11_BLEND_DESC blendDesc = {};
    blendDesc.AlphaToCoverageEnable = false;
    blendDesc.IndependentBlendEnable = false;
    blendDesc.RenderTarget[0].BlendEnable = true;
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

    hr = m_d3dDevice->CreateBlendState(&blendDesc, &blendState);
    if (FAILED(hr)) {
        ThrowError("Failed to create blend state!");
        return;
    }

    // Set blend state
    m_d3dContext->OMSetBlendState(blendState.Get(), nullptr, 0xFFFFFFFF);
}

void DX11Renderer::LoadShaders() {
    #if defined(_DEBUG_SHADERMANAGER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[DX11Renderer] LoadShaders() called - using ShaderManager for shader loading.");
    #endif

    // Use the external shader manager to load and create required shader programs.
    // The shaders are loaded in Main.cpp via LoadAllShaders() call in ShaderLoaders.cpp file.
    // Here we just verify that the required programs exist and are ready to use.

    // ------------------------------------------------------------
    // Model rendering requires ModelProgram (preferred) or GameplayModelProgram (fallback).
    // ------------------------------------------------------------
    const bool hasModelProgram = shaderManager.DoesProgramExist("ModelProgram");
    const bool hasGameplayModelProgram = shaderManager.DoesProgramExist("GameplayModelProgram");

    #if defined(_DEBUG_SHADERMANAGER_)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"[DX11Renderer] Shader Programs: ModelProgram=%s, GameplayModelProgram=%s",
            hasModelProgram ? L"True" : L"False",
            hasGameplayModelProgram ? L"True" : L"False");
    #endif

    if (!hasModelProgram && !hasGameplayModelProgram)
    {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"[DX11Renderer] LoadShaders() failed - neither ModelProgram nor GameplayModelProgram exists in ShaderManager.");

        // Uh Oh! - You have done something wrong here!
        ThrowError("Required shader program 'ModelProgram' (or fallback 'GameplayModelProgram') not available from ShaderManager");
        return;
    }

    #if defined(_DEBUG_SHADERMANAGER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[DX11Renderer] LoadShaders() completed successfully - required model shader program available.");
    #endif
}


// (Implement per-frame constant buffer updates here)
void DX11Renderer::UpdateConstantBuffers() {
}

void DX11Renderer::ThrowError(const std::string& message) {
    debug.logLevelMessage(LogLevel::LOG_CRITICAL, std::wstring(message.begin(), message.end()));
    throw std::runtime_error(message);
}

// *-------------------------------------------------------------------------------------*
// Wait for the GPU to finish rendering
// *-------------------------------------------------------------------------------------*
void DX11Renderer::WaitForGPUToFinish()
{
    // Flush the command queue
//	if (m_d3dContext) m_d3dContext->Flush();

    // Ensure all GPU work is completed
    ComPtr<ID3D11Query> query;
    D3D11_QUERY_DESC queryDesc = {};
    queryDesc.Query = D3D11_QUERY_EVENT;
    m_d3dDevice->CreateQuery(&queryDesc, &query);
    m_d3dContext->End(query.Get());

    while (m_d3dContext->GetData(query.Get(), NULL, 0, 0) == S_FALSE)
    {
        // Wait for GPU to finish processing
        Sleep(1);
    }
}

void DX11Renderer::Clean2DTextures()
{
    for (int i = 0; i < MAX_TEXTURE_BUFFERS; ++i)
    {
        if (m_d2dTextures[i])
        {
            m_d2dTextures[i].Reset();
            #if defined(_DEBUG_RENDERER_)
                debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERER]: 2D Texture [" + std::to_wstring(i) + L"] released.");
            #endif
        }
    }
}

// Set full screen mode.
bool DX11Renderer::SetFullScreen(void)
{
    #if defined(_DEBUG_RENDERER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] SetFullScreen() called - beginning fullscreen transition");
    #endif

    // Check if already in fullscreen transition to prevent race conditions
    if (bFullScreenTransition.load()) {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] Fullscreen transition already in progress");
        return false;
    }

    // Set fullscreen transition flag to block other operations
    bFullScreenTransition.store(true);
    threadManager.threadVars.bSettingFullScreen.store(true);

    try {
        std::lock_guard<std::mutex> lock(s_renderMutex);                        // Ensure thread safety during fullscreen transition

        // Stop all FX effects before fullscreen transition
        fxManager.StopAllFXForResize();

        // Save current window size before going fullscreen (for potential return to windowed mode)
        RECT rc;
        GetClientRect(hwnd, &rc);
        prevWindowedWidth = rc.right - rc.left;
        prevWindowedHeight = rc.bottom - rc.top;

        #if defined(_DEBUG_RENDERER_)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERER] Saved windowed size: " +
                std::to_wstring(prevWindowedWidth) + L"x" + std::to_wstring(prevWindowedHeight));
        #endif

        // Borderless fullscreen: query the monitor that owns the game window.
        // MonitorFromWindow is used (not GetContainingOutput) so that multi-monitor setups and
        // windows that span monitor boundaries are handled correctly.  The DXGI swap chain stays
        // windowed throughout — no SetFullscreenState(TRUE) is called — which avoids the
        // message-queue deadlock that exclusive DXGI fullscreen can trigger under DWM composition.
        // bSettingFullScreen is already true, so the WM_SIZE generated by SetWindowPos is
        // suppressed in WindowProc before it can re-enter the renderer.
        HMONITOR hMonitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO monInfo = {};
        monInfo.cbSize = sizeof(MONITORINFO);
        if (!GetMonitorInfo(hMonitor, &monInfo))
        {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] SetFullScreen: GetMonitorInfo failed");
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }
        UINT fullscreenWidth  = static_cast<UINT>(monInfo.rcMonitor.right  - monInfo.rcMonitor.left);
        UINT fullscreenHeight = static_cast<UINT>(monInfo.rcMonitor.bottom - monInfo.rcMonitor.top);

        #if defined(_DEBUG_RENDERER_)
            debug.logDebugMessage(LogLevel::LOG_DEBUG,
                L"[RENDERER] Borderless fullscreen target: %dx%d at monitor (%d,%d)",
                fullscreenWidth, fullscreenHeight, monInfo.rcMonitor.left, monInfo.rcMonitor.top);
        #endif

        // Strip title bar and resize borders; DXGI swap chain stays windowed.
        // WS_POPUP + SetWindowPos to cover the full monitor — recommended on Windows 10/11.
        HRESULT hr;
        SetWindowLong(hwnd, GWL_STYLE, WS_POPUP);
        SetWindowPos(hwnd, HWND_TOP,
                     monInfo.rcMonitor.left, monInfo.rcMonitor.top,
                     static_cast<int>(fullscreenWidth), static_cast<int>(fullscreenHeight),
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);

        // Set resizing flag to prevent other operations during buffer resize
        threadManager.threadVars.bIsResizing.store(true);

        // Clean up resources before resize
        if (m_d2dContext) {
            m_d2dContext->SetTarget(nullptr);                                   // Clear D2D render target
            m_d2dContext->Flush();                                              // Flush any pending D2D operations
            D2DBusy.store(false);                                               // Mark D2D as not busy
        }

        // Release render target views and other resources
        m_insetCopy.Reset();
        m_d2dRenderTarget.Reset();                                              // Release D2D render target
        m_d2dContext.Reset();                                                   // Release D2D context
        dxgiSurface.Reset();                                                    // Release DXGI surface
        Clean2DTextures();                                                      // Clean up 2D textures

        // Clear D3D11 pipeline bindings so the context releases its RTV/DSV references
        // before we reset the views — without this, ResizeBuffers sees outstanding refs.
        if (m_d3dContext) {
            m_d3dContext->OMSetRenderTargets(0, nullptr, nullptr);
            ID3D11ShaderResourceView* nullSRV[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = { nullptr };
            m_d3dContext->PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRV);
            m_d3dContext->ClearState();
            m_d3dContext->Flush();
        }
        WaitForGPUToFinish();

        m_renderTargetView.Reset();                                             // Release 3D render target
        m_anglePresentRTV.Reset();                                              // Render Angle: real back buffer ref must go before ResizeBuffers
        m_depthStencilView.Reset();                                             // Release depth stencil view
        m_depthStencilBuffer.Reset();                                           // Release depth stencil buffer

        // Resize the buffers to fullscreen resolution
        hr = m_swapChain->ResizeBuffers(
            0,                                                                  // Keep existing buffer count
            fullscreenWidth,                                                    // New width
            fullscreenHeight,                                                   // New height
            DXGI_FORMAT_UNKNOWN,                                                // Keep existing format
            0                                                                   // Default flags
        );

        if (FAILED(hr)) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to resize buffers for borderless fullscreen");
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Recreate render target view
        ComPtr<ID3D11Texture2D> backBuffer;
        hr = GetFrameBuffer(backBuffer);
        if (FAILED(hr)) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to get back buffer after borderless resize");
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        hr = m_d3dDevice->CreateRenderTargetView(backBuffer.Get(), nullptr, m_renderTargetView.GetAddressOf());
        if (FAILED(hr)) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to create render target view after resize");
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Recreate the MSAA colour target first (it may fall back to 1 sample), then the depth buffer to match
        CreateMsaaTargets(static_cast<UINT>(fullscreenWidth), static_cast<UINT>(fullscreenHeight));

        // Recreate depth buffer
        D3D11_TEXTURE2D_DESC depthDesc = {};
        depthDesc.Width = fullscreenWidth;                                      // Set depth buffer width
        depthDesc.Height = fullscreenHeight;                                    // Set depth buffer height
        depthDesc.MipLevels = 1;                                                // Single mip level
        depthDesc.ArraySize = 1;                                                // Single array element
        depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;                      // 24-bit depth, 8-bit stencil
        depthDesc.SampleDesc.Count = m_msaaSampleCount;                         // Matches the 3D pass target (1 = no MSAA)
        depthDesc.SampleDesc.Quality = (m_msaaSampleCount > 1) ? m_msaaQuality : 0;
        depthDesc.Usage = D3D11_USAGE_DEFAULT;                                  // Default usage
        depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;                         // Bind as depth-stencil

        hr = m_d3dDevice->CreateTexture2D(&depthDesc, nullptr, m_depthStencilBuffer.GetAddressOf());
        if (FAILED(hr)) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to create depth stencil buffer after resize");
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        hr = m_d3dDevice->CreateDepthStencilView(m_depthStencilBuffer.Get(), nullptr, m_depthStencilView.GetAddressOf());
        if (FAILED(hr)) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to create depth stencil view after resize");
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Set the viewport for fullscreen
        D3D11_VIEWPORT vp = {};
        vp.Width = static_cast<float>(fullscreenWidth);                         // Viewport width
        vp.Height = static_cast<float>(fullscreenHeight);                       // Viewport height
        vp.MinDepth = 0.0f;                                                     // Minimum depth
        vp.MaxDepth = 1.0f;                                                     // Maximum depth
        m_d3dContext->RSSetViewports(1, &vp);                                   // Set the viewport

        // Bind the new render target and depth stencil
        BindMainRenderTargets();

        // Update rendering dimensions
        iOrigWidth           = fullscreenWidth;                                 // Update width
        iOrigHeight          = fullscreenHeight;                                // Update height
        m_renderTargetWidth  = fullscreenWidth;                                 // Keep render target in sync
        m_renderTargetHeight = fullscreenHeight;

        // Update window metrics so mouse clamp and GUI layout use the real display size
        winMetrics.width          = fullscreenWidth;
        winMetrics.height         = fullscreenHeight;
        winMetrics.clientWidth    = fullscreenWidth;
        winMetrics.clientHeight   = fullscreenHeight;
        winMetrics.borderWidth    = 0;
        winMetrics.titleBarHeight = 0;
        winMetrics.isFullScreen   = false;
        winMetrics.isBorderless   = true;
        m_isExclusiveFullscreen   = false;

        // Update camera so 3D projection and screen-space calculations use real resolution
        {
            float newAR = LookupAspectRatio(static_cast<int>(fullscreenWidth), static_cast<int>(fullscreenHeight));
            config.myConfig.aspectRatio = newAR;
            myCamera.UpdateResolution(fullscreenWidth, fullscreenHeight, newAR);
        }

        // Restore pipeline states cleared by ClearState() then recreate D2D resources
        SetupPipelineStates();
        CreateDirect2DResources();

        // Clear all flags
        threadManager.threadVars.bIsResizing.store(false);
        bFullScreenTransition.store(false);
        threadManager.threadVars.bSettingFullScreen.store(false);

        debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] Fullscreen mode set successfully");

        return true;
    }
    catch (const std::exception& e) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Exception in SetFullScreen: " +
            std::wstring(e.what(), e.what() + strlen(e.what())));

        // Clear all flags on exception
        threadManager.threadVars.bIsResizing.store(false);
        bFullScreenTransition.store(false);
        threadManager.threadVars.bSettingFullScreen.store(false);

        return false;
    }
}

bool DX11Renderer::SetFullExclusive(uint32_t width, uint32_t height)
{
    #if defined(_DEBUG_RENDERER_)
        // Log the beginning of exclusive fullscreen transition with specified resolution
        debug.logDebugMessage(LogLevel::LOG_INFO, L"[RENDERER] SetFullExclusive(%d, %d) called - beginning exclusive fullscreen transition", width, height);
    #endif

    // Check if already in fullscreen transition to prevent race conditions
    if (bFullScreenTransition.load()) {
        // Log warning that transition is already in progress
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] Fullscreen transition already in progress");
        return false;
    }

    // Set fullscreen transition flag to block other operations during transition
    bFullScreenTransition.store(true);
    // Set threading flag to indicate fullscreen mode is being configured
    threadManager.threadVars.bSettingFullScreen.store(true);

    // Capture the original desktop mode NOW, before switching, so Cleanup can restore it.
    // This must happen before ChangeDisplaySettingsEx and before the mutex is acquired.
    m_originalDesktopMode = {};
    m_originalDesktopMode.dmSize = sizeof(DEVMODE);
    EnumDisplaySettings(nullptr, ENUM_CURRENT_SETTINGS, &m_originalDesktopMode);

    // Physically switch the monitor to the requested resolution BEFORE acquiring the render
    // mutex.  ChangeDisplaySettingsEx pumps the Windows message queue internally; if called
    // while s_renderMutex is held, DXGI intercepts the WM_DISPLAYCHANGE broadcast and tries
    // to acquire its own internal swap-chain lock — then SetFullscreenState (also inside the
    // mutex) needs that same DXGI lock, producing a cross-lock deadlock.  Running the mode
    // switch here, while the mutex is free, lets all DXGI display-change processing complete
    // before we take the mutex and call SetFullscreenState.
    {
        DEVMODE dm    = {};
        dm.dmSize     = sizeof(DEVMODE);
        dm.dmFields   = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
        dm.dmPelsWidth        = width;
        dm.dmPelsHeight       = height;
        dm.dmBitsPerPel       = 32;
        dm.dmDisplayFrequency = static_cast<DWORD>(config.myConfig.refreshRate);

        LONG cdsResult = ChangeDisplaySettingsEx(nullptr, &dm, nullptr, CDS_FULLSCREEN, nullptr);
        if (cdsResult != DISP_CHANGE_SUCCESSFUL) {
            debug.logDiagMessage(LogLevel::LOG_WARNING,
                L"[RENDERER] ChangeDisplaySettingsEx to %dx%d failed (code %ld) - continuing",
                width, height, cdsResult);
        }
    }

    try {
        // Acquire render mutex to ensure thread safety during exclusive fullscreen transition
        std::lock_guard<std::mutex> lock(s_renderMutex);

        // Stop all FX effects before exclusive fullscreen transition to prevent rendering conflicts
        fxManager.StopAllFXForResize();

        // Save current window size before going to exclusive fullscreen (for potential return to windowed mode)
        RECT rc;
        GetClientRect(hwnd, &rc);
        prevWindowedWidth = rc.right - rc.left;
        prevWindowedHeight = rc.bottom - rc.top;

        #if defined(_DEBUG_RENDERER_)
            // Log the saved windowed size for debugging purposes
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[RENDERER] Saved windowed size: %dx%d", prevWindowedWidth, prevWindowedHeight);
        #endif

        // Get the output (monitor) information to validate the requested resolution
        ComPtr<IDXGIOutput> output;
        HRESULT hr = m_swapChain->GetContainingOutput(&output);
        if (FAILED(hr)) {
            // Log error if we cannot get the containing output for the swap chain
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to get containing output for swap chain");
            // Clear transition flags on failure
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Get output description to check available display modes
        DXGI_OUTPUT_DESC outputDesc;
        hr = output->GetDesc(&outputDesc);
        if (FAILED(hr)) {
            // Log error if we cannot get the output description
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to get output description");
            // Clear transition flags on failure
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Enumerate available display modes to verify the requested resolution is supported
        UINT numModes = 0;
        DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM;

        // Get the number of available display modes for the specified format
        hr = output->GetDisplayModeList(format, 0, &numModes, nullptr);
        if (FAILED(hr) || numModes == 0) {
            // Log error if we cannot enumerate display modes
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to enumerate display modes");
            // Clear transition flags on failure
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Allocate memory for display mode list
        std::vector<DXGI_MODE_DESC> displayModes(numModes);

        // Get the actual display mode list
        hr = output->GetDisplayModeList(format, 0, &numModes, displayModes.data());
        if (FAILED(hr)) {
            // Log error if we cannot get the display mode list
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to get display mode list");
            // Clear transition flags on failure
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Find the closest matching display mode for the requested resolution
        DXGI_MODE_DESC targetMode = {};
        targetMode.Width = width;
        targetMode.Height = height;
        targetMode.Format = format;
        targetMode.RefreshRate.Numerator = static_cast<UINT>(config.myConfig.refreshRate);
        targetMode.RefreshRate.Denominator = 1;

        DXGI_MODE_DESC closestMode = {};
        hr = output->FindClosestMatchingMode(&targetMode, &closestMode, m_d3dDevice.Get());
        if (FAILED(hr)) {
            // Log error if we cannot find a matching display mode
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to find closest matching display mode");
            // Clear transition flags on failure
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        #if defined(_DEBUG_RENDERER_)
            // Log the closest matching mode found for debugging purposes
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[RENDERER] Closest matching mode: %dx%d @%dHz",
                closestMode.Width, closestMode.Height,
                closestMode.RefreshRate.Numerator / closestMode.RefreshRate.Denominator);
        #endif

        // Set resizing flag to prevent other operations during buffer resize
        threadManager.threadVars.bIsResizing.store(true);

        // Clean up Direct2D resources before resize operations
        if (m_d2dContext) {
            // Clear Direct2D render target to release references
            m_d2dContext->SetTarget(nullptr);
            // Flush any pending Direct2D operations
            m_d2dContext->Flush();
            // Mark Direct2D as not busy
            D2DBusy.store(false);
        }

        // Release render target views and other resources before resize
        m_insetCopy.Reset();
        m_d2dRenderTarget.Reset();      // Release Direct2D render target
        m_d2dContext.Reset();           // Release Direct2D context
        dxgiSurface.Reset();            // Release DXGI surface
        Clean2DTextures();              // Clean up 2D textures

        // Clear D3D11 pipeline bindings so the context releases its RTV/DSV references
        // before we reset the views — without this, ResizeBuffers sees outstanding refs.
        if (m_d3dContext) {
            m_d3dContext->OMSetRenderTargets(0, nullptr, nullptr);
            ID3D11ShaderResourceView* nullSRV[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = { nullptr };
            m_d3dContext->PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRV);
            m_d3dContext->ClearState();
            m_d3dContext->Flush();
        }
        WaitForGPUToFinish();

        m_renderTargetView.Reset();     // Release 3D render target
        m_anglePresentRTV.Reset();                                              // Render Angle: real back buffer ref must go before ResizeBuffers
        m_depthStencilView.Reset();     // Release depth stencil view
        m_depthStencilBuffer.Reset();   // Release depth stencil buffer

        // Take exclusive ownership of the output.  The display mode was already switched to the
        // requested resolution via ChangeDisplaySettingsEx before the mutex was acquired, so DXGI
        // will wrap the window around the new output size rather than the old desktop resolution.
        hr = m_swapChain->SetFullscreenState(TRUE, output.Get());
        if (FAILED(hr)) {
            // Log error if setting fullscreen state fails
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to set exclusive fullscreen state");
            // Clear resizing and transition flags on failure
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Resize the swap chain buffers to the closest matching resolution
        hr = m_swapChain->ResizeBuffers(
            0,                          // Keep existing buffer count
            closestMode.Width,          // Use closest matching width
            closestMode.Height,         // Use closest matching height
            closestMode.Format,         // Use closest matching format
            DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH  // Allow mode switching for exclusive fullscreen
        );

        if (FAILED(hr)) {
            // Log error if resize buffers fails
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to resize buffers for exclusive fullscreen");
            // Try to revert to windowed mode if resize fails
            m_swapChain->SetFullscreenState(FALSE, nullptr);
            // Clear resizing and transition flags on failure
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Recreate render target view after buffer resize
        ComPtr<ID3D11Texture2D> backBuffer;
        hr = GetFrameBuffer(backBuffer);
        if (FAILED(hr)) {
            // Log error if getting back buffer fails
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to get back buffer after resize");
            // Clear resizing and transition flags on failure
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Create new render target view from the back buffer
        hr = m_d3dDevice->CreateRenderTargetView(backBuffer.Get(), nullptr, m_renderTargetView.GetAddressOf());
        if (FAILED(hr)) {
            // Log error if creating render target view fails
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to create render target view after resize");
            // Clear resizing and transition flags on failure
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Recreate the MSAA colour target first (it may fall back to 1 sample), then the depth buffer to match
        CreateMsaaTargets(static_cast<UINT>(closestMode.Width), static_cast<UINT>(closestMode.Height));

        // Recreate depth stencil buffer with the new resolution
        D3D11_TEXTURE2D_DESC depthDesc = {};
        depthDesc.Width = closestMode.Width;                        // Set depth buffer width to closest mode width
        depthDesc.Height = closestMode.Height;                      // Set depth buffer height to closest mode height
        depthDesc.MipLevels = 1;                                    // Single mip level for depth buffer
        depthDesc.ArraySize = 1;                                    // Single array element
        depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;          // 24-bit depth, 8-bit stencil format
        depthDesc.SampleDesc.Count = m_msaaSampleCount;             // Matches the 3D pass target (1 = no MSAA)
        depthDesc.SampleDesc.Quality = (m_msaaSampleCount > 1) ? m_msaaQuality : 0;
        depthDesc.Usage = D3D11_USAGE_DEFAULT;                      // Default usage for GPU access
        depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;             // Bind as depth-stencil buffer

        // Create the new depth stencil buffer
        hr = m_d3dDevice->CreateTexture2D(&depthDesc, nullptr, m_depthStencilBuffer.GetAddressOf());
        if (FAILED(hr)) {
            // Log error if creating depth stencil buffer fails
            debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to create depth stencil buffer after resize");
            // Clear resizing and transition flags on failure
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Create the depth stencil view
        hr = m_d3dDevice->CreateDepthStencilView(m_depthStencilBuffer.Get(), nullptr, m_depthStencilView.GetAddressOf());
        if (FAILED(hr)) {
            // Log error if creating depth stencil view fails
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to create depth stencil view after resize");
            // Clear resizing and transition flags on failure
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Set the viewport for exclusive fullscreen with the actual resolution achieved
        D3D11_VIEWPORT vp = {};
        vp.Width = static_cast<float>(closestMode.Width);           // Viewport width from closest mode
        vp.Height = static_cast<float>(closestMode.Height);         // Viewport height from closest mode
        vp.MinDepth = 0.0f;                                         // Minimum depth value
        vp.MaxDepth = 1.0f;                                         // Maximum depth value
        vp.TopLeftX = 0;                                            // Top-left X coordinate
        vp.TopLeftY = 0;                                            // Top-left Y coordinate
        m_d3dContext->RSSetViewports(1, &vp);                       // Set the viewport in the rendering context

        // Bind the new render target and depth stencil to the output merger stage
        BindMainRenderTargets();

        // Update rendering dimensions to reflect the actual resolution achieved
        iOrigWidth           = closestMode.Width;                   // Update internal width tracking
        iOrigHeight          = closestMode.Height;                  // Update internal height tracking
        m_renderTargetWidth  = static_cast<int>(closestMode.Width);  // Sync render-target width
        m_renderTargetHeight = static_cast<int>(closestMode.Height); // Sync render-target height

        // Recreate Direct2D resources for the new resolution
        CreateDirect2DResources();

        m_isExclusiveFullscreen = true;

        // Sync winMetrics from the confirmed fullscreen back-buffer dimensions so every
        // subsystem (cameras, GUI, FX, loader thread) sees a coherent coordinate space.
        winMetrics.x               = 0;
        winMetrics.y               = 0;
        winMetrics.width           = iOrigWidth;
        winMetrics.height          = iOrigHeight;
        winMetrics.clientWidth     = iOrigWidth;
        winMetrics.clientHeight    = iOrigHeight;
        winMetrics.borderWidth     = 0;
        winMetrics.titleBarHeight  = 0;
        winMetrics.monitorFullArea = { 0, 0, iOrigWidth, iOrigHeight };
        winMetrics.monitorWorkArea = { 0, 0, iOrigWidth, iOrigHeight };

        // Clear all transition and resizing flags to indicate completion
        threadManager.threadVars.bIsResizing.store(false);
        bFullScreenTransition.store(false);
        threadManager.threadVars.bSettingFullScreen.store(false);

        #if defined(_DEBUG_RENDERER_)
            // Log successful completion with actual resolution achieved
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[RENDERER] Exclusive fullscreen mode set successfully at %dx%d", closestMode.Width, closestMode.Height);

            // Fullscreen presentation diagnostics: verify window, back-buffer, and viewport sizes
            // all agree.  A mismatch here explains symptoms such as "only top-left quarter visible"
            // on DPI-scaled displays.
            {
                UINT   dpi        = GetDpiForWindow(hwnd);
                RECT   windowRect = {}, clientRect = {};
                GetWindowRect(hwnd, &windowRect);
                GetClientRect(hwnd, &clientRect);
                debug.logDebugMessage(LogLevel::LOG_DEBUG,
                    L"[RENDERER] Fullscreen diag: DPI=%u  WindowRect=%dx%d  ClientRect=%dx%d  "
                    L"Config=%dx%d  BackBuf=%dx%d  Viewport=%dx%d",
                    dpi,
                    windowRect.right  - windowRect.left,
                    windowRect.bottom - windowRect.top,
                    clientRect.right  - clientRect.left,
                    clientRect.bottom - clientRect.top,
                    config.myConfig.resolutionWidth, config.myConfig.resolutionHeight,
                    m_renderTargetWidth, m_renderTargetHeight,
                    static_cast<int>(vp.Width), static_cast<int>(vp.Height));
            }
        #endif

        // Return success
        return true;
    }
    catch (const std::exception& e) {
        // Log exception details for debugging purposes
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[RENDERER] Exception in SetFullExclusive: " +
            std::wstring(e.what(), e.what() + strlen(e.what())));

        // Clear all flags on exception to prevent deadlock
        threadManager.threadVars.bIsResizing.store(false);
        bFullScreenTransition.store(false);
        threadManager.threadVars.bSettingFullScreen.store(false);

        return false;   // Return failure
    }
}

bool DX11Renderer::SetWindowedScreen(void)
{
    #if defined(_DEBUG_RENDERER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] SetWindowedScreen() called - beginning windowed transition");
    #endif

    // Check if already in fullscreen transition to prevent race conditions
    if (bFullScreenTransition.load()) {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] Fullscreen transition already in progress");
        return false;
    }

    // Set fullscreen transition flag to block other operations
    bFullScreenTransition.store(true);
    threadManager.threadVars.bSettingFullScreen.store(true);

    try {
        std::lock_guard<std::mutex> lock(s_renderMutex);                        // Ensure thread safety during windowed transition

        // Set to windowed mode first
        HRESULT hr;
        if (m_swapChain)
        {
            hr = m_swapChain->SetFullscreenState(FALSE, nullptr);
            if (FAILED(hr)) {
                debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to set windowed state");
                bFullScreenTransition.store(false);
                threadManager.threadVars.bSettingFullScreen.store(false);
                return false;
            }
            m_isExclusiveFullscreen = false;
        }

        // If we are shutting down, we do not need to worry about resizing buffers
        if (threadManager.threadVars.bIsShuttingDown.load()) {
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return true;
        }

        // Get appropriate window dimensions from stored values
        int clientW = config.myConfig.resolutionWidth, clientH = config.myConfig.resolutionHeight;
        if (!PlaceBorderedGameWindow(hwnd, clientW, clientH)) {
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }
        const UINT windowedWidth = static_cast<UINT>(clientW), windowedHeight = static_cast<UINT>(clientH);

        #if defined(_DEBUG_RENDERER_)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERER] Target windowed resolution: " +
                std::to_wstring(windowedWidth) + L"x" + std::to_wstring(windowedHeight));
        #endif

        // Set resizing flag to prevent other operations during buffer resize
        threadManager.threadVars.bIsResizing.store(true);

        // Clean up resources before resize
        if (m_d2dContext) {
            m_d2dContext->SetTarget(nullptr);                                   // Clear D2D render target
            m_d2dContext->Flush();                                              // Flush any pending D2D operations
            D2DBusy.store(false);                                               // Mark D2D as not busy
        }

        // Release render target views and other resources
        m_insetCopy.Reset();
        m_d2dRenderTarget.Reset();                                              // Release D2D render target
        m_d2dContext.Reset();                                                   // Release D2D context
        dxgiSurface.Reset();                                                    // Release DXGI surface
        Clean2DTextures();                                                      // Clean up 2D textures

        // Clear D3D11 pipeline bindings so the context releases its RTV/DSV references
        // before we reset the views — without this, ResizeBuffers sees outstanding refs.
        if (m_d3dContext) {
            m_d3dContext->OMSetRenderTargets(0, nullptr, nullptr);
            ID3D11ShaderResourceView* nullSRV[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = { nullptr };
            m_d3dContext->PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRV);
            m_d3dContext->ClearState();
            m_d3dContext->Flush();
        }
        WaitForGPUToFinish();

        m_renderTargetView.Reset();                                             // Release 3D render target
        m_anglePresentRTV.Reset();                                              // Render Angle: real back buffer ref must go before ResizeBuffers
        m_depthStencilView.Reset();                                             // Release depth stencil view
        m_depthStencilBuffer.Reset();                                           // Release depth stencil buffer

        // Resize the buffers to windowed resolution
        hr = m_swapChain->ResizeBuffers(
            0,                                                                  // Keep existing buffer count
            windowedWidth,                                                      // New width
            windowedHeight,                                                     // New height
            DXGI_FORMAT_UNKNOWN,                                                // Keep existing format
            0                                                                   // Default flags
        );

        if (FAILED(hr)) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to resize buffers for windowed mode");
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Recreate render target view
        ComPtr<ID3D11Texture2D> backBuffer;
        hr = GetFrameBuffer(backBuffer);
        if (FAILED(hr)) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to get back buffer after resize");
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        hr = m_d3dDevice->CreateRenderTargetView(backBuffer.Get(), nullptr, m_renderTargetView.GetAddressOf());
        if (FAILED(hr)) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to create render target view after resize");
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Recreate the MSAA colour target first (it may fall back to 1 sample), then the depth buffer to match
        CreateMsaaTargets(static_cast<UINT>(windowedWidth), static_cast<UINT>(windowedHeight));

        // Recreate depth buffer
        D3D11_TEXTURE2D_DESC depthDesc = {};
        depthDesc.Width = windowedWidth;                                        // Set depth buffer width
        depthDesc.Height = windowedHeight;                                      // Set depth buffer height
        depthDesc.MipLevels = 1;                                                // Single mip level
        depthDesc.ArraySize = 1;                                                // Single array element
        depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;                      // 24-bit depth, 8-bit stencil
        depthDesc.SampleDesc.Count = m_msaaSampleCount;                         // Matches the 3D pass target (1 = no MSAA)
        depthDesc.SampleDesc.Quality = (m_msaaSampleCount > 1) ? m_msaaQuality : 0;
        depthDesc.Usage = D3D11_USAGE_DEFAULT;                                  // Default usage
        depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;                         // Bind as depth-stencil

        hr = m_d3dDevice->CreateTexture2D(&depthDesc, nullptr, m_depthStencilBuffer.GetAddressOf());
        if (FAILED(hr)) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to create depth stencil buffer after resize");
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        hr = m_d3dDevice->CreateDepthStencilView(m_depthStencilBuffer.Get(), nullptr, m_depthStencilView.GetAddressOf());
        if (FAILED(hr)) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Failed to create depth stencil view after resize");
            threadManager.threadVars.bIsResizing.store(false);
            bFullScreenTransition.store(false);
            threadManager.threadVars.bSettingFullScreen.store(false);
            return false;
        }

        // Set the viewport for windowed mode
        D3D11_VIEWPORT vp = {};
        vp.Width = static_cast<float>(windowedWidth);                           // Viewport width
        vp.Height = static_cast<float>(windowedHeight);                         // Viewport height
        vp.MinDepth = 0.0f;                                                     // Minimum depth
        vp.MaxDepth = 1.0f;                                                     // Maximum depth
        m_d3dContext->RSSetViewports(1, &vp);                                   // Set the viewport

        // Bind the new render target and depth stencil
        BindMainRenderTargets();

        // Update rendering dimensions
        iOrigWidth  = windowedWidth;
        iOrigHeight = windowedHeight;
        m_renderTargetWidth  = static_cast<int>(windowedWidth);
        m_renderTargetHeight = static_cast<int>(windowedHeight);

        winMetrics.isFullScreen   = false;
        winMetrics.isBorderless   = false;
        winMetrics.width          = windowedWidth;
        winMetrics.height         = windowedHeight;
        winMetrics.clientWidth    = windowedWidth;
        winMetrics.clientHeight   = windowedHeight;

        {
            float newAR = LookupAspectRatio(static_cast<int>(windowedWidth), static_cast<int>(windowedHeight));
            config.myConfig.aspectRatio = newAR;
            myCamera.UpdateResolution(windowedWidth, windowedHeight, newAR);
        }

        SetupPipelineStates();
        CreateDirect2DResources();

        // Clear all flags
        threadManager.threadVars.bIsResizing.store(false);
        bFullScreenTransition.store(false);
        threadManager.threadVars.bSettingFullScreen.store(false);

        guiManager.OnWindowResize(windowedWidth, windowedHeight);

        debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] Windowed mode set successfully");

        return true;
    }
    catch (const std::exception& e) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] Exception in SetWindowedScreen: " +
            std::wstring(e.what(), e.what() + strlen(e.what())));

        // Clear all flags on exception
        threadManager.threadVars.bIsResizing.store(false);
        bFullScreenTransition.store(false);
        threadManager.threadVars.bSettingFullScreen.store(false);

        return false;
    }
}

// -------------------------------------------------------------------------------------------------
// SetDisplayMode — unified display-mode entry point following Microsoft/DXGI guidelines:
//
//   Windowed             : restore windowed window and swap chain (delegates to SetWindowedScreen)
//   BorderlessFullscreen : WS_POPUP + SetWindowPos to full monitor, swap chain stays windowed
//                          (delegates to SetFullScreen — the recommended default on Windows 10/11)
//   ExclusiveFullscreen  : DXGI guide-compliant sequence:
//                            FindClosestMatchingMode → ResizeTarget → SetFullscreenState(TRUE)
//                            → ResizeTarget (zeroed refresh) → ResizeBuffers → recreate resources
//
// The no-arg overload reads displayMode/resolutionWidth/resolutionHeight/refreshRate from config.
// This is the single call that main.cpp (and any other site) should use after renderer init.
// -------------------------------------------------------------------------------------------------
bool DX11Renderer::SetDisplayMode()
{
    const DisplayMode mode = static_cast<DisplayMode>(std::clamp(config.myConfig.displayMode, 0, 2));
    return SetDisplayMode(
        mode,
        config.myConfig.resolutionWidth,
        config.myConfig.resolutionHeight,
        config.myConfig.refreshRate);
}

bool DX11Renderer::SetDisplayMode(DisplayMode mode, int width, int height, int refreshHz)
{
    switch (mode)
    {
        case DisplayMode::Windowed:
            return SetWindowedScreen();

        case DisplayMode::BorderlessFullscreen:
            if (m_isExclusiveFullscreen && !SetWindowedScreen()) return false;
            return SetFullScreen();

        case DisplayMode::ExclusiveFullscreen:
        {
            if (width <= 0 || height <= 0)
            {
                debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] SetDisplayMode: invalid exclusive fullscreen dimensions");
                return false;
            }

            if (bFullScreenTransition.load())
            {
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] SetDisplayMode: fullscreen transition already in progress");
                return false;
            }

            bFullScreenTransition.store(true);
            threadManager.threadVars.bSettingFullScreen.store(true);

            // Capture desktop mode for restore on shutdown before any display change occurs.
            m_originalDesktopMode = {};
            m_originalDesktopMode.dmSize = sizeof(DEVMODE);
            EnumDisplaySettings(nullptr, ENUM_CURRENT_SETTINGS, &m_originalDesktopMode);

            try
            {
                std::lock_guard<std::mutex> lock(s_renderMutex);
                fxManager.StopAllFXForResize();

                {
                    RECT rc;
                    GetClientRect(hwnd, &rc);
                    prevWindowedWidth  = rc.right  - rc.left;
                    prevWindowedHeight = rc.bottom - rc.top;
                }

                // Obtain the DXGI output (monitor) that currently owns the game window.
                // Fall back to the adapter's first output when the swap chain is not yet
                // associated with an output (e.g. very early in startup).
                ComPtr<IDXGIOutput> output;
                HRESULT hr = m_swapChain->GetContainingOutput(&output);
                if (FAILED(hr) || !output)
                {
                    debug.logLevelMessage(LogLevel::LOG_WARNING,
                        L"[RENDERER] SetDisplayMode ExclusiveFS: GetContainingOutput failed — falling back to adapter output 0");
                    ComPtr<IDXGIDevice> dxgiDev;
                    if (SUCCEEDED(m_d3dDevice.As(&dxgiDev)))
                    {
                        ComPtr<IDXGIAdapter> dxgiAdapter;
                        if (SUCCEEDED(dxgiDev->GetAdapter(&dxgiAdapter)))
                            dxgiAdapter->EnumOutputs(0, &output);
                    }
                    if (!output)
                    {
                        debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] SetDisplayMode ExclusiveFS: cannot obtain IDXGIOutput");
                        bFullScreenTransition.store(false);
                        threadManager.threadVars.bSettingFullScreen.store(false);
                        return false;
                    }
                }

                // Find the closest supported display mode — avoids black-screen on unsupported resolutions.
                DXGI_MODE_DESC targetMode = {};
                targetMode.Width  = static_cast<UINT>(width);
                targetMode.Height = static_cast<UINT>(height);
                targetMode.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                targetMode.RefreshRate.Numerator   = static_cast<UINT>(refreshHz > 0 ? refreshHz : config.myConfig.refreshRate);
                targetMode.RefreshRate.Denominator = 1;
                targetMode.ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER_UNSPECIFIED;
                targetMode.Scaling          = DXGI_MODE_SCALING_UNSPECIFIED;

                DXGI_MODE_DESC closestMode = {};
                hr = output->FindClosestMatchingMode(&targetMode, &closestMode, m_d3dDevice.Get());
                if (FAILED(hr))
                {
                    debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] SetDisplayMode ExclusiveFS: FindClosestMatchingMode failed");
                    bFullScreenTransition.store(false);
                    threadManager.threadVars.bSettingFullScreen.store(false);
                    return false;
                }

                #if defined(_DEBUG_RENDERER_)
                    debug.logDebugMessage(LogLevel::LOG_DEBUG,
                        L"[RENDERER] SetDisplayMode ExclusiveFS: closest mode %dx%d @%dHz",
                        closestMode.Width, closestMode.Height,
                        closestMode.RefreshRate.Numerator / std::max(1u, closestMode.RefreshRate.Denominator));
                #endif

                threadManager.threadVars.bIsResizing.store(true);

                // Release all swap-chain-dependent resources before any mode change.
                if (m_d2dContext) { m_d2dContext->SetTarget(nullptr); m_d2dContext->Flush(); D2DBusy.store(false); }
                m_insetCopy.Reset();
                m_d2dRenderTarget.Reset();
                m_d2dContext.Reset();
                dxgiSurface.Reset();
                Clean2DTextures();
                m_pixelBrush.Reset();
                m_videoBitmap.Reset();

                if (m_d3dContext)
                {
                    m_d3dContext->OMSetRenderTargets(0, nullptr, nullptr);
                    ID3D11ShaderResourceView* nullSRV[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = { nullptr };
                    m_d3dContext->PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRV);
                    m_d3dContext->ClearState();
                    m_d3dContext->Flush();
                }
                WaitForGPUToFinish();

                m_renderTargetView.Reset();
                m_anglePresentRTV.Reset();                                              // Render Angle: real back buffer ref must go before ResizeBuffers
                m_depthStencilView.Reset();
                m_depthStencilBuffer.Reset();

                // Step 1 — ResizeTarget with the confirmed closest mode.
                // Tells DXGI the intended output resolution before exclusive ownership is taken;
                // avoids the black-screen that can result when SetFullscreenState picks a mode
                // that the monitor does not natively support.
                hr = m_swapChain->ResizeTarget(&closestMode);
                if (FAILED(hr))
                    debug.logLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] SetDisplayMode ExclusiveFS: ResizeTarget (step 1) failed — continuing");

                // Step 2 — Take exclusive ownership of the output.
                // DXGI_ERROR_NOT_CURRENTLY_AVAILABLE (0x887A0022) is returned while the window is not yet
                // visible/foreground (typical during startup), so activate it and retry a few times.
                for (int attempt = 0; attempt < 10; ++attempt)
                {
                    if (!IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_SHOW);
                    SetForegroundWindow(hwnd);
                    SetFocus(hwnd);

                    hr = m_swapChain->SetFullscreenState(TRUE, output.Get());
                    if (hr != DXGI_ERROR_NOT_CURRENTLY_AVAILABLE)
                        break;
                    Sleep(100);
                }
                if (FAILED(hr))
                {
                    // Not fatal: the swap chain is still windowed, so rebuild the windowed resources released
                    // above and carry on in a window instead of closing the application.
                    debug.logDebugMessage(LogLevel::LOG_WARNING,
                        L"[RENDERER] SetDisplayMode ExclusiveFS: SetFullscreenState(TRUE) failed (HRESULT 0x%08X) - staying windowed",
                        static_cast<unsigned int>(hr));

                    HRESULT rhr = m_swapChain->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH);
                    ComPtr<ID3D11Texture2D> winBuffer;
                    if (SUCCEEDED(rhr)) rhr = GetFrameBuffer(winBuffer);
                    if (SUCCEEDED(rhr)) rhr = m_d3dDevice->CreateRenderTargetView(winBuffer.Get(), nullptr, m_renderTargetView.GetAddressOf());
                    if (SUCCEEDED(rhr))
                    {
                        D3D11_TEXTURE2D_DESC bd = {};
                        winBuffer->GetDesc(&bd);
                        m_renderTargetWidth         = static_cast<int>(bd.Width);
                        m_renderTargetHeight        = static_cast<int>(bd.Height);
                        m_renderTargetSampleCount   = bd.SampleDesc.Count;
                        m_renderTargetSampleQuality = bd.SampleDesc.Quality;

                        CreateDepthStencilBuffer();
                        SetupViewport();
                        BindMainRenderTargets();
                        SetupPipelineStates();
                        CreateDirect2DResources();
                    }
                    else
                    {
                        debug.logDebugMessage(LogLevel::LOG_ERROR,
                            L"[RENDERER] SetDisplayMode ExclusiveFS: windowed recovery failed (HRESULT 0x%08X)",
                            static_cast<unsigned int>(rhr));
                    }
                    threadManager.threadVars.bIsResizing.store(false);
                    bFullScreenTransition.store(false);
                    threadManager.threadVars.bSettingFullScreen.store(false);
                    return false;
                }

                // Step 3 — ResizeTarget again with refresh rate zeroed per Microsoft guidance.
                // Prevents DXGI from attempting a second unsolicited mode switch after exclusive
                // fullscreen is entered, which can cause an additional black-screen flash.
                DXGI_MODE_DESC zeroRefMode = closestMode;
                zeroRefMode.RefreshRate.Numerator   = 0;
                zeroRefMode.RefreshRate.Denominator = 0;
                m_swapChain->ResizeTarget(&zeroRefMode);

                // Step 4 — Resize back buffers to the confirmed exclusive resolution.
                hr = m_swapChain->ResizeBuffers(
                    0,
                    closestMode.Width,
                    closestMode.Height,
                    DXGI_FORMAT_UNKNOWN,
                    DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH);
                if (FAILED(hr))
                {
                    debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] SetDisplayMode ExclusiveFS: ResizeBuffers failed");
                    m_swapChain->SetFullscreenState(FALSE, nullptr);
                    threadManager.threadVars.bIsResizing.store(false);
                    bFullScreenTransition.store(false);
                    threadManager.threadVars.bSettingFullScreen.store(false);
                    return false;
                }

                // Recreate render target view from the new back buffer.
                ComPtr<ID3D11Texture2D> backBuffer;
                hr = GetFrameBuffer(backBuffer);
                if (FAILED(hr))
                {
                    debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] SetDisplayMode ExclusiveFS: GetBuffer failed");
                    m_swapChain->SetFullscreenState(FALSE, nullptr);
                    threadManager.threadVars.bIsResizing.store(false);
                    bFullScreenTransition.store(false);
                    threadManager.threadVars.bSettingFullScreen.store(false);
                    return false;
                }

                hr = m_d3dDevice->CreateRenderTargetView(backBuffer.Get(), nullptr, m_renderTargetView.GetAddressOf());
                if (FAILED(hr))
                {
                    debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERER] SetDisplayMode ExclusiveFS: CreateRenderTargetView failed");
                    m_swapChain->SetFullscreenState(FALSE, nullptr);
                    threadManager.threadVars.bIsResizing.store(false);
                    bFullScreenTransition.store(false);
                    threadManager.threadVars.bSettingFullScreen.store(false);
                    return false;
                }

                // Sync tracked dimensions from the confirmed back buffer.
                {
                    D3D11_TEXTURE2D_DESC bd = {};
                    backBuffer->GetDesc(&bd);
                    m_renderTargetWidth         = static_cast<int>(bd.Width);
                    m_renderTargetHeight        = static_cast<int>(bd.Height);
                    m_renderTargetSampleCount   = bd.SampleDesc.Count;
                    m_renderTargetSampleQuality = bd.SampleDesc.Quality;
                }

                CreateDepthStencilBuffer();
                SetupViewport();
                BindMainRenderTargets();
                SetupPipelineStates();
                CreateDirect2DResources();

                m_isExclusiveFullscreen = true;
                iOrigWidth  = static_cast<UINT>(m_renderTargetWidth);
                iOrigHeight = static_cast<UINT>(m_renderTargetHeight);

                DXGI_OUTPUT_DESC outputInfo = {};
                output->GetDesc(&outputInfo);
                const LONG monitorX = outputInfo.DesktopCoordinates.left, monitorY = outputInfo.DesktopCoordinates.top;
                winMetrics.x               = monitorX;
                winMetrics.y               = monitorY;
                winMetrics.width           = iOrigWidth;
                winMetrics.height          = iOrigHeight;
                winMetrics.clientWidth     = iOrigWidth;
                winMetrics.clientHeight    = iOrigHeight;
                winMetrics.borderWidth     = 0;
                winMetrics.titleBarHeight  = 0;
                winMetrics.isFullScreen    = true;
                winMetrics.isBorderless    = false;
                winMetrics.monitorFullArea = { monitorX, monitorY, monitorX + static_cast<LONG>(iOrigWidth), monitorY + static_cast<LONG>(iOrigHeight) };
                winMetrics.monitorWorkArea = winMetrics.monitorFullArea;

                {
                    float ar = LookupAspectRatio(m_renderTargetWidth, m_renderTargetHeight);
                    config.myConfig.aspectRatio = ar;
                    myCamera.UpdateResolution(iOrigWidth, iOrigHeight, ar);
                }

                threadManager.threadVars.bIsResizing.store(false);
                bFullScreenTransition.store(false);
                threadManager.threadVars.bSettingFullScreen.store(false);

                debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERER] SetDisplayMode: exclusive fullscreen engaged");
                guiManager.OnWindowResize(iOrigWidth, iOrigHeight);
                return true;
            }
            catch (const std::exception& e)
            {
                debug.logLevelMessage(LogLevel::LOG_CRITICAL,
                    L"[RENDERER] SetDisplayMode ExclusiveFS exception: " +
                    std::wstring(e.what(), e.what() + strlen(e.what())));
                threadManager.threadVars.bIsResizing.store(false);
                bFullScreenTransition.store(false);
                threadManager.threadVars.bSettingFullScreen.store(false);
                return false;
            }
        }

        default:
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"[RENDERER] SetDisplayMode: unknown mode — ignoring");
            return false;
    }
}

#if defined(_DEBUG_RENDERER_) && defined(_DEBUG) && defined(_DEBUG_PIXSHADER_)
void DX11Renderer::SetDebugMode(int mode)
{
    DebugBuffer dbg = {};
    dbg.debugMode = mode;

    D3D11_MAPPED_SUBRESOURCE mappedDbg;
    if (SUCCEEDED(m_d3dContext->Map(m_debugBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedDbg))) {
        memcpy(mappedDbg.pData, &dbg, sizeof(DebugBuffer));
        m_d3dContext->Unmap(m_debugBuffer.Get(), 0);

        m_d3dContext->PSSetConstantBuffers(SLOT_DEBUG_BUFFER, 1, m_debugBuffer.GetAddressOf());
    }
}
#endif

#if defined(_DEBUG_RENDERER_) && defined(_SIMPLE_TRIANGLE_)
// Minimal DX11 triangle test - no shaders, no instances, just raw geometry
struct SimpleVertex {
    XMFLOAT3 pos;
};

void DX11Renderer::TestDrawTriangle()
{
    static ComPtr<ID3D11Buffer> testVB;
    static ComPtr<ID3D11VertexShader> testVS;
    static ComPtr<ID3D11PixelShader> testPS;
    static ComPtr<ID3D11InputLayout> inputLayout;

    if (!testVB)
    {
        // Triangle vertices
        SimpleVertex verts[] = {
            { XMFLOAT3(0.0f,  0.5f, 0.0f) },
            { XMFLOAT3(0.5f, -0.5f, 0.0f) },
            { XMFLOAT3(-0.5f, -0.5f, 0.0f) },
        };

        D3D11_BUFFER_DESC vbDesc = {};
        vbDesc.Usage = D3D11_USAGE_DEFAULT;
        vbDesc.ByteWidth = sizeof(verts);
        vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;

        D3D11_SUBRESOURCE_DATA vbData = { verts };
        m_d3dDevice->CreateBuffer(&vbDesc, &vbData, &testVB);

        // Simple passthrough shaders
        const char* vsCode =
            "struct VSInput { float3 pos : POSITION; };\n"
            "struct VSOutput { float4 pos : SV_POSITION; };\n"
            "VSOutput main(VSInput input) {\n"
            "    VSOutput o;\n"
            "    o.pos = float4(input.pos, 1.0f);\n"
            "    return o;\n"
            "}";

        const char* psCode =
            "float4 main() : SV_TARGET { return float4(1, 0, 1, 1); }";

        ComPtr<ID3DBlob> vsBlob, psBlob, errors;
        D3DCompile(vsCode, strlen(vsCode), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsBlob, &errors);
        m_d3dDevice->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &testVS);

        D3DCompile(psCode, strlen(psCode), nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &psBlob, &errors);
        m_d3dDevice->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &testPS);

        // Input layout
        D3D11_INPUT_ELEMENT_DESC layout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        };

        m_d3dDevice->CreateInputLayout(layout, 1, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), &inputLayout);
    }

    // Bind pipeline
    UINT stride = sizeof(SimpleVertex);
    UINT offset = 0;
    m_d3dContext->IASetVertexBuffers(0, 1, testVB.GetAddressOf(), &stride, &offset);
    m_d3dContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_d3dContext->IASetInputLayout(inputLayout.Get());
    m_d3dContext->VSSetShader(testVS.Get(), nullptr, 0);
    m_d3dContext->PSSetShader(testPS.Get(), nullptr, 0);

    // Draw one triangle
    m_d3dContext->Draw(3, 0);
}
#endif

// *-------------------------------------------------------------------------------------*
// This PRIVATE function will select the best GPU Based Adapter available on the system.
// *-------------------------------------------------------------------------------------*
ComPtr<IDXGIAdapter1> DX11Renderer::SelectBestAdapter()
{
    // Get the window's position
    RECT windowRect;
    GetWindowRect(hwnd, &windowRect);
    POINT centerPoint = {
        (windowRect.left + windowRect.right) / 2,
        (windowRect.top + windowRect.bottom) / 2
    };

    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory);
    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"DX11: Failed to create DXGI Factory.");
        return nullptr;
    }

    ComPtr<IDXGIAdapter1> bestAdapter = nullptr;
    UINT bestScore = 0;
    UINT index = 0;

    while (true) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(index++, &adapter) == DXGI_ERROR_NOT_FOUND)
            break;

        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);

        std::wstring name(desc.Description);
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Found Adapter: " + name);

        // Check if this adapter controls the display where the window is
        UINT outputIndex = 0;
        ComPtr<IDXGIOutput> output;
        bool controlsWindow = false;

        while (adapter->EnumOutputs(outputIndex++, &output) != DXGI_ERROR_NOT_FOUND) {
            DXGI_OUTPUT_DESC outputDesc;
            output->GetDesc(&outputDesc);

            RECT monitorRect = outputDesc.DesktopCoordinates;
            if (centerPoint.x >= monitorRect.left && centerPoint.x <= monitorRect.right &&
                centerPoint.y >= monitorRect.top && centerPoint.y <= monitorRect.bottom) {
                // Give priority to adapters that control the window's display
                controlsWindow = true;
                break;
            }

            output.Reset();
        }

        // Score calculation
        UINT score = 0;
//        if (controlsWindow) score += 10000;  // Huge priority for adapters controlling the window
        if (desc.VendorId == 0x10DE) score += 1000; // NVIDIA
        if (desc.VendorId == 0x1002) score += 900;  // AMD
        if (desc.VendorId == 0x8086) score += 100;  // Intel

        score += desc.DedicatedVideoMemory / (1024 * 1024); // more VRAM = better

        if (score > bestScore) {
            bestScore = score;
            bestAdapter = adapter;
        }
    }

    if (bestAdapter) {
        DXGI_ADAPTER_DESC1 desc;
        bestAdapter->GetDesc1(&desc);
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Using Adapter: " + std::wstring(desc.Description));
    }
    else {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"No suitable GPU adapter found.");
    }

    return bestAdapter;
}

void* DX11Renderer::GetDevice()
{
    // Return the raw pointer from ComPtr - can be cast back to ComPtr<ID3D11Device>
    // in calling code using: ComPtr<ID3D11Device> device; device.Attach(static_cast<ID3D11Device*>(renderer->GetDevice()));
    return m_d3dDevice.Get();
}

void* DX11Renderer::GetDeviceContext()
{
    // Return the raw pointer from ComPtr - can be cast back to ComPtr<ID3D11DeviceContext>
    // in calling code using: ComPtr<ID3D11DeviceContext> context; context.Attach(static_cast<ID3D11DeviceContext*>(renderer->GetDeviceContext()));
    return m_d3dContext.Get();
}

void* DX11Renderer::GetSwapChain()
{
    // Return the raw pointer from ComPtr - can be cast back to ComPtr<IDXGISwapChain>
    // in calling code using: ComPtr<IDXGISwapChain> swapChain; swapChain.Attach(static_cast<IDXGISwapChain*>(renderer->GetSwapChain()));
    return m_swapChain.Get();
}

#pragma warning(pop)

    #define GPU2D_CLASS DX11Renderer
    #include "DX11Gpu2D.inl"                                                     // GPU 2D fast path (BeginGpu2D / EndGpu2D)

#endif
