#include "overlay/dx12_overlay.h"

#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_dx12.h"
#include "imgui_impl_win32.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

namespace dx12_overlay {

namespace {

struct FrameContext {
    ID3D12CommandAllocator*     CommandAllocator = nullptr;
    ID3D12Resource*             BackBuffer       = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle{};
    UINT64                      FenceValue       = 0;
};

// Simple 64-slot SRV descriptor pool for ImGui 1.92 DX12 backend
struct SrvDescriptorAllocator {
    ID3D12DescriptorHeap*       Heap = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE HeapStartCpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE HeapStartGpu{};
    UINT                        Increment = 0;
    std::vector<int>            FreeIndices;

    void Create(ID3D12Device* device, ID3D12DescriptorHeap* heap, int count) {
        Heap = heap;
        HeapStartCpu = heap->GetCPUDescriptorHandleForHeapStart();
        HeapStartGpu = heap->GetGPUDescriptorHandleForHeapStart();
        Increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        FreeIndices.clear();
        FreeIndices.reserve(count);
        for (int i = count - 1; i >= 0; --i) FreeIndices.push_back(i);
    }

    void Alloc(D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
        int idx = FreeIndices.back();
        FreeIndices.pop_back();
        outCpu->ptr = HeapStartCpu.ptr + static_cast<SIZE_T>(idx) * Increment;
        outGpu->ptr = HeapStartGpu.ptr + static_cast<UINT64>(idx) * Increment;
    }

    void Free(D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
        int idx = static_cast<int>((cpu.ptr - HeapStartCpu.ptr) / Increment);
        FreeIndices.push_back(idx);
    }
};

RenderCallback g_RenderCb;
LogCallback    g_Log = nullptr;

std::atomic<bool> g_ShuttingDown{false};
std::atomic<int>  g_InFlight{0};
std::mutex        g_RenderMutex;

ID3D12Device*               g_Device       = nullptr;
ID3D12CommandQueue*         g_CommandQueue = nullptr;
ID3D12DescriptorHeap*       g_RtvHeap      = nullptr;
ID3D12DescriptorHeap*       g_SrvHeap      = nullptr;
ID3D12GraphicsCommandList*  g_CommandList  = nullptr;
ID3D12Fence*                g_Fence        = nullptr;
HANDLE                      g_FenceEvent   = nullptr;
UINT64                      g_FenceLastVal = 0;
HWND                        g_Hwnd         = nullptr;
bool                        g_ImGuiInit    = false;
bool                        g_BuffersReady = false;

std::vector<FrameContext>   g_Frames;
SrvDescriptorAllocator      g_SrvAlloc;

using FnPresent             = HRESULT(__stdcall*)(IDXGISwapChain3*, UINT, UINT);
using FnResizeBuffers       = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using FnExecuteCommandLists = void(__stdcall*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

FnPresent             g_OrigPresent       = nullptr;
FnResizeBuffers       g_OrigResizeBuffers = nullptr;
FnExecuteCommandLists g_OrigExecuteLists  = nullptr;

void* g_AddrPresent       = nullptr;
void* g_AddrResizeBuffers = nullptr;
void* g_AddrExecuteLists  = nullptr;

void WaitForGpu() {
    if (!g_CommandQueue || !g_Fence || !g_FenceEvent) return;
    UINT64 val = ++g_FenceLastVal;
    if (SUCCEEDED(g_CommandQueue->Signal(g_Fence, val))) {
        if (g_Fence->GetCompletedValue() < val) {
            g_Fence->SetEventOnCompletion(val, g_FenceEvent);
            WaitForSingleObject(g_FenceEvent, 2000);
        }
    }
}

void ReleaseBackBuffers() {
    for (auto& f : g_Frames) {
        if (f.BackBuffer) { f.BackBuffer->Release(); f.BackBuffer = nullptr; }
        if (f.CommandAllocator) { f.CommandAllocator->Release(); f.CommandAllocator = nullptr; }
    }
    g_Frames.clear();
    if (g_RtvHeap) { g_RtvHeap->Release(); g_RtvHeap = nullptr; }
    g_BuffersReady = false;
}

bool CreateBackBuffers(IDXGISwapChain3* swapChain) {
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swapChain->GetDesc(&desc))) return false;
    UINT count = desc.BufferCount;
    if (count == 0 || count > 8) return false;

    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{};
    rtvDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvDesc.NumDescriptors = count;
    rtvDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    if (FAILED(g_Device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&g_RtvHeap)))) return false;

    SIZE_T rtvInc = g_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = g_RtvHeap->GetCPUDescriptorHandleForHeapStart();

    g_Frames.resize(count);
    for (UINT i = 0; i < count; ++i) {
        if (FAILED(g_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_Frames[i].CommandAllocator)))) {
            ReleaseBackBuffers();
            return false;
        }
        if (FAILED(swapChain->GetBuffer(i, IID_PPV_ARGS(&g_Frames[i].BackBuffer)))) {
            ReleaseBackBuffers();
            return false;
        }
        g_Device->CreateRenderTargetView(g_Frames[i].BackBuffer, nullptr, rtvHandle);
        g_Frames[i].RtvHandle = rtvHandle;
        g_Frames[i].FenceValue = 0;
        rtvHandle.ptr += rtvInc;
    }

    g_BuffersReady = true;
    return true;
}

bool InitOverlayResources(IDXGISwapChain3* swapChain) {
    if (!g_CommandQueue) return false;
    if (FAILED(swapChain->GetDevice(IID_PPV_ARGS(&g_Device)))) return false;

    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swapChain->GetDesc(&desc))) return false;
    g_Hwnd = desc.OutputWindow;

    // Create SRV heap for ImGui
    D3D12_DESCRIPTOR_HEAP_DESC srvDesc{};
    srvDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.NumDescriptors = 64;
    srvDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(g_Device->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&g_SrvHeap)))) return false;
    g_SrvAlloc.Create(g_Device, g_SrvHeap, 64);

    if (!CreateBackBuffers(swapChain)) return false;

    if (FAILED(g_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_Frames[0].CommandAllocator, nullptr, IID_PPV_ARGS(&g_CommandList)))) {
        return false;
    }
    g_CommandList->Close();

    if (FAILED(g_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_Fence)))) return false;
    g_FenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // Don't litter imgui.ini in game directory
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;

    // Load crisp modern UI font (Segoe UI Bold + Microsoft YaHei Bold CJK merge).
    // Base size 21.0f at 960p matches native bottom HUD prompt cap-height (~12px at 1200p);
    // ImGui 1.92 dynamically rasterizes via PushFont(nullptr, size) for crisp scaling at any resolution.
    if (GetFileAttributesA("C:\\Windows\\Fonts\\segoeuib.ttf") != INVALID_FILE_ATTRIBUTES) {
        io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeuib.ttf", 21.0f);
    } else if (GetFileAttributesA("C:\\Windows\\Fonts\\consolab.ttf") != INVALID_FILE_ATTRIBUTES) {
        io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\consolab.ttf", 20.0f);
    }
    if (GetFileAttributesA("C:\\Windows\\Fonts\\msyhbd.ttc") != INVALID_FILE_ATTRIBUTES) {
        ImFontConfig cjkCfg{};
        cjkCfg.MergeMode = true;
        io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\msyhbd.ttc", 21.0f, &cjkCfg);
    } else if (GetFileAttributesA("C:\\Windows\\Fonts\\msyh.ttc") != INVALID_FILE_ATTRIBUTES) {
        ImFontConfig cjkCfg{};
        cjkCfg.MergeMode = true;
        io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\msyh.ttc", 21.0f, &cjkCfg);
    }

    ImGui::StyleColorsDark();

    ImGui_ImplWin32_Init(g_Hwnd);

    ImGui_ImplDX12_InitInfo initInfo{};
    initInfo.Device            = g_Device;
    initInfo.CommandQueue      = g_CommandQueue;
    initInfo.NumFramesInFlight = static_cast<int>(desc.BufferCount);
    initInfo.RTVFormat         = desc.BufferDesc.Format;
    initInfo.DSVFormat         = DXGI_FORMAT_UNKNOWN;
    initInfo.SrvDescriptorHeap = g_SrvHeap;
    initInfo.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
        g_SrvAlloc.Alloc(outCpu, outGpu);
    };
    initInfo.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE gpu) {
        g_SrvAlloc.Free(cpu, gpu);
    };

    if (!ImGui_ImplDX12_Init(&initInfo)) return false;

    g_ImGuiInit = true;
    if (g_Log) g_Log("[DX12] Overlay initialized! Buffers=%u Format=%d", desc.BufferCount, static_cast<int>(desc.BufferDesc.Format));
    return true;
}

void __stdcall Hook_ExecuteCommandLists(ID3D12CommandQueue* queue, UINT num, ID3D12CommandList* const* lists) {
    if (!g_CommandQueue && queue && !g_ShuttingDown.load(std::memory_order_relaxed)) {
        D3D12_COMMAND_QUEUE_DESC qdesc = queue->GetDesc();
        if (qdesc.Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
            g_CommandQueue = queue;
            if (g_Log) g_Log("[DX12] Captured Direct CommandQueue = 0x%p", queue);
        }
    }
    g_OrigExecuteLists(queue, num, lists);
}

HRESULT __stdcall Hook_ResizeBuffers(IDXGISwapChain* swapChain, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    g_InFlight.fetch_add(1, std::memory_order_acquire);
    {
        std::lock_guard<std::mutex> lock(g_RenderMutex);
        if (g_ImGuiInit) {
            WaitForGpu();
            ReleaseBackBuffers();
        }
    }
    HRESULT hr = g_OrigResizeBuffers(swapChain, count, w, h, fmt, flags);
    g_InFlight.fetch_sub(1, std::memory_order_release);
    return hr;
}

HRESULT __stdcall Hook_Present(IDXGISwapChain3* swapChain, UINT syncInterval, UINT flags) {
    g_InFlight.fetch_add(1, std::memory_order_acquire);

    if (!g_ShuttingDown.load(std::memory_order_acquire) && g_CommandQueue) {
        std::lock_guard<std::mutex> lock(g_RenderMutex);
        if (!g_ImGuiInit) {
            InitOverlayResources(swapChain);
        } else if (!g_BuffersReady) {
            CreateBackBuffers(swapChain);
        }

        if (g_ImGuiInit && g_BuffersReady) {
            UINT backIdx = swapChain->GetCurrentBackBufferIndex();
            if (backIdx < g_Frames.size()) {
                FrameContext& frame = g_Frames[backIdx];

                // Wait for this frame slot's previous GPU work if still in flight
                if (frame.FenceValue != 0 && g_Fence->GetCompletedValue() < frame.FenceValue) {
                    g_Fence->SetEventOnCompletion(frame.FenceValue, g_FenceEvent);
                    WaitForSingleObject(g_FenceEvent, 1000);
                }

                ImGui_ImplDX12_NewFrame();
                ImGui_ImplWin32_NewFrame();
                ImGui::NewFrame();

                if (g_RenderCb) {
                    g_RenderCb();
                }

                ImGui::Render();

                frame.CommandAllocator->Reset();
                g_CommandList->Reset(frame.CommandAllocator, nullptr);

                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                barrier.Flags                  = D3D12_RESOURCE_BARRIER_FLAG_NONE;
                barrier.Transition.pResource   = frame.BackBuffer;
                barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
                barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
                g_CommandList->ResourceBarrier(1, &barrier);

                g_CommandList->OMSetRenderTargets(1, &frame.RtvHandle, FALSE, nullptr);
                ID3D12DescriptorHeap* heaps[] = { g_SrvHeap };
                g_CommandList->SetDescriptorHeaps(1, heaps);

                ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), g_CommandList);

                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
                barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_PRESENT;
                g_CommandList->ResourceBarrier(1, &barrier);

                g_CommandList->Close();

                ID3D12CommandList* cmdLists[] = { g_CommandList };
                g_OrigExecuteLists(g_CommandQueue, 1, cmdLists);

                UINT64 fenceVal = ++g_FenceLastVal;
                g_CommandQueue->Signal(g_Fence, fenceVal);
                frame.FenceValue = fenceVal;
            }
        }
    }

    HRESULT hr = g_OrigPresent(swapChain, syncInterval, flags);
    g_InFlight.fetch_sub(1, std::memory_order_release);
    return hr;
}

bool ProbeD3D12VTables() {
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = DefWindowProcW;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"APBU_DX12_DummyWnd";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW,
                                0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return false;
    }

    IDXGIFactory4* factory = nullptr;
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    IDXGISwapChain1* swapChain = nullptr;
    bool ok = false;

    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (SUCCEEDED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) {
            DXGI_SWAP_CHAIN_DESC1 scd{};
            scd.BufferCount      = 2;
            scd.Width            = 100;
            scd.Height           = 100;
            scd.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
            scd.BufferUsage      = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            scd.SwapEffect       = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            scd.SampleDesc.Count = 1;

            if (SUCCEEDED(factory->CreateSwapChainForHwnd(queue, hwnd, &scd, nullptr, nullptr, &swapChain))) {
                void** scVt = *reinterpret_cast<void***>(swapChain);
                void** qVt  = *reinterpret_cast<void***>(queue);

                g_AddrPresent       = scVt[8];
                g_AddrResizeBuffers = scVt[13];
                g_AddrExecuteLists  = qVt[10];
                ok = true;
            }
        }
    }

    if (swapChain) swapChain->Release();
    if (queue)     queue->Release();
    if (device)    device->Release();
    if (factory)   factory->Release();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return ok;
}

} // namespace

bool Initialize(RenderCallback renderCb, LogCallback logCb) {
    g_RenderCb = std::move(renderCb);
    g_Log      = logCb;
    g_ShuttingDown.store(false);

    if (!ProbeD3D12VTables()) {
        if (g_Log) g_Log("[DX12] ERROR: ProbeD3D12VTables failed!");
        return false;
    }

    if (MH_Initialize() != MH_OK) {
        if (g_Log) g_Log("[DX12] ERROR: MH_Initialize failed!");
        return false;
    }

    if (MH_CreateHook(g_AddrExecuteLists, &Hook_ExecuteCommandLists, reinterpret_cast<void**>(&g_OrigExecuteLists)) != MH_OK ||
        MH_CreateHook(g_AddrPresent, &Hook_Present, reinterpret_cast<void**>(&g_OrigPresent)) != MH_OK ||
        MH_CreateHook(g_AddrResizeBuffers, &Hook_ResizeBuffers, reinterpret_cast<void**>(&g_OrigResizeBuffers)) != MH_OK) {
        if (g_Log) g_Log("[DX12] ERROR: MH_CreateHook failed!");
        MH_Uninitialize();
        return false;
    }

    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        if (g_Log) g_Log("[DX12] ERROR: MH_EnableHook failed!");
        MH_Uninitialize();
        return false;
    }

    if (g_Log) g_Log("[DX12] Hooks installed (Present=0x%p, Resize=0x%p, Exec=0x%p)",
                     g_AddrPresent, g_AddrResizeBuffers, g_AddrExecuteLists);
    return true;
}

void Shutdown() {
    g_ShuttingDown.store(true, std::memory_order_release);

    // Wait briefly for in-flight Present/ResizeBuffers
    for (int i = 0; i < 100 && g_InFlight.load(std::memory_order_acquire) > 0; ++i) {
        Sleep(5);
    }

    MH_DisableHook(MH_ALL_HOOKS);
    MH_RemoveHook(MH_ALL_HOOKS);
    MH_Uninitialize();

    Sleep(40);

    {
        std::lock_guard<std::mutex> lock(g_RenderMutex);
        if (g_ImGuiInit) {
            WaitForGpu();
            ImGui_ImplDX12_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
            g_ImGuiInit = false;
        }
        ReleaseBackBuffers();
        if (g_CommandList) { g_CommandList->Release(); g_CommandList = nullptr; }
        if (g_SrvHeap)     { g_SrvHeap->Release(); g_SrvHeap = nullptr; }
        if (g_Fence)       { g_Fence->Release(); g_Fence = nullptr; }
        if (g_FenceEvent)  { CloseHandle(g_FenceEvent); g_FenceEvent = nullptr; }
        if (g_Device)      { g_Device->Release(); g_Device = nullptr; }
        g_CommandQueue = nullptr;
    }

    if (g_Log) g_Log("[DX12] Overlay shut down cleanly.");
}

} // namespace dx12_overlay
