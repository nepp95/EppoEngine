#include "pch.h"
#include "Platform/DX12/DeviceManagerDX12.h"

#include "Platform/DX12/DX12Swapchain.h"
#include "Renderer/GpuMemoryTracker.h"
#include "Renderer/GpuProfiler.h"

namespace Eppo
{
    namespace
    {
        // Use D3D12 Enhanced Barriers when the GPU supports them. Set to false to fall back to legacy resource
        // barriers, e.g. to rule them out when chasing synchronization issues.
        constexpr bool s_EnableEnhancedBarriers = true;

        auto WideToUtf8(const wchar_t* text) -> std::string
        {
            if (!text || *text == L'\0')
                return "<unnamed>";

            const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
            std::string result(static_cast<size_t>(size > 0 ? size - 1 : 0), '\0');

            if (size > 1)
                WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);

            return result;
        }

        auto DeviceRemovedReasonToString(const HRESULT reason) -> std::string_view
        {
            switch (reason)
            {
                case DXGI_ERROR_DEVICE_HUNG:
                    return "DXGI_ERROR_DEVICE_HUNG (this process's GPU work hung or timed out)";
                case DXGI_ERROR_DEVICE_RESET:
                    return "DXGI_ERROR_DEVICE_RESET (another process faulted the GPU)";
                case DXGI_ERROR_DEVICE_REMOVED:
                    return "DXGI_ERROR_DEVICE_REMOVED (adapter removed or driver updated)";
                case DXGI_ERROR_DRIVER_INTERNAL_ERROR:
                    return "DXGI_ERROR_DRIVER_INTERNAL_ERROR";
                case DXGI_ERROR_INVALID_CALL:
                    return "DXGI_ERROR_INVALID_CALL (invalid command data from this process)";
                default:
                    return "unknown";
            }
        }

        auto BreadcrumbOpToString(const D3D12_AUTO_BREADCRUMB_OP op) -> std::string
        {
            switch (op)
            {
                case D3D12_AUTO_BREADCRUMB_OP_SETMARKER:
                    return "SetMarker";
                case D3D12_AUTO_BREADCRUMB_OP_BEGINEVENT:
                    return "BeginEvent";
                case D3D12_AUTO_BREADCRUMB_OP_ENDEVENT:
                    return "EndEvent";
                case D3D12_AUTO_BREADCRUMB_OP_DRAWINSTANCED:
                    return "DrawInstanced";
                case D3D12_AUTO_BREADCRUMB_OP_DRAWINDEXEDINSTANCED:
                    return "DrawIndexedInstanced";
                case D3D12_AUTO_BREADCRUMB_OP_EXECUTEINDIRECT:
                    return "ExecuteIndirect";
                case D3D12_AUTO_BREADCRUMB_OP_DISPATCH:
                    return "Dispatch";
                case D3D12_AUTO_BREADCRUMB_OP_COPYBUFFERREGION:
                    return "CopyBufferRegion";
                case D3D12_AUTO_BREADCRUMB_OP_COPYTEXTUREREGION:
                    return "CopyTextureRegion";
                case D3D12_AUTO_BREADCRUMB_OP_COPYRESOURCE:
                    return "CopyResource";
                case D3D12_AUTO_BREADCRUMB_OP_CLEARRENDERTARGETVIEW:
                    return "ClearRenderTargetView";
                case D3D12_AUTO_BREADCRUMB_OP_CLEARUNORDEREDACCESSVIEW:
                    return "ClearUnorderedAccessView";
                case D3D12_AUTO_BREADCRUMB_OP_CLEARDEPTHSTENCILVIEW:
                    return "ClearDepthStencilView";
                case D3D12_AUTO_BREADCRUMB_OP_RESOURCEBARRIER:
                    return "ResourceBarrier";
                case D3D12_AUTO_BREADCRUMB_OP_PRESENT:
                    return "Present";
                case D3D12_AUTO_BREADCRUMB_OP_RESOLVEQUERYDATA:
                    return "ResolveQueryData";
                case D3D12_AUTO_BREADCRUMB_OP_BARRIER:
                    return "Barrier";
                case D3D12_AUTO_BREADCRUMB_OP_BEGIN_COMMAND_LIST:
                    return "BeginCommandList";
                default:
                    return std::format("Op{}", static_cast<int32_t>(op));
            }
        }

        auto SelectHardwareAdapter(IDXGIFactory6* factory, IDXGIAdapter1** outAdapter) -> void
        {
            *outAdapter = nullptr;
            ComPtr<IDXGIAdapter1> adapter;

            auto probeAdapter = [&adapter](IDXGIAdapter1* candidate) -> bool
            {
                DXGI_ADAPTER_DESC1 desc;
                candidate->GetDesc1(&desc);

                if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                    return false;

                return SUCCEEDED(D3D12CreateDevice(candidate, D3D_FEATURE_LEVEL_12_1, __uuidof(ID3D12Device), nullptr));
            };

            for (UINT i = 0;
                 SUCCEEDED(factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))); ++i)
            {
                if (probeAdapter(adapter.Get()))
                    break;
            }

            if (adapter == nullptr)
            {
                for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &adapter)); ++i)
                {
                    if (probeAdapter(adapter.Get()))
                        break;
                }
            }

            *outAdapter = adapter.Detach();
        }
    }

    DeviceManagerDX12::DeviceManagerDX12(const Ref<Window>& window, const DeviceParams& params)
        : DeviceManager(window, params)
    {
        UINT dxgiFactoryFlags = 0;

        if (s_EnableValidationLayers)
        {
            ComPtr<ID3D12Debug> debugController;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
            {
                debugController->EnableDebugLayer();
                dxgiFactoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
            }

            // Device Removed Extended Data: on a device loss, ReportDeviceLost() can then name the GPU operation
            // that hung or faulted. Its cost is small next to the debug layer's.
            ComPtr<ID3D12DeviceRemovedExtendedDataSettings1> dredSettings;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dredSettings))))
            {
                dredSettings->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
                dredSettings->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
                dredSettings->SetBreadcrumbContextEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
            }
        }

        DX_CHECK(CreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&m_Factory)), "Failed to create IDXGIFactory6!");
        EP_ASSERT(m_Factory);

        ComPtr<IDXGIAdapter1> hardwareAdapter;
        SelectHardwareAdapter(m_Factory.Get(), &hardwareAdapter);
        EP_ASSERT(hardwareAdapter);

        DX_CHECK(
            D3D12CreateDevice(hardwareAdapter.Get(), D3D_FEATURE_LEVEL_12_1, IID_PPV_ARGS(&m_DxDevice)), "Failed to create ID3D12Device!"
        );
        EP_ASSERT(m_DxDevice);

        // Command queues
        D3D12_COMMAND_QUEUE_DESC queueDesc{
            .Type = D3D12_COMMAND_LIST_TYPE_DIRECT,
            .Flags = D3D12_COMMAND_QUEUE_FLAG_NONE,
        };
        DX_CHECK(m_DxDevice->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_GraphicsQueue)), "Failed to create graphics command queue!");

        if (m_Params.EnableComputeQueue)
        {
            queueDesc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
            DX_CHECK(m_DxDevice->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_ComputeQueue)), "Failed to create compute command queue!");
        }

        if (m_Params.EnableTransferQueue)
        {
            queueDesc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
            DX_CHECK(m_DxDevice->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_TransferQueue)), "Failed to create transfer command queue!");
        }

        CreateNvrhiDevice();
    }

    auto DeviceManagerDX12::Init() -> void
    {
        m_Swapchain = CreateSwapchain(m_Window->GetNative(), 0, 0);
    }

    auto DeviceManagerDX12::Shutdown() -> void
    {
        WaitIdle();
        GpuProfiler::Shutdown();
        GpuMemoryTracker::Clear();

        m_Renderer = nullptr;
        m_Swapchain = nullptr;

        m_Device->runGarbageCollection();
        m_Device = nullptr;
        m_ValidationLayer = nullptr;
    }

    auto DeviceManagerDX12::CreateSwapchain(GLFWwindow* window, const uint32_t width, const uint32_t height) -> Ref<Swapchain>
    {
        Ref<DX12Swapchain> swapchain = CreateRef<DX12Swapchain>(window);
        swapchain->CreateSwapchain(width, height);
        return swapchain;
    }

    auto DeviceManagerDX12::GetDevice() const -> nvrhi::IDevice*
    {
        if (m_ValidationLayer)
            return m_ValidationLayer;

        return m_Device;
    }

    auto DeviceManagerDX12::PollDeviceLost() const -> bool
    {
        return m_DxDevice && FAILED(m_DxDevice->GetDeviceRemovedReason());
    }

    auto DeviceManagerDX12::ReportDeviceLost() const -> void
    {
        const HRESULT reason = m_DxDevice->GetDeviceRemovedReason();
        Log::Error(
            LogSource::DX12, "Device removed reason: {} (HRESULT 0x{:08X})", DeviceRemovedReasonToString(reason),
            static_cast<uint32_t>(reason)
        );

        ComPtr<ID3D12DeviceRemovedExtendedData1> dred;
        if (FAILED(m_DxDevice->QueryInterface(IID_PPV_ARGS(&dred))))
            return;

        D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 breadcrumbs{};
        if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput1(&breadcrumbs)))
        {
            for (const D3D12_AUTO_BREADCRUMB_NODE1* node = breadcrumbs.pHeadAutoBreadcrumbNode; node; node = node->pNext)
            {
                const uint32_t count = node->BreadcrumbCount;
                const uint32_t completed = node->pLastBreadcrumbValue ? *node->pLastBreadcrumbValue : 0;

                // Command lists the GPU finished say nothing about the hang.
                if (count == 0 || completed >= count)
                    continue;

                Log::Error(
                    LogSource::DX12, "DRED: command list '{}' on queue '{}' stopped after {} of {} operations",
                    WideToUtf8(node->pCommandListDebugNameW), WideToUtf8(node->pCommandQueueDebugNameW), completed, count
                );

                std::unordered_map<uint32_t, std::string> contexts;

                for (uint32_t i = 0; i < node->BreadcrumbContextsCount; i++)
                    contexts[node->pBreadcrumbContexts[i].BreadcrumbIndex] = WideToUtf8(node->pBreadcrumbContexts[i].pContextString);

                // The open markers around the stalled operation say which pass it belongs to.
                std::vector<std::string> openMarkers;

                for (uint32_t i = 0; i < count; i++)
                {
                    const D3D12_AUTO_BREADCRUMB_OP op = node->pCommandHistory[i];
                    const auto context = contexts.find(i);

                    if (op == D3D12_AUTO_BREADCRUMB_OP_BEGINEVENT)
                        openMarkers.emplace_back(context != contexts.end() ? context->second : "?");
                    else if (op == D3D12_AUTO_BREADCRUMB_OP_ENDEVENT && !openMarkers.empty())
                        openMarkers.pop_back();

                    if (i + 8 < completed || i > completed + 8)
                        continue;

                    std::string markers;

                    for (const auto& marker : openMarkers)
                        markers += markers.empty() ? marker : " > " + marker;

                    Log::Error(
                        LogSource::DX12, "DRED:   {} [{}] {} {}", i < completed ? "done   " : (i == completed ? "STALLED" : "pending"), i,
                        BreadcrumbOpToString(op), markers
                    );
                }
            }
        }

        D3D12_DRED_PAGE_FAULT_OUTPUT1 pageFault{};
        if (SUCCEEDED(dred->GetPageFaultAllocationOutput1(&pageFault)) && pageFault.PageFaultVA != 0)
        {
            Log::Error(LogSource::DX12, "DRED: page fault at GPU address 0x{:016X}", pageFault.PageFaultVA);

            for (const D3D12_DRED_ALLOCATION_NODE1* node = pageFault.pHeadExistingAllocationNode; node; node = node->pNext)
                Log::Error(LogSource::DX12, "DRED:   live allocation there: '{}'", WideToUtf8(node->ObjectNameW));

            for (const D3D12_DRED_ALLOCATION_NODE1* node = pageFault.pHeadRecentFreedAllocationNode; node; node = node->pNext)
                Log::Error(LogSource::DX12, "DRED:   recently freed allocation there: '{}'", WideToUtf8(node->ObjectNameW));
        }
    }

    auto DeviceManagerDX12::CreateNvrhiDevice() -> void
    {
        const nvrhi::d3d12::DeviceDesc deviceDesc{
            .errorCB = &m_MessageCallback,
            .pDevice = m_DxDevice.Get(),
            .pGraphicsCommandQueue = m_GraphicsQueue.Get(),
            .pComputeCommandQueue = m_ComputeQueue.Get(),
            .pCopyCommandQueue = m_TransferQueue.Get(),
            .enableHeapDirectlyIndexed = true,
            .enableEnhancedBarriers = s_EnableEnhancedBarriers,
        };

        m_Device = nvrhi::d3d12::createDevice(deviceDesc);
        Log::Info(
            "D3D12 enhanced barriers: {}",
            m_Device->queryFeatureSupport(nvrhi::Feature::EnhancedBarriers) ? "enabled"
                : s_EnableEnhancedBarriers                                  ? "not supported, using legacy barriers"
                                                                            : "disabled, using legacy barriers"
        );

        if (s_EnableValidationLayers)
            m_ValidationLayer = nvrhi::validation::createValidationLayer(m_Device);
    }
}
