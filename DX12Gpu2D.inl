// -------------------------------------------------------------------------------------------------------------
// DX12Gpu2D.inl - the native Direct3D 12 fast path for heavy 2D vector scenes (see Renderer::BeginGpu2D)
// -------------------------------------------------------------------------------------------------------------
// Included once, at the end of DX12Renderer.cpp (inside its __USE_DIRECTX_12__ guard).  The shapes are turned
// into triangles by Gpu2DShapes.inl (shared with DirectX 11); this file draws them with Direct3D 12 itself.
//
// SHARING THE BACK BUFFER WITH DIRECT2D.  The 2D overlay runs on D3D11On12 with the back buffer "acquired" as
// a wrapped resource.  A flush therefore:
//   1. ends the Direct2D session and detaches its target,
//   2. releases the wrapped buffer (D3D11On12 leaves it in PRESENT) and submits the D3D11 work to the queue,
//   3. records and submits its own command list: PRESENT -> RENDER_TARGET, one draw call,
//   4. acquires the buffer again (it must be in RENDER_TARGET, which step 3 leaves it in) and resumes Direct2D.
// Queue order gives painter's order.  No Direct3D 11 view of the wrapped buffer is ever created (doing that
// crashed inside the display driver).
//
// SYNCHRONISATION.  This path owns its fence, command allocators and upload buffers, one set per back buffer,
// and never reuses a set before the GPU has passed that set's fence value.  Nothing here depends on the
// renderer's frame fence, and nothing holds a reference to a swap-chain buffer (resizing stays safe).
// -------------------------------------------------------------------------------------------------------------
#include "Gpu2DShapes.inl"

// Waits until the GPU has completed this path's work up to `value`.
void DX12Renderer::Gpu2DWait(UINT64 value)
{
    if (!m_g2Fence || value == 0 || m_g2Fence->GetCompletedValue() >= value) return;       // (a removed device reports UINT64_MAX: no wait)
    if (m_g2FenceEvent && SUCCEEDED(m_g2Fence->SetEventOnCompletion(value, m_g2FenceEvent)))
        WaitForSingleObject(m_g2FenceEvent, 5000);
}

void DX12Renderer::Gpu2DRelease()
{
    Gpu2DWait(m_g2FenceValue);                                              // nothing may be in flight when it is released
    for (Gpu2DSlot& s : m_g2Slot)
    {
        s.allocator.Reset(); s.vertices.Reset(); s.retired.clear();
        s.mapped = nullptr; s.capacity = 0; s.used = 0; s.fenceValue = 0;
    }
    m_g2List.Reset(); m_g2Pipeline.Reset(); m_g2RootSignature.Reset(); m_g2RtvHeap.Reset(); m_g2Fence.Reset();
    if (m_g2FenceEvent) { CloseHandle(m_g2FenceEvent); m_g2FenceEvent = nullptr; }
    m_g2FenceValue = 0;
    m_g2Device = nullptr;
}

// Root signature, shaders, pipeline state, RTV heap, per-frame allocators, command list and fence (made once).
bool DX12Renderer::Gpu2DEnsureResources()
{
    ID3D12Device* const device = m_d3d12Device.Get();
    if (!device || !m_frameContexts[m_frameIndex].renderTarget) return false;
    if (m_g2Device == device) return true;
    if (m_g2Failed) return false;                                           // do not retry (and log) every frame
    Gpu2DRelease();
    m_g2Failed = true;                                                      // cleared when everything below succeeds

    // Positions arrive in Direct2D units; the two root-constant rows apply the render target's transform and DPI.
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
    if (FAILED(D3DCompile(kVS, sizeof(kVS) - 1, "Gpu2DVS", nullptr, nullptr, "main", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err)))
    {
        if (err) debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX12Renderer] GPU 2D vertex shader error: %hs", static_cast<const char*>(err->GetBufferPointer()));
        return false;
    }
    err.Reset();
    if (FAILED(D3DCompile(kPS, sizeof(kPS) - 1, "Gpu2DPS", nullptr, nullptr, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err)))
    {
        if (err) debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX12Renderer] GPU 2D pixel shader error: %hs", static_cast<const char*>(err->GetBufferPointer()));
        return false;
    }

    D3D12_ROOT_PARAMETER parameter = {};                                    // eight 32-bit constants at b0, vertex shader only
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameter.Constants.ShaderRegister = 0;
    parameter.Constants.RegisterSpace = 0;
    parameter.Constants.Num32BitValues = 8;
    parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    D3D12_ROOT_SIGNATURE_DESC rootDesc = {};
    rootDesc.NumParameters = 1;
    rootDesc.pParameters = &parameter;
    rootDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ComPtr<ID3DBlob> rootBlob;
    err.Reset();
    if (FAILED(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rootBlob, &err))) return false;
    if (FAILED(device->CreateRootSignature(0, rootBlob->GetBufferPointer(), rootBlob->GetBufferSize(), IID_PPV_ARGS(&m_g2RootSignature)))) return false;

    const D3D12_INPUT_ELEMENT_DESC layout[] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,   0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = {};
    pso.pRootSignature = m_g2RootSignature.Get();
    pso.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
    pso.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
    D3D12_RENDER_TARGET_BLEND_DESC& blend = pso.BlendState.RenderTarget[0];  // straight-alpha colour over a premultiplied target
    blend.BlendEnable = TRUE;
    blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;       blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;       blend.BlendOp = D3D12_BLEND_OP_ADD;
    blend.SrcBlendAlpha = D3D12_BLEND_ONE;        blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;  blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso.SampleMask = 0xFFFFFFFFu;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;                    // shapes arrive in either winding
    pso.RasterizerState.DepthClipEnable = TRUE;
    pso.DepthStencilState.DepthEnable = FALSE;
    pso.DepthStencilState.StencilEnable = FALSE;
    pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    pso.DepthStencilState.FrontFace = { D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS };
    pso.DepthStencilState.BackFace = pso.DepthStencilState.FrontFace;
    pso.InputLayout = { layout, 2 };
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = m_frameContexts[m_frameIndex].renderTarget->GetDesc().Format;
    pso.SampleDesc.Count = 1;
    if (FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_g2Pipeline)))) return false;

    D3D12_DESCRIPTOR_HEAP_DESC heap = {};                                   // one RTV, rewritten at every flush (flushes are recorded one at a time)
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap.NumDescriptors = 1;
    if (FAILED(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_g2RtvHeap)))) return false;

    for (Gpu2DSlot& s : m_g2Slot)
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator)))) return false;
    if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_g2Slot[0].allocator.Get(), nullptr, IID_PPV_ARGS(&m_g2List)))) return false;
    if (FAILED(m_g2List->Close())) return false;                            // lists are created open
    if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_g2Fence)))) return false;
    m_g2FenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_g2FenceEvent) return false;

    m_g2Device = device;
    m_g2Failed = false;
    return true;
}

bool DX12Renderer::BeginGpu2D()
{
    const UINT slot = m_frameIndex;
    if (!m_d2dContext || !m_commandQueue || !m_dx11Dx12Compat.dx11On12Device || !m_dx11Dx12Compat.dx11Context ||
        !m_wrappedBackBuffers[slot] || !m_d2dRenderTargets[slot] || !Gpu2DEnsureResources()) return false;
    if (m_g2Vertices.capacity() == 0) m_g2Vertices.reserve(kG2StartVertices);
    m_g2Vertices.clear();
    // Without anti-aliasing the edges stay hard; with it, each edge gets a 1 px strip fading to transparent.
    m_g2Feather = VectorAAEnabled();
    m_gpu2d = true;
    return true;
}

void DX12Renderer::EndGpu2D()
{
    Gpu2DFlush();
    m_gpu2d = false;
}

// Everything that can fail, done BEFORE the back buffer is handed over: recycle this frame's set, make room,
// copy the vertices and open the command list.  Returns the first vertex's index in the upload buffer.
bool DX12Renderer::Gpu2DPrepare(UINT slot, size_t count, size_t& first)
{
    Gpu2DSlot& s = m_g2Slot[slot];
    if (m_g2NewFrame)                                                       // the first flush of a frame: this set's last use must be over
    {
        Gpu2DWait(s.fenceValue);
        if (FAILED(s.allocator->Reset())) return false;
        s.used = 0;
        s.retired.clear();
        m_g2NewFrame = false;
    }
    if (!s.vertices || s.used + count > s.capacity)
    {
        size_t capacity = s.capacity ? s.capacity : kG2StartVertices;
        while (capacity < s.used + count) capacity *= 2;
        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = static_cast<UINT64>(capacity) * sizeof(Gpu2DVertex);
        desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> buffer;
        if (FAILED(m_d3d12Device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&buffer)))) return false;
        const D3D12_RANGE nothingRead = { 0, 0 };
        void* mapped = nullptr;
        if (FAILED(buffer->Map(0, &nothingRead, &mapped)) || !mapped) return false;     // stays mapped for its whole life
        if (s.vertices) s.retired.push_back(s.vertices);                    // an earlier draw of this frame may still be reading it
        s.vertices = buffer;
        s.mapped = static_cast<Gpu2DVertex*>(mapped);
        s.capacity = capacity;
        s.used = 0;
    }
    first = s.used;
    std::memcpy(s.mapped + first, m_g2Vertices.data(), count * sizeof(Gpu2DVertex));
    s.used += count;
    return SUCCEEDED(m_g2List->Reset(s.allocator.Get(), m_g2Pipeline.Get()));
}

// Draw everything queued so far into the back buffer, between two Direct2D draw sessions.
void DX12Renderer::Gpu2DFlush()
{
    if (!m_gpu2d || m_g2Vertices.empty()) return;
    const UINT slot = m_frameIndex;
    ID2D1DeviceContext2* const d2d = m_d2dContext.Get();
    ID3D11On12Device* const bridge = m_dx11Dx12Compat.dx11On12Device.Get();
    ID3D11DeviceContext* const context = m_dx11Dx12Compat.dx11Context.Get();
    ID3D12Resource* const target = m_frameContexts[slot].renderTarget.Get();
    ID3D11Resource* wrapped = m_wrappedBackBuffers[slot].Get();
    const size_t count = m_g2Vertices.size();
    size_t first = 0;
    if (!d2d || !bridge || !context || !target || !wrapped || !m_d2dRenderTargets[slot] || !Gpu2DPrepare(slot, count, first))
    {
        m_g2Vertices.clear();                                               // nothing handed over yet: just drop these shapes
        return;
    }

    // Direct2D units -> clip space, through the same transform and DPI Direct2D itself would apply (read while the target is attached).
    D2D1_MATRIX_3X2_F m;
    d2d->GetTransform(&m);
    FLOAT dpiX = 96.0f, dpiY = 96.0f;
    d2d->GetDpi(&dpiX, &dpiY);
    const D2D1_SIZE_U pixels = d2d->GetPixelSize();
    const float width = static_cast<float>((std::max)(1u, pixels.width)), height = static_cast<float>((std::max)(1u, pixels.height));
    const float kx = 2.0f * (dpiX / 96.0f) / width, ky = 2.0f * (dpiY / 96.0f) / height;
    const float rows[8] = { m._11 * kx, m._21 * kx, m._31 * kx - 1.0f, 0.0f,
                            -m._12 * ky, -m._22 * ky, 1.0f - m._32 * ky, 0.0f };
    // The scissor rectangle: the whole target, narrowed by every open clip (converted to pixels).
    float left = 0.0f, top = 0.0f, right = width, bottom = height;
    for (const D2D1_RECT_F& c : m_g2ClipRects)
    {
        const float sx = dpiX / 96.0f, sy = dpiY / 96.0f;
        left = (std::max)(left, (c.left * m._11 + m._31) * sx);    top = (std::max)(top, (c.top * m._22 + m._32) * sy);
        right = (std::min)(right, (c.right * m._11 + m._31) * sx); bottom = (std::min)(bottom, (c.bottom * m._22 + m._32) * sy);
    }
    const D3D12_RECT scissor = { static_cast<LONG>(left), static_cast<LONG>(top), static_cast<LONG>((std::max)(left, right)), static_cast<LONG>((std::max)(top, bottom)) };

    // 1 + 2: finish Direct2D (open clips cannot span a session) and hand the buffer back to Direct3D 12.
    for (size_t i = 0; i < m_g2ClipRects.size(); ++i) d2d->PopAxisAlignedClip();
    const HRESULT hrEnd = d2d->EndDraw();
    if (FAILED(hrEnd)) debug.logDebugMessage(LogLevel::LOG_ERROR, L"[DX12Renderer] GPU 2D flush: Direct2D EndDraw failed (0x%08X)", hrEnd);
    d2d->SetTarget(nullptr);
    bridge->ReleaseWrappedResources(&wrapped, 1);                           // leaves the buffer in PRESENT
    context->Flush();                                                       // the Direct2D work reaches the queue first

    // 3: our own command list.
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = target;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    m_g2List->ResourceBarrier(1, &barrier);

    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_g2RtvHeap->GetCPUDescriptorHandleForHeapStart();
    m_d3d12Device->CreateRenderTargetView(target, nullptr, rtv);            // writes a descriptor; holds no reference to the buffer
    const D3D12_VIEWPORT viewport = { 0.0f, 0.0f, width, height, 0.0f, 1.0f };
    D3D12_VERTEX_BUFFER_VIEW view = {};
    view.BufferLocation = m_g2Slot[slot].vertices->GetGPUVirtualAddress() + static_cast<UINT64>(first) * sizeof(Gpu2DVertex);
    view.SizeInBytes = static_cast<UINT>(count * sizeof(Gpu2DVertex));
    view.StrideInBytes = sizeof(Gpu2DVertex);
    m_g2List->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    m_g2List->SetGraphicsRootSignature(m_g2RootSignature.Get());
    m_g2List->SetGraphicsRoot32BitConstants(0, 8, rows, 0);
    m_g2List->RSSetViewports(1, &viewport);
    m_g2List->RSSetScissorRects(1, &scissor);
    m_g2List->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_g2List->IASetVertexBuffers(0, 1, &view);
    m_g2List->DrawInstanced(static_cast<UINT>(count), 1, 0, 0);             // the buffer stays in RENDER_TARGET for step 4
    if (SUCCEEDED(m_g2List->Close()))
    {
        ID3D12CommandList* lists[] = { m_g2List.Get() };
        m_commandQueue->ExecuteCommandLists(1, lists);
        if (SUCCEEDED(m_commandQueue->Signal(m_g2Fence.Get(), m_g2FenceValue + 1))) m_g2Slot[slot].fenceValue = ++m_g2FenceValue;
    }
    else
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"[DX12Renderer] GPU 2D command list failed to close: the fast 2D path is switched off.");
        m_g2Failed = true; m_g2Device = nullptr;                            // BeginGpu2D refuses from now on
    }
    m_g2Vertices.clear();

    // 4: Direct2D resumes (its transform and anti-alias settings persist across sessions).
    bridge->AcquireWrappedResources(&wrapped, 1);
    d2d->SetTarget(m_d2dRenderTargets[slot].Get());
    d2d->BeginDraw();
    for (const D2D1_RECT_F& c : m_g2ClipRects) d2d->PushAxisAlignedClip(c, D2D1_ANTIALIAS_MODE_ALIASED);
}
