/* Direct3D 12 hello triangle with a verdict: frame 0 is read back and its middle and a corner checked (PASS = exit 0).
   Build: x86_64-w64-mingw32-clang -O1 -o hello12.exe hello12.c -I. -ld3d12 -ldxgi -ldxguid -luser32
   shaders.h: tri.hlsl through dxc (kit/sc/bin/dxc -T vs_6_0 -E VSMain / -T ps_6_0 -E PSMain) */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include "shaders.h"

#define CHECK(call) do { printf("step: %s\n", #call); fflush(stdout); \
    HRESULT hr_ = (call); if (FAILED(hr_)) { printf("FAILED: %s hr=0x%08lx\n", #call, (unsigned long)hr_); fflush(stdout); return 1; } } while (0)

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

typedef struct { float pos[3]; float col[4]; } Vertex;
#define FRAMES 2

int main(void) {
    printf("dx12 hello triangle\n"); fflush(stdout);
    WNDCLASSA wc = {0}; wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "Dx12TestWnd"; wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "dx12 test", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                100, 100, 640, 480, NULL, NULL, wc.hInstance, NULL);
    printf("step: CreateWindowExA -> %p\n", (void*)hwnd); fflush(stdout);
    if (!hwnd) return 1;
    RECT rc; GetClientRect(hwnd, &rc);
    UINT W = rc.right - rc.left, H = rc.bottom - rc.top;

    IDXGIFactory4 *factory = NULL;
    CHECK(CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void**)&factory));
    ID3D12Device *dev = NULL;
    CHECK(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void**)&dev));

    D3D12_COMMAND_QUEUE_DESC qd = {0}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue *queue = NULL;
    CHECK(ID3D12Device_CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void**)&queue));

    DXGI_SWAP_CHAIN_DESC1 sd = {0};
    sd.Width = W; sd.Height = H; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = FRAMES; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain1 *sc1 = NULL; IDXGISwapChain3 *sc = NULL;
    CHECK(IDXGIFactory4_CreateSwapChainForHwnd(factory, (IUnknown*)queue, hwnd, &sd, NULL, NULL, &sc1));
    CHECK(IDXGISwapChain1_QueryInterface(sc1, &IID_IDXGISwapChain3, (void**)&sc));

    D3D12_DESCRIPTOR_HEAP_DESC hd = {0};
    hd.NumDescriptors = FRAMES; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    ID3D12DescriptorHeap *rtvHeap = NULL;
    CHECK(ID3D12Device_CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void**)&rtvHeap));
    UINT rtvInc = ID3D12Device_GetDescriptorHandleIncrementSize(dev, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtvStart;
    rtvHeap->lpVtbl->GetCPUDescriptorHandleForHeapStart(rtvHeap, &rtvStart);

    ID3D12Resource *bb[FRAMES];
    for (UINT i = 0; i < FRAMES; i++) {
        printf("step: GetBuffer(%u)\n", i); fflush(stdout);
        HRESULT hr = IDXGISwapChain3_GetBuffer(sc, i, &IID_ID3D12Resource, (void**)&bb[i]);
        if (FAILED(hr)) { printf("FAILED: GetBuffer hr=0x%08lx\n", (unsigned long)hr); return 1; }
        D3D12_CPU_DESCRIPTOR_HANDLE h = { rtvStart.ptr + (SIZE_T)i * rtvInc };
        ID3D12Device_CreateRenderTargetView(dev, bb[i], NULL, h);
    }

    /* root signature: one 4-float root constant block (b0) */
    D3D12_ROOT_PARAMETER rp = {0};
    rp.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp.Constants.ShaderRegister = 0; rp.Constants.RegisterSpace = 0; rp.Constants.Num32BitValues = 4;
    rp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rsd = {0};
    rsd.NumParameters = 1; rsd.pParameters = &rp;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3DBlob *rsBlob = NULL, *rsErr = NULL;
    CHECK(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr));
    ID3D12RootSignature *rs = NULL;
    CHECK(ID3D12Device_CreateRootSignature(dev, 0, ID3D10Blob_GetBufferPointer(rsBlob),
          ID3D10Blob_GetBufferSize(rsBlob), &IID_ID3D12RootSignature, (void**)&rs));

    D3D12_INPUT_ELEMENT_DESC il[2] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {0};
    pd.pRootSignature = rs;
    pd.VS.pShaderBytecode = g_vs; pd.VS.BytecodeLength = sizeof(g_vs);
    pd.PS.pShaderBytecode = g_ps; pd.PS.BytecodeLength = sizeof(g_ps);
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = 0xFFFFFFFF;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.InputLayout.pInputElementDescs = il; pd.InputLayout.NumElements = 2;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1; pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pd.SampleDesc.Count = 1;
    ID3D12PipelineState *pso = NULL;
    CHECK(ID3D12Device_CreateGraphicsPipelineState(dev, &pd, &IID_ID3D12PipelineState, (void**)&pso));

    ID3D12CommandAllocator *alloc = NULL;
    CHECK(ID3D12Device_CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void**)&alloc));
    ID3D12GraphicsCommandList *cl = NULL;
    CHECK(ID3D12Device_CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, pso, &IID_ID3D12GraphicsCommandList, (void**)&cl));
    CHECK(ID3D12GraphicsCommandList_Close(cl));

    /* vertex buffer in an upload heap */
    Vertex verts[3] = {
        {{ 0.0f,  0.5f, 0.0f}, {1, 0, 0, 1}},
        {{ 0.5f, -0.5f, 0.0f}, {0, 1, 0, 1}},
        {{-0.5f, -0.5f, 0.0f}, {0, 0, 1, 1}},
    };
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    hp.CreationNodeMask = 1; hp.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC rd = {0};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = sizeof(verts); rd.Height = 1;
    rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *vb = NULL;
    CHECK(ID3D12Device_CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &rd,
          D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void**)&vb));
    void *mapped = NULL; D3D12_RANGE nr = {0, 0};
    CHECK(ID3D12Resource_Map(vb, 0, &nr, &mapped));
    memcpy(mapped, verts, sizeof(verts));
    ID3D12Resource_Unmap(vb, 0, NULL);
    D3D12_VERTEX_BUFFER_VIEW vbv;
    vbv.BufferLocation = ID3D12Resource_GetGPUVirtualAddress(vb);
    vbv.StrideInBytes = sizeof(Vertex); vbv.SizeInBytes = sizeof(verts);

    ID3D12Fence *fence = NULL;
    CHECK(ID3D12Device_CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&fence));
    HANDLE ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    UINT64 fv = 0;

    D3D12_VIEWPORT vp = {0, 0, (float)W, (float)H, 0, 1};
    D3D12_RECT sr = {0, 0, (LONG)W, (LONG)H};
    float clear[4] = {0.2f, 0.4f, 0.6f, 1.0f};
    float tint[4] = {1, 1, 1, 1};

    /* frame 0 is copied to a readback buffer: the triangle's middle and a corner are checked (the verdict) */
    D3D12_RESOURCE_DESC td = {0}; td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; td.Width = W; td.Height = H; td.DepthOrArraySize = 1;
    td.MipLevels = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT64 total = 0;
    ID3D12Device_GetCopyableFootprints(dev, &td, 0, 1, 0, &fp, NULL, NULL, &total);
    D3D12_HEAP_PROPERTIES rh = {0}; rh.Type = D3D12_HEAP_TYPE_READBACK; rh.CreationNodeMask = 1; rh.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC rbd = rd; rbd.Width = total;
    ID3D12Resource *rb = NULL;
    CHECK(ID3D12Device_CreateCommittedResource(dev, &rh, D3D12_HEAP_FLAG_NONE, &rbd, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&rb));
    int verdict = 2;   /* 2 = never checked */
    printf("step: render loop (~5 s)\n"); fflush(stdout);
    DWORD t0 = GetTickCount(); UINT frame = 0;
    while (GetTickCount() - t0 < 5000) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        UINT bi = IDXGISwapChain3_GetCurrentBackBufferIndex(sc);
        HRESULT hr;
        hr = ID3D12CommandAllocator_Reset(alloc);
        if (FAILED(hr)) { printf("FAILED: CommandAllocator::Reset hr=0x%08lx\n", (unsigned long)hr); return 1; }
        hr = ID3D12GraphicsCommandList_Reset(cl, alloc, pso);
        if (FAILED(hr)) { printf("FAILED: CommandList::Reset hr=0x%08lx\n", (unsigned long)hr); return 1; }
        ID3D12GraphicsCommandList_SetGraphicsRootSignature(cl, rs);
        ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(cl, 0, 4, tint, 0);
        ID3D12GraphicsCommandList_RSSetViewports(cl, 1, &vp);
        ID3D12GraphicsCommandList_RSSetScissorRects(cl, 1, &sr);
        D3D12_RESOURCE_BARRIER b = {0};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = bb[bi]; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        ID3D12GraphicsCommandList_ResourceBarrier(cl, 1, &b);
        D3D12_CPU_DESCRIPTOR_HANDLE h = { rtvStart.ptr + (SIZE_T)bi * rtvInc };
        ID3D12GraphicsCommandList_OMSetRenderTargets(cl, 1, &h, FALSE, NULL);
        ID3D12GraphicsCommandList_ClearRenderTargetView(cl, h, clear, 0, NULL);
        ID3D12GraphicsCommandList_IASetPrimitiveTopology(cl, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D12GraphicsCommandList_IASetVertexBuffers(cl, 0, 1, &vbv);
        ID3D12GraphicsCommandList_DrawInstanced(cl, 3, 1, 0, 0);
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = frame == 0 ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_PRESENT;
        ID3D12GraphicsCommandList_ResourceBarrier(cl, 1, &b);
        if (frame == 0) {
            D3D12_TEXTURE_COPY_LOCATION dl = {0}, sl = {0};
            dl.pResource = rb; dl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dl.PlacedFootprint = fp;
            sl.pResource = bb[bi]; sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; sl.SubresourceIndex = 0;
            ID3D12GraphicsCommandList_CopyTextureRegion(cl, &dl, 0, 0, 0, &sl, NULL);
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
            ID3D12GraphicsCommandList_ResourceBarrier(cl, 1, &b);
        }
        hr = ID3D12GraphicsCommandList_Close(cl);
        if (FAILED(hr)) { printf("FAILED: CommandList::Close hr=0x%08lx\n", (unsigned long)hr); return 1; }
        ID3D12CommandList *lists[1] = { (ID3D12CommandList*)cl };
        ID3D12CommandQueue_ExecuteCommandLists(queue, 1, lists);
        hr = IDXGISwapChain3_Present(sc, 1, 0);
        if (FAILED(hr)) { printf("FAILED: Present hr=0x%08lx\n", (unsigned long)hr); return 1; }
        hr = ID3D12CommandQueue_Signal(queue, fence, ++fv);
        if (FAILED(hr)) { printf("FAILED: Signal hr=0x%08lx\n", (unsigned long)hr); return 1; }
        if (ID3D12Fence_GetCompletedValue(fence) < fv) {
            ID3D12Fence_SetEventOnCompletion(fence, fv, ev);
            WaitForSingleObject(ev, 5000);
        }
        if (frame == 0) {
            unsigned char *px = NULL; D3D12_RANGE rr = {0, (SIZE_T)total};
            if (SUCCEEDED(ID3D12Resource_Map(rb, 0, &rr, (void**)&px)) && px) {
                const unsigned char *m = px + (SIZE_T)(H / 2) * fp.Footprint.RowPitch + (W / 2) * 4, *k = px + 2 * fp.Footprint.RowPitch + 2 * 4;
                printf("pixel middle %u %u %u %u, corner %u %u %u %u\n", m[0], m[1], m[2], m[3], k[0], k[1], k[2], k[3]);
                int corner_ok = k[0] >= 49 && k[0] <= 53 && k[1] >= 100 && k[1] <= 104 && k[2] >= 151 && k[2] <= 155;
                int mid_ok = m[0] > 20 && m[1] > 20 && m[2] > 20 && !(m[0] >= 49 && m[0] <= 53 && m[1] >= 100 && m[1] <= 104);
                verdict = corner_ok && mid_ok ? 0 : 1;
                ID3D12Resource_Unmap(rb, 0, NULL);
            } else verdict = 1;
        }
        if (frame < 3) { printf("frame %u presented\n", frame); fflush(stdout); }
        frame++;
    }
    printf("done: %u frames\n", frame);
    printf("%s\n", verdict == 0 ? "PASS: the triangle and the clear colour are on screen" : verdict == 1 ? "FAIL: wrong pixels" : "FAIL: no frame was checked");
    fflush(stdout);
    DestroyWindow(hwnd);
    return verdict;
}
