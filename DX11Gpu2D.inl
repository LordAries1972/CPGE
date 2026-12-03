// -------------------------------------------------------------------------------------------------------------
// DX11Gpu2D.inl - the Direct3D fast path for heavy 2D vector scenes (see Renderer::BeginGpu2D)
// -------------------------------------------------------------------------------------------------------------
// Used by DirectX 11 (DirectX 12 has its own native back-end, DX12Gpu2D.inl).  Included once, at the end of the renderer's .cpp (inside its __USE_*__ guard), after
// defining GPU2D_CLASS as that renderer's class.  The shapes are built by Gpu2DShapes.inl.  The class supplies four accessors:
//     ID3D11Device*                  Gpu2DDevice() const;      the device the resources belong to
//     ID3D11DeviceContext*           Gpu2DContext() const;     the immediate context Direct2D shares
//     ID2D1RenderTarget*             Gpu2DTarget() const;      the Direct2D target currently being drawn
//     ComPtr<ID3D11RenderTargetView> Gpu2DTargetView();        a view of that target's pixels
//
// WHY.  Direct2D builds a path geometry and a brush for every polygon batch on the CPU.  A scene made of
// thousands of small shapes spends most of its frame there.  Between BeginGpu2D() and EndGpu2D() the filled
// polygons, rectangles, circles, ellipses, lines and curves are instead turned into triangles in a CPU queue
// and drawn with ONE Direct3D draw call.
//
// ORDERING.  Painter's order is preserved.  Anything that still uses Direct2D inside the bracket (text, a
// texture, a clip rectangle) first calls Gpu2DFlush(), so it lands on top of the shapes queued before it and
// under the shapes queued after it.  A flush closes the Direct2D draw (EndDraw), issues the Direct3D draw and
// opens it again: Direct3D calls are not made while Direct2D is recording.  Each flush therefore has a cost,
// so the bracket should hold mostly shapes (a vector scene normally flushes once a frame).
//
// MEMORY.  The CPU queue and the vertex buffer only grow: no allocation after the first busy frame.
// -------------------------------------------------------------------------------------------------------------
#ifndef GPU2D_CLASS
    #error "Define GPU2D_CLASS as the renderer class before including DX11Gpu2D.inl"
#endif

#include "Gpu2DShapes.inl"


// Create the shaders, states and constant buffer (again after the device has been recreated).
bool GPU2D_CLASS::Gpu2DEnsureResources()
{
    ID3D11Device* const device = Gpu2DDevice();
    if (!device) return false;
    if (m_g2Device == device) return true;
    Gpu2DRelease();

    // Positions arrive in Direct2D units; the two constant rows apply the render target's transform and DPI.
    static const char kVS[] =
        "cbuffer View : register(b0) { float4 rowX; float4 rowY; };\n"
        "struct VSOut { float4 pos : SV_Position; float4 col : COLOR; };\n"
        "VSOut main(float2 p : POSITION, float4 c : COLOR)\n"
        "{\n"
        "    VSOut o;\n"
        "    const float3 h = float3(p, 1.0f);\n"
        "    o.pos = float4(dot(h, rowX.xyz), dot(h, rowY.xyz), 0.0f, 1.0f);\n"
        "    o.col = c;\n"
        "    return o;\n"
        "}\n";
    static const char kPS[] =
        "float4 main(float4 pos : SV_Position, float4 col : COLOR) : SV_Target { return col; }\n";

    ComPtr<ID3DBlob> vs, ps, err;
    if (FAILED(D3DCompile(kVS, sizeof(kVS) - 1, "Gpu2DVS", nullptr, nullptr, "main", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err)))
    {
        if (err) debug.logDebugMessage(LogLevel::LOG_ERROR, L"[GPU 2D] GPU 2D vertex shader error: %hs", static_cast<const char*>(err->GetBufferPointer()));
        return false;
    }
    err.Reset();
    if (FAILED(D3DCompile(kPS, sizeof(kPS) - 1, "Gpu2DPS", nullptr, nullptr, "main", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err)))
    {
        if (err) debug.logDebugMessage(LogLevel::LOG_ERROR, L"[GPU 2D] GPU 2D pixel shader error: %hs", static_cast<const char*>(err->GetBufferPointer()));
        return false;
    }
    if (FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_g2VS))) return false;
    if (FAILED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_g2PS))) return false;

    const D3D11_INPUT_ELEMENT_DESC layout[] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,   0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    if (FAILED(device->CreateInputLayout(layout, 2, vs->GetBufferPointer(), vs->GetBufferSize(), &m_g2Layout))) return false;

    D3D11_BUFFER_DESC cbd = {};
    cbd.ByteWidth = 8 * sizeof(float);
    cbd.Usage = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&cbd, nullptr, &m_g2Constants))) return false;

    D3D11_BLEND_DESC bd = {};                                               // straight-alpha colour over a premultiplied target
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device->CreateBlendState(&bd, &m_g2Blend))) return false;

    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE;
    dsd.StencilEnable = FALSE;
    if (FAILED(device->CreateDepthStencilState(&dsd, &m_g2Depth))) return false;

    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;                                          // shapes arrive in either winding
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE;                                                // clip rectangles (set at every flush)
    if (FAILED(device->CreateRasterizerState(&rd, &m_g2Raster))) return false;

    m_g2Device = device;                                                    // only now: a partial failure is retried next time
    return true;
}

void GPU2D_CLASS::Gpu2DRelease()
{
    m_g2VS.Reset(); m_g2PS.Reset(); m_g2Layout.Reset(); m_g2Constants.Reset();
    m_g2Blend.Reset(); m_g2Depth.Reset(); m_g2Raster.Reset(); m_g2Buffer.Reset();
    m_g2BufferCapacity = 0;
    m_g2Device = nullptr;
}

bool GPU2D_CLASS::BeginGpu2D()
{
    if (!Gpu2DTarget() || !Gpu2DContext() || !Gpu2DTargetView() || !Gpu2DEnsureResources()) return false;
    if (m_g2Vertices.capacity() == 0) m_g2Vertices.reserve(kG2StartVertices);
    m_g2Vertices.clear();
    // Without anti-aliasing the edges stay hard; with it, each edge gets a 1 px strip fading to transparent.
    m_g2Feather = VectorAAEnabled();
    m_gpu2d = true;
    return true;
}

void GPU2D_CLASS::EndGpu2D()
{
    Gpu2DFlush();
    m_gpu2d = false;
}

// Draw everything queued so far into the back buffer, between two Direct2D draw sessions.
void GPU2D_CLASS::Gpu2DFlush()
{
    if (!m_gpu2d || m_g2Vertices.empty()) return;
    ID2D1RenderTarget* const d2d = Gpu2DTarget();
    ID3D11DeviceContext* const context = Gpu2DContext();
    ID3D11Device* const device = Gpu2DDevice();
    if (!d2d || !context || !device) { m_g2Vertices.clear(); return; }

    // Finish what Direct2D has recorded, so it lands underneath the queued triangles.  A session cannot end with a
    // clip still pushed, so open clips are popped here and pushed again once Direct2D resumes.
    for (size_t i = 0; i < m_g2ClipRects.size(); ++i) d2d->PopAxisAlignedClip();
    const HRESULT hrEnd = d2d->EndDraw();
    if (FAILED(hrEnd)) debug.logDebugMessage(LogLevel::LOG_ERROR, L"[GPU 2D] GPU 2D flush: Direct2D EndDraw failed (0x%08X)", hrEnd);

    const size_t count = m_g2Vertices.size();
    if (!m_g2Buffer || m_g2BufferCapacity < count)
    {
        size_t capacity = m_g2BufferCapacity ? m_g2BufferCapacity : kG2StartVertices;
        while (capacity < count) capacity *= 2;
        D3D11_BUFFER_DESC vbd = {};
        vbd.ByteWidth = static_cast<UINT>(capacity * sizeof(Gpu2DVertex));
        vbd.Usage = D3D11_USAGE_DYNAMIC;
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        m_g2Buffer.Reset();
        m_g2BufferCapacity = 0;
        if (SUCCEEDED(device->CreateBuffer(&vbd, nullptr, &m_g2Buffer))) m_g2BufferCapacity = capacity;
    }

    D3D11_MAPPED_SUBRESOURCE map = {};
    if (m_g2Buffer && SUCCEEDED(context->Map(m_g2Buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map)))
    {
        std::memcpy(map.pData, m_g2Vertices.data(), count * sizeof(Gpu2DVertex));
        context->Unmap(m_g2Buffer.Get(), 0);

        // The state this draw replaces is saved and put back, so the rest of the frame is unaffected.
        ComPtr<ID3D11RenderTargetView> oldRTV; ComPtr<ID3D11DepthStencilView> oldDSV;
        ComPtr<ID3D11BlendState> oldBlend; FLOAT oldFactor[4] = {}; UINT oldMask = 0;
        ComPtr<ID3D11DepthStencilState> oldDepth; UINT oldStencil = 0;
        ComPtr<ID3D11RasterizerState> oldRaster;
        D3D11_RECT oldScissor = {}; UINT oldScissors = 1;
        D3D11_VIEWPORT oldViewport = {}; UINT oldViewports = 1;
        ComPtr<ID3D11InputLayout> oldLayout; D3D11_PRIMITIVE_TOPOLOGY oldTopology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
        ComPtr<ID3D11Buffer> oldVB, oldCB; UINT oldStride = 0, oldOffset = 0;
        ComPtr<ID3D11VertexShader> oldVS; ComPtr<ID3D11PixelShader> oldPS; ComPtr<ID3D11GeometryShader> oldGS;
        context->OMGetRenderTargets(1, &oldRTV, &oldDSV);
        context->OMGetBlendState(&oldBlend, oldFactor, &oldMask);
        context->OMGetDepthStencilState(&oldDepth, &oldStencil);
        context->RSGetState(&oldRaster);
        context->RSGetViewports(&oldViewports, &oldViewport);
        context->RSGetScissorRects(&oldScissors, &oldScissor);
        context->IAGetInputLayout(&oldLayout);
        context->IAGetPrimitiveTopology(&oldTopology);
        context->IAGetVertexBuffers(0, 1, &oldVB, &oldStride, &oldOffset);
        context->VSGetConstantBuffers(0, 1, &oldCB);
        context->VSGetShader(&oldVS, nullptr, nullptr);
        context->PSGetShader(&oldPS, nullptr, nullptr);
        context->GSGetShader(&oldGS, nullptr, nullptr);

        // Direct2D units -> clip space, through the same transform and DPI Direct2D itself would apply.
        D2D1_MATRIX_3X2_F m;
        d2d->GetTransform(&m);
        FLOAT dpiX = 96.0f, dpiY = 96.0f;
        d2d->GetDpi(&dpiX, &dpiY);
        const D2D1_SIZE_U pixels = d2d->GetPixelSize();
        const float kx = 2.0f * (dpiX / 96.0f) / static_cast<float>((std::max)(1u, pixels.width));
        const float ky = 2.0f * (dpiY / 96.0f) / static_cast<float>((std::max)(1u, pixels.height));
        const float rows[8] = { m._11 * kx, m._21 * kx, m._31 * kx - 1.0f, 0.0f,
                                -m._12 * ky, -m._22 * ky, 1.0f - m._32 * ky, 0.0f };
        context->UpdateSubresource(m_g2Constants.Get(), 0, nullptr, rows, 0, 0);
        const ComPtr<ID3D11RenderTargetView> targetView = Gpu2DTargetView();

        D3D11_VIEWPORT viewport = {};
        viewport.Width = static_cast<float>(pixels.width);
        viewport.Height = static_cast<float>(pixels.height);
        viewport.MaxDepth = 1.0f;
        // The scissor rectangle: the whole target, narrowed by every open clip (converted to pixels).
        float left = 0.0f, top = 0.0f, right = viewport.Width, bottom = viewport.Height;
        for (const D2D1_RECT_F& c : m_g2ClipRects)
        {
            const float sx = dpiX / 96.0f, sy = dpiY / 96.0f;
            left = (std::max)(left, (c.left * m._11 + m._31) * sx);    top = (std::max)(top, (c.top * m._22 + m._32) * sy);
            right = (std::min)(right, (c.right * m._11 + m._31) * sx); bottom = (std::min)(bottom, (c.bottom * m._22 + m._32) * sy);
        }
        const D3D11_RECT scissor = { static_cast<LONG>(left), static_cast<LONG>(top), static_cast<LONG>((std::max)(left, right)), static_cast<LONG>((std::max)(top, bottom)) };
        const FLOAT factor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        const UINT stride = sizeof(Gpu2DVertex), offset = 0;
        context->OMSetRenderTargets(1, targetView.GetAddressOf(), nullptr);
        context->OMSetBlendState(m_g2Blend.Get(), factor, 0xFFFFFFFFu);
        context->OMSetDepthStencilState(m_g2Depth.Get(), 0);
        context->RSSetState(m_g2Raster.Get());
        context->RSSetViewports(1, &viewport);
        context->RSSetScissorRects(1, &scissor);
        context->IASetInputLayout(m_g2Layout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->IASetVertexBuffers(0, 1, m_g2Buffer.GetAddressOf(), &stride, &offset);
        context->VSSetConstantBuffers(0, 1, m_g2Constants.GetAddressOf());
        context->VSSetShader(m_g2VS.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->PSSetShader(m_g2PS.Get(), nullptr, 0);
        if (targetView) context->Draw(static_cast<UINT>(count), 0);

        context->OMSetRenderTargets(1, oldRTV.GetAddressOf(), oldDSV.Get());
        context->OMSetBlendState(oldBlend.Get(), oldFactor, oldMask);
        context->OMSetDepthStencilState(oldDepth.Get(), oldStencil);
        context->RSSetState(oldRaster.Get());
        if (oldViewports > 0) context->RSSetViewports(1, &oldViewport);
        if (oldScissors > 0) context->RSSetScissorRects(1, &oldScissor);
        context->IASetInputLayout(oldLayout.Get());
        context->IASetPrimitiveTopology(oldTopology);
        context->IASetVertexBuffers(0, 1, oldVB.GetAddressOf(), &oldStride, &oldOffset);
        context->VSSetConstantBuffers(0, 1, oldCB.GetAddressOf());
        context->VSSetShader(oldVS.Get(), nullptr, 0);
        context->PSSetShader(oldPS.Get(), nullptr, 0);
        context->GSSetShader(oldGS.Get(), nullptr, 0);
    }
    m_g2Vertices.clear();

    // Direct2D resumes (its transform and anti-alias settings persist across sessions).
    d2d->BeginDraw();
    for (const D2D1_RECT_F& c : m_g2ClipRects) d2d->PushAxisAlignedClip(c, D2D1_ANTIALIAS_MODE_ALIASED);
}
