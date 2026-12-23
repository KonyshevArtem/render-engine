#ifdef RENDER_BACKEND_DX12

#include "graphics_backend_api.h"
#include "graphics_backend_api_dx12.h"
#include "enums/texture_data_type.h"
#include "enums/primitive_type.h"
#include "enums/indices_data_type.h"
#include "enums/fence_type.h"
#include "types/graphics_backend_texture.h"
#include "types/graphics_backend_sampler.h"
#include "types/graphics_backend_buffer.h"
#include "types/graphics_backend_program.h"
#include "types/graphics_backend_shader_object.h"
#include "types/graphics_backend_geometry.h"
#include "types/graphics_backend_texture_info.h"
#include "types/graphics_backend_buffer_info.h"
#include "types/graphics_backend_render_target_descriptor.h"
#include "types/graphics_backend_color_attachment_descriptor.h"
#include "types/graphics_backend_fence.h"
#include "types/graphics_backend_profiler_marker.h"
#include "types/graphics_backend_sampler_info.h"
#include "types/graphics_backend_program_descriptor.h"
#include "types/graphics_backend_sampler_descriptor.h"
#include "types/graphics_backend_texture_descriptor.h"
#include "types/graphics_backend_buffer_descriptor.h"
#include "types/graphics_backend_buffer_view_descriptor.h"
#include "types/graphics_backend_buffer_view.h"
#include "types/graphics_backend_blas_descriptor.h"
#include "types/graphics_backend_raytracing_instance_descriptor.h"
#include "types/graphics_backend_texture_view_descriptor.h"
#include "types/graphics_backend_texture_view.h"
#include "helpers/dx12_helpers.h"
#include "helpers/aftermath.h"
#include "helpers/pix_capture.h"
#include "math_utils.h"
#include "debug.h"
#include "hash.h"
#include "arguments.h"

#include <unordered_map>
#include <chrono>
#include <cassert>
#include <mutex>
#include <shared_mutex>

namespace DX12Local
{
    inline void ThrowIfFailed(HRESULT result);

    ID3D12Device5* s_Device;
    
    void SetObjectName(ID3D12Object* object, const std::string& name)
    {
        if (!name.empty())
            ThrowIfFailed(object->SetPrivateData(WKPDID_D3DDebugObjectName, name.size(), name.c_str()));
    }

    void SetResourceName(ID3D12Resource* resource, const std::string& name)
    {
	    if (!name.empty())
	    {
            ThrowIfFailed(resource->SetPrivateData(WKPDID_D3DDebugObjectName, name.size(), name.c_str()));
            Aftermath::RegisterResource(resource);
	    }
    }

    struct ResourceData
    {
        ID3D12Resource* Resource;
        D3D12_RESOURCE_STATES State;
    };

    struct ResourceViewData
    {
		ResourceData* ResourceData;
        D3D12_CPU_DESCRIPTOR_HANDLE DescriptorHandle;
        uint32_t DescriptorIndex;
    };

    struct RenderTargetState
    {
        D3D12_CPU_DESCRIPTOR_HANDLE DescriptorHandle;
        TextureInternalFormat Format;
        ResourceData* ResourceData;
        bool IsLinear;
        bool IsEnabled;
        bool NeedClear;
    };

    struct GeometryData
    {
        D3D12_VERTEX_BUFFER_VIEW* VertexBufferView;
        D3D12_INDEX_BUFFER_VIEW* IndexBufferView;
    };

    struct SamplerData
    {
        D3D12_CPU_DESCRIPTOR_HANDLE DescriptorHandle;
        uint32_t DescriptorIndex;
    };

    struct CommandList
    {
        ID3D12GraphicsCommandList6* List;
        ID3D12CommandAllocator* Allocator;
        ID3D12CommandQueue* Queue;
        ID3D12Fence* Fence;
        uint64_t FenceValue;
        HANDLE FenceEvent;

        CommandList(){}

        CommandList(ID3D12CommandQueue* commandQueue, D3D12_COMMAND_LIST_TYPE type, const std::string& name)
        {
            Queue = commandQueue;

            ThrowIfFailed(DX12Local::s_Device->CreateCommandAllocator(type, IID_PPV_ARGS(&Allocator)));
            ThrowIfFailed(DX12Local::s_Device->CreateCommandList1(0, type, D3D12_COMMAND_LIST_FLAG_NONE, IID_PPV_ARGS(&List)));
            ThrowIfFailed(DX12Local::s_Device->CreateFence(FenceValue, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&Fence)));

            SetObjectName(Allocator, name + "_Allocator");
            SetObjectName(List, name);
            SetObjectName(Fence, name + "_Fence");

            FenceEvent = CreateEvent(nullptr, false, false, nullptr);
        }

        void Execute()
        {
            Close();

            ID3D12CommandList* commandLists[] = {List};
            Queue->ExecuteCommandLists(1, commandLists);
            ThrowIfFailed(Queue->Signal(Fence, ++FenceValue));
        }

        void Reset() const
        {
            ThrowIfFailed(List->Reset(Allocator, nullptr));
        }

        void Close() const
        {
            ThrowIfFailed(List->Close());
        }

        void ResetAllocator() const
        {
            ThrowIfFailed(Allocator->Reset());
        }

        void Wait() const
        {
            ThrowIfFailed(Fence->SetEventOnCompletion(FenceValue, FenceEvent));
            WaitForSingleObject(FenceEvent, INFINITE);
        }
    };

    struct TimestampCollector
    {
        const int k_MaxPendingTimestamps = 1024;

        ID3D12QueryHeap* Heap = nullptr;
        uint32_t QueryIndex = 0;
        ResourceData Buffer{};

        void Init(D3D12_QUERY_HEAP_TYPE heapType)
        {
            QueryIndex = 0;

            D3D12_QUERY_HEAP_DESC heapDesc{};
            heapDesc.Type = heapType;
            heapDesc.Count = k_MaxPendingTimestamps;
            ThrowIfFailed(s_Device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&Heap)));

            Buffer.State = D3D12_RESOURCE_STATE_COPY_DEST;
            CD3DX12_HEAP_PROPERTIES bufferHeapProps(D3D12_HEAP_TYPE_READBACK);
            D3D12_RESOURCE_DESC resourceDesc = CD3DX12_RESOURCE_DESC::Buffer(k_MaxPendingTimestamps * sizeof(uint64_t));
            ThrowIfFailed(s_Device->CreateCommittedResource(&bufferHeapProps, D3D12_HEAP_FLAG_NONE, &resourceDesc, Buffer.State, nullptr, IID_PPV_ARGS(&Buffer.Resource)));

            SetResourceName(Buffer.Resource, "TimestampBuffer");
        }

        uint32_t GetNextTimestampIndex()
        {
            uint32_t index = QueryIndex;
            QueryIndex = (QueryIndex + 1) % k_MaxPendingTimestamps;
            return index;
        }

        void QueryTimestamp(ID3D12GraphicsCommandList* commandList, uint32_t queryIndex)
        {
            commandList->EndQuery(Heap, D3D12_QUERY_TYPE_TIMESTAMP, queryIndex);
        }

        void ResolveTimestamps(ID3D12GraphicsCommandList* commandList, uint32_t index, uint32_t count)
        {
            uint64_t bufferOffset = index * sizeof(uint64_t);
            commandList->ResolveQueryData(Heap, D3D12_QUERY_TYPE_TIMESTAMP, index, count, Buffer.Resource, bufferOffset);
        }

        void ReadbackTimestamps(uint32_t index, uint32_t count, uint64_t* outTimestamps)
        {
            SIZE_T bufferStart = index * sizeof(uint64_t);
            SIZE_T bufferEnd = bufferStart + count * sizeof(uint64_t);
            D3D12_RANGE readbackBufferRange = CD3DX12_RANGE(bufferStart, bufferEnd);

            uint64_t* timestamps;
            Buffer.Resource->Map(0, &readbackBufferRange, reinterpret_cast<void**>(&timestamps));

            for (int i = 0; i < count; ++i)
                outTimestamps[i] = timestamps[index + i];

            D3D12_RANGE emptyRange{ 0, 0 };
            Buffer.Resource->Unmap(0, &emptyRange);
        }
    };

    struct DescriptorHeap
    {
        ID3D12DescriptorHeap* Heap;
        UINT DescriptorSize;
        uint32_t DescriptorsCount;
		uint32_t BindlessDescriptorsCount;
        uint32_t DescriptorIndex;
        uint32_t DescriptorsInUse;
        bool IsResizable;
		bool IsShaderVisible;
        D3D12_DESCRIPTOR_HEAP_TYPE HeapType;
		std::mutex Mutex;
		D3D12_CPU_DESCRIPTOR_HANDLE CpuDescriptorHandleStart;
		D3D12_GPU_DESCRIPTOR_HANDLE GpuDescriptorHandleStart;

        void Init(uint32_t descriptorsCount, uint32_t bindlessDescriptorsCount, D3D12_DESCRIPTOR_HEAP_TYPE type, const std::string& name, bool isShaderVisible = false, bool resizable = false)
        {
            DescriptorsCount = descriptorsCount;
			BindlessDescriptorsCount = bindlessDescriptorsCount;
            DescriptorIndex = 0;
            DescriptorsInUse = 0;
            IsResizable = resizable;
			IsShaderVisible = isShaderVisible;
            HeapType = type;

            D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
            heapDesc.NumDescriptors = descriptorsCount + bindlessDescriptorsCount;
            heapDesc.Type = HeapType;
            heapDesc.Flags = isShaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
            ThrowIfFailed(s_Device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&Heap)));
            SetObjectName(Heap, name);

			CpuDescriptorHandleStart = Heap->GetCPUDescriptorHandleForHeapStart();
			if (isShaderVisible)
				GpuDescriptorHandleStart = Heap->GetGPUDescriptorHandleForHeapStart();

            DescriptorSize = s_Device->GetDescriptorHandleIncrementSize(HeapType);
        }

        D3D12_CPU_DESCRIPTOR_HANDLE GetCPUHandle(int index) const
        {
            return CD3DX12_CPU_DESCRIPTOR_HANDLE(CpuDescriptorHandleStart, DescriptorIndex + index, DescriptorSize);
        }

        D3D12_CPU_DESCRIPTOR_HANDLE GetBindlessCPUHandle(int index) const
        {
            return CD3DX12_CPU_DESCRIPTOR_HANDLE(CpuDescriptorHandleStart, DescriptorsCount + index, DescriptorSize);
		}

        D3D12_GPU_DESCRIPTOR_HANDLE GetGPUHandle(int index) const
        {
            return CD3DX12_GPU_DESCRIPTOR_HANDLE(GpuDescriptorHandleStart, DescriptorIndex + index, DescriptorSize);
        }

        D3D12_GPU_DESCRIPTOR_HANDLE GetBindlessGPUHandle(int index) const
        {
            return CD3DX12_GPU_DESCRIPTOR_HANDLE(GpuDescriptorHandleStart, DescriptorsCount + index, DescriptorSize);
		}

        uint32_t GetDescriptorHandleIndex(D3D12_CPU_DESCRIPTOR_HANDLE handle) const
        {
            return (static_cast<int64_t>(handle.ptr) - static_cast<int64_t>(CpuDescriptorHandleStart.ptr)) / DescriptorSize;
        }

        bool CheckSize()
        {
			const bool needsResize = DescriptorsInUse > DescriptorsCount && IsResizable;
            if (needsResize)
            {
				std::lock_guard<std::mutex> lock(Mutex);

                DescriptorsCount = DescriptorsInUse * 2;

                ID3D12DescriptorHeap* oldHeap = Heap;
                D3D12_DESCRIPTOR_HEAP_DESC heapDesc = oldHeap->GetDesc();
                heapDesc.NumDescriptors = DescriptorsCount + BindlessDescriptorsCount;
                ThrowIfFailed(s_Device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&Heap)));
                oldHeap->Release();

                CpuDescriptorHandleStart = Heap->GetCPUDescriptorHandleForHeapStart();
                if (IsShaderVisible)
                    GpuDescriptorHandleStart = Heap->GetGPUDescriptorHandleForHeapStart();
            }

            DescriptorsInUse = 0;
			return needsResize;
        }

        void AdvanceIndex(int offset)
        {
            DescriptorIndex = (DescriptorIndex + offset) % DescriptorsCount;
            DescriptorsInUse += offset;
        }

        void CopyDescriptors(const DescriptorHeap& heap, uint32_t sourceDescriptorIndex, uint32_t destDescriptorIndex, uint32_t descriptorsCount)
        {
            std::lock_guard<std::mutex> lock(Mutex);
			s_Device->CopyDescriptorsSimple(descriptorsCount, GetCPUHandle(destDescriptorIndex), heap.GetCPUHandle(sourceDescriptorIndex), HeapType);
        }

        void CopyBindlessDescriptors(const DescriptorHeap& heap, uint32_t sourceDescriptorIndex, uint32_t destDescriptorIndex, uint32_t descriptorsCount)
        {
            std::lock_guard<std::mutex> lock(Mutex);
            s_Device->CopyDescriptorsSimple(descriptorsCount, GetBindlessCPUHandle(destDescriptorIndex), heap.GetCPUHandle(sourceDescriptorIndex), HeapType);
        }
    };

    struct IndexPool
    {
        void Init(uint32_t indexCount)
        {
            FreeIndices.resize(indexCount);
            for (uint32_t i = 0; i < indexCount; ++i)
                FreeIndices[i] = indexCount - i - 1;
        }

        uint32_t GetFreeIndex()
        {
            std::lock_guard<std::mutex> lock(Mutex);

            assert(!FreeIndices.empty());

            const uint32_t index = FreeIndices.back();
            FreeIndices.pop_back();

            return index;
        }

        void ReturnIndex(uint32_t index)
        {
            std::lock_guard<std::mutex> lock(Mutex);
            FreeIndices.push_back(index);
        }

	private:
        std::vector<uint32_t> FreeIndices;
        std::mutex Mutex;
    };

    constexpr TextureInternalFormat k_SwapChainColorFormat = TextureInternalFormat::RGBA8;
    constexpr TextureInternalFormat k_SwapChainDepthFormat = TextureInternalFormat::DEPTH_24_STENCIL_8;

    constexpr int k_MaxResourcesPerDraw = 8;
    constexpr int k_MaxTexturesPerDraw = 16;
    constexpr int k_MaxRTResources = 1;

    constexpr int k_TexturesDescriptorsOffset = 0;
    constexpr int k_BuffersDescriptorsOffset = k_TexturesDescriptorsOffset + k_MaxTexturesPerDraw;
    constexpr int k_ConstantBuffersDescriptorsOffset = k_BuffersDescriptorsOffset + k_MaxResourcesPerDraw;
    constexpr int k_RWTexturesDescriptorsOffset = k_ConstantBuffersDescriptorsOffset + k_MaxResourcesPerDraw;
    constexpr int k_RWBufferDescriptorsOffset = k_RWTexturesDescriptorsOffset + k_MaxResourcesPerDraw;
    constexpr int k_RTResourcesDescriptorsOffset = k_RWBufferDescriptorsOffset + k_MaxResourcesPerDraw;

	constexpr int k_ResourceDescriptorHeapAdvance = k_MaxTexturesPerDraw + k_MaxResourcesPerDraw * 4 + k_MaxRTResources; // SRV Textures, SRV Buffers, CBV, UAV Textures, UAV Buffers, RT Resources
    constexpr int k_SamplerDescriptorHeapAdvance = k_MaxResourcesPerDraw;

    constexpr int k_ResourceDescriptorHeapCapacity = k_ResourceDescriptorHeapAdvance * 512;
    constexpr int k_SamplerDescriptorHeapCapacity = 2048;

    HWND s_Window;
    IDXGISwapChain4* s_SwapChain;
    int s_SwapChainWidth;
    int s_SwapChainHeight;

    ID3D12CommandQueue* s_RenderQueue;
    ID3D12CommandQueue* s_CopyQueue;
    CommandList* s_RenderCommandList;
    CommandList* s_CopyCommandList;

    ID3D12InfoQueue* s_InfoQueue;
    std::mutex s_InfoQueueMutex;

    DescriptorHeap s_ColorBackbufferDescriptorHeap;
    DescriptorHeap s_DepthBackbufferDescriptorHeap;
    DescriptorHeap s_ColorTargetDescriptorHeap;
    DescriptorHeap s_DepthTargetDescriptorHeap;
    DescriptorHeap s_BoundResourceDescriptorHeap;
    DescriptorHeap s_BoundResourceStagingDescriptorHeap;
    DescriptorHeap s_BoundSamplerDescriptorHeap;
    DescriptorHeap s_BoundSamplerStagingDescriptorHeap;

	IndexPool s_ImGuiDescriptorIndexPool;
    DescriptorHeap s_ImGuiDescriptorHeap;

	IndexPool s_AllocatedResourcesIndexPool;
	IndexPool s_AllocatedSamplersIndexPool;
    DescriptorHeap s_AllocatedResourcesDescriptorHeap;
    DescriptorHeap s_AllocatedSamplersDescriptorHeap;

    float s_ClearColor[4] = {0, 0, 0, 0};
    float s_ClearDepth = 1;
    RenderTargetState s_RenderTargetStates[static_cast<int>(FramebufferAttachment::MAX)];

    D3D12_VIEWPORT s_CurrentViewport;
    D3D12_RECT s_CurrentScissorsRect;

    ResourceData s_ColorBackbuffers[GraphicsBackend::GetMaxFramesInFlight()];
    ResourceData s_DepthBackbuffers[GraphicsBackend::GetMaxFramesInFlight()];

    ID3D12RootSignature* s_RootSignature;

    TimestampCollector s_RenderTimestampCollector;
    TimestampCollector s_CopyTimestampCollector;
    ID3D12Fence* s_TimestampFence;
    uint64_t s_GpuStartTimestamp;
    uint64_t s_CpuStartTimestamp;

    std::shared_mutex s_CommandListPoolMutex;
    std::shared_mutex s_UploadBuffersMutex;
    std::unordered_map<std::thread::id, CommandList*> s_UploadCommandLists;
    std::unordered_map<std::thread::id, GraphicsBackendBuffer> s_UploadBuffers;
    // Value of the render command list fence that is reached when the last upload from the main thread is finished
    uint64_t s_MainThreadUploadFenceValue = 0;

    ID3D12Fence* s_RenderQueueFence;
    ID3D12Fence* s_CopyQueueFence;
    HANDLE s_RenderQueueFenceEvent;
    HANDLE s_CopyQueueFenceEvent;
    uint64_t s_FenceValue;

    ResourceData* s_BoundRWTextures[k_MaxResourcesPerDraw];
    ResourceData* s_BoundRWBuffers[k_MaxResourcesPerDraw];
    std::vector<D3D12_RESOURCE_BARRIER> s_PendingTransitions;

    void GetHardwareAdapter(IDXGIFactory7* pFactory, IDXGIAdapter4** ppAdapter)
    {
        for (UINT i = 0; pFactory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(ppAdapter)) != DXGI_ERROR_NOT_FOUND; ++i)
        {
            DXGI_ADAPTER_DESC3 desc;
            (*ppAdapter)->GetDesc3(&desc);
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
                continue;

            wprintf(L"Adapter: %s\n", desc.Description);
            break;
        }
    }

    void ResetRenderTargetStates()
    {
        constexpr int max = static_cast<int>(FramebufferAttachment::MAX);
        for (int i = 0; i < max; ++i)
        {
            const FramebufferAttachment attachment = static_cast<FramebufferAttachment>(i);

            RenderTargetState& state = s_RenderTargetStates[i];
            state.IsEnabled = attachment == FramebufferAttachment::COLOR_ATTACHMENT0;
            state.NeedClear = false;
            if (!state.IsEnabled)
	            state.Format = TextureInternalFormat::INVALID;
        }
    }

    void PrintInfoQueueMessages()
    {
        if (!s_InfoQueue)
            return;

        std::lock_guard<std::mutex> lock(s_InfoQueueMutex);

        const auto GetMessageCategoryName = [](const D3D12_MESSAGE_CATEGORY category) -> const char*
        {
            switch (category)
            {
                case D3D12_MESSAGE_CATEGORY_APPLICATION_DEFINED:
                    return "Application Defined";
                case D3D12_MESSAGE_CATEGORY_MISCELLANEOUS:
                    return "Miscellaneous";
                case D3D12_MESSAGE_CATEGORY_INITIALIZATION:
                    return "Initialization";
                case D3D12_MESSAGE_CATEGORY_CLEANUP:
                    return "Cleanup";
                case D3D12_MESSAGE_CATEGORY_COMPILATION:
                    return "Compilation";
                case D3D12_MESSAGE_CATEGORY_STATE_CREATION:
                    return "State Creation";
                case D3D12_MESSAGE_CATEGORY_STATE_SETTING:
                    return "State Setting";
                case D3D12_MESSAGE_CATEGORY_STATE_GETTING:
                    return "State Getting";
                case D3D12_MESSAGE_CATEGORY_RESOURCE_MANIPULATION:
                    return "Resource Manipulation";
                case D3D12_MESSAGE_CATEGORY_EXECUTION:
                    return "Execution";
                case D3D12_MESSAGE_CATEGORY_SHADER:
                    return "Shader";
            }
        };

        UINT64 messageCount = s_InfoQueue->GetNumStoredMessages();
        for (UINT64 i = 0; i < messageCount; ++i)
        {
            SIZE_T messageLength = 0;
            s_InfoQueue->GetMessage(i, nullptr, &messageLength);
            D3D12_MESSAGE* message = (D3D12_MESSAGE*)malloc(messageLength);
            s_InfoQueue->GetMessage(i, message, &messageLength);

            const char* description = message->pDescription ? message->pDescription : "";
            switch (message->Severity)
            {
                case D3D12_MESSAGE_SEVERITY_CORRUPTION:
                case D3D12_MESSAGE_SEVERITY_ERROR:
                    Debug::LogErrorFormat("[GraphicsBackend] [{}] {}", GetMessageCategoryName(message->Category), description);
                    break;
                case D3D12_MESSAGE_SEVERITY_WARNING:
                    Debug::LogWarningFormat("[GraphicsBackend] [{}] {}", GetMessageCategoryName(message->Category), description);
                    break;
                case D3D12_MESSAGE_SEVERITY_INFO:
                case D3D12_MESSAGE_SEVERITY_MESSAGE:
                    Debug::LogInfoFormat("[GraphicsBackend] [{}] {}", GetMessageCategoryName(message->Category), description);
                    break;
            }

            free(message);
        }

        s_InfoQueue->ClearStoredMessages();
    }

    ResourceData& GetCurrentColorBackbuffer()
    {
        return s_ColorBackbuffers[s_SwapChain->GetCurrentBackBufferIndex()];
    }

    ResourceData& GetCurrentDepthBackbuffer()
    {
        return s_DepthBackbuffers[s_SwapChain->GetCurrentBackBufferIndex()];
    }

    void GetWindowSize(HWND window, int& outWidth, int& outHeight)
    {
        RECT rect;
        GetClientRect(window, &rect);
        outWidth = std::max<int>(rect.right - rect.left, 1);
        outHeight = std::max<int>(rect.bottom - rect.top, 1);
    }

    inline void ThrowIfFailed(HRESULT result)
    {
        if (FAILED(result))
        {
            PrintInfoQueueMessages();

            const uint32_t resultCode = static_cast<uint32_t>(result);
            if (resultCode == 0x887A0005)
            {
                const uint32_t removeReasonCode = static_cast<uint32_t>(s_Device->GetDeviceRemovedReason());
                Debug::LogErrorFormat("[GraphicsBackend] Device removed with reason {:#08X}", removeReasonCode);
            }
            else
                Debug::LogErrorFormat("[GraphicsBackend] Failed with HRESULT {:#08X}", resultCode);

            Aftermath::CreateDump();

            throw std::exception();
        }
    }

    void CreateBackbufferResourcesAndViews()
    {
        for (UINT i = 0; i < GraphicsBackend::GetMaxFramesInFlight(); ++i)
        {
            ThrowIfFailed(s_SwapChain->GetBuffer(i, IID_PPV_ARGS(&s_ColorBackbuffers[i].Resource)));
            s_Device->CreateRenderTargetView(s_ColorBackbuffers[i].Resource, nullptr, s_ColorBackbufferDescriptorHeap.GetCPUHandle(i));
            s_ColorBackbuffers[i].State = D3D12_RESOURCE_STATE_COMMON;

            const D3D12_RESOURCE_STATES depthBufferState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
            DXGI_FORMAT format = DX12Helpers::ToTextureInternalFormat(k_SwapChainDepthFormat, true);
            CD3DX12_CLEAR_VALUE clearValue(format, 1, 0);
            D3D12_RESOURCE_DESC depthBackbufferDesc = CD3DX12_RESOURCE_DESC::Tex2D(format, s_SwapChainWidth, s_SwapChainHeight, 1, 0, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
            D3D12_HEAP_PROPERTIES depthBackbufferHeapProps = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
            ThrowIfFailed(s_Device->CreateCommittedResource(&depthBackbufferHeapProps, D3D12_HEAP_FLAG_NONE, &depthBackbufferDesc, depthBufferState, &clearValue, IID_PPV_ARGS(&s_DepthBackbuffers[i].Resource)));
            s_Device->CreateDepthStencilView(s_DepthBackbuffers[i].Resource, nullptr, s_DepthBackbufferDescriptorHeap.GetCPUHandle(i));
            s_DepthBackbuffers[i].State = depthBufferState;

            SetResourceName(s_ColorBackbuffers[i].Resource, "ColorBackbuffer_" + std::to_string(i));
            SetResourceName(s_DepthBackbuffers[i].Resource, "DepthBackbuffer_" + std::to_string(i));
        }
    }

    void CreateSwapChain(HWND window, IDXGIFactory7* factory)
    {
        GetWindowSize(window, s_SwapChainWidth, s_SwapChainHeight);

        DXGI_SWAP_CHAIN_DESC1 swapChainDesc{};
        swapChainDesc.BufferCount = GraphicsBackend::GetMaxFramesInFlight();
        swapChainDesc.Width = s_SwapChainWidth;
        swapChainDesc.Height = s_SwapChainHeight;
        swapChainDesc.Format = DX12Helpers::ToTextureInternalFormat(k_SwapChainColorFormat, true);
        swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        swapChainDesc.SampleDesc.Count = 1;

        IDXGISwapChain1* swapChain;
        ThrowIfFailed(factory->CreateSwapChainForHwnd(
                s_RenderQueue,
                window,
                &swapChainDesc,
                nullptr,
                nullptr,
                &swapChain
        ));
        ThrowIfFailed(swapChain->QueryInterface(__uuidof(IDXGISwapChain4), reinterpret_cast<void**>(&s_SwapChain)));
        swapChain->Release();

        CreateBackbufferResourcesAndViews();
    }

    void WaitForFrameEnd()
    {
	    const uint64_t expectedFenceValue = s_FenceValue - 1;
        if (s_RenderQueueFence->GetCompletedValue() < expectedFenceValue || s_CopyQueueFence->GetCompletedValue() < expectedFenceValue)
        {
            ThrowIfFailed(s_RenderQueueFence->SetEventOnCompletion(expectedFenceValue, s_RenderQueueFenceEvent));
            ThrowIfFailed(s_CopyQueueFence->SetEventOnCompletion(expectedFenceValue, s_CopyQueueFenceEvent));

            const HANDLE events[2] = {s_RenderQueueFenceEvent, s_CopyQueueFenceEvent};
            WaitForMultipleObjects(2, events, true, INFINITE);
        }
    }

    ID3D12GraphicsCommandList6* GetCommandList(GPUQueue queue)
    {
        switch (queue)
        {
			case GPUQueue::RENDER:
                return s_RenderCommandList->List;
            case GPUQueue::COPY:
                return s_CopyCommandList->List;
            default:
                return nullptr;
        }
    }

    void TransitionResources(int transitionsCount, ResourceData** resourcesData, D3D12_RESOURCE_STATES* statesAfter, ID3D12GraphicsCommandList6* commandList)
    {
        for (int i = 0; i < transitionsCount; ++i)
        {
            ResourceData* data = resourcesData[i];
            D3D12_RESOURCE_STATES state = statesAfter[i];

            if (data->State == state)
                continue;

            D3D12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(data->Resource, data->State, state);
            data->State = state;
            commandList->ResourceBarrier(1, &barrier);
        }
    }

    void TransitionResource(ResourceData* resourceData, D3D12_RESOURCE_STATES stateAfter, ID3D12GraphicsCommandList6* commandList)
    {
        TransitionResources(1, &resourceData, &stateAfter, commandList);
    }

    bool IsReadbackResource(ID3D12Resource* resource)
    {
        D3D12_HEAP_PROPERTIES heapProperties{};
        return SUCCEEDED(resource->GetHeapProperties(&heapProperties, nullptr)) && heapProperties.Type == D3D12_HEAP_TYPE_READBACK;
    }

    void AddPendingResourceTransition(ResourceData* resourceData, D3D12_RESOURCE_STATES stateAfter)
    {
        if (resourceData->State == stateAfter)
            return;

        const D3D12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(resourceData->Resource, resourceData->State, stateAfter);
        resourceData->State = stateAfter;

        s_PendingTransitions.push_back(barrier);
	}

    void FlushPendingResourceTransitions(ID3D12GraphicsCommandList6* commandList)
    {
        if (s_PendingTransitions.empty())
            return;

        commandList->ResourceBarrier(static_cast<UINT>(s_PendingTransitions.size()), s_PendingTransitions.data());
        s_PendingTransitions.clear();
	}

    ID3D12Resource* GetUploadBuffer(const std::thread::id& threadId, uint64_t requiredSize, bool isMainThread)
    {
        // Other threads wait for their uploads right away. The main thread doesn't, so the GPU can still be copying
        // the previous upload from the same buffer
        if (isMainThread && s_RenderCommandList->Fence->GetCompletedValue() < s_MainThreadUploadFenceValue)
            s_RenderCommandList->Wait();

        bool hasBuffer;
        GraphicsBackendBuffer buffer{};
        {
            std::shared_lock lock(s_UploadBuffersMutex);
            const auto& it = s_UploadBuffers.find(threadId);
            hasBuffer = it != s_UploadBuffers.end();
            if (hasBuffer)
                buffer = it->second;
        }

        if (!hasBuffer || buffer.Size < requiredSize)
        {
            if (hasBuffer)
                GraphicsBackend::Current()->DeleteBuffer(buffer);

            GraphicsBackendBufferDescriptor descriptor{};
            descriptor.AllowCPUWrites = true;
            descriptor.Size = requiredSize;

            buffer = GraphicsBackend::Current()->CreateBuffer(descriptor, "UploadBuffer");

            {
                std::unique_lock lock(s_UploadBuffersMutex);
                s_UploadBuffers[threadId] = buffer;
            }
        }

        return reinterpret_cast<ResourceData*>(buffer.Buffer)->Resource;
    }

    CommandList* GetUploadCommandList(const std::thread::id& threadId, bool isMainThread)
    {
        CommandList* commandList = nullptr;
        if (isMainThread)
            commandList = s_RenderCommandList;
        else
        {
            {
                std::shared_lock lock(s_CommandListPoolMutex);
                const auto it = s_UploadCommandLists.find(threadId);
                if (it != s_UploadCommandLists.end())
                    commandList = it->second;
            }

            if (!commandList)
            {
                std::unique_lock lock(s_CommandListPoolMutex);
                commandList = new CommandList(s_CopyQueue, D3D12_COMMAND_LIST_TYPE_COPY, "UploadCommandList");
                s_UploadCommandLists[threadId] = commandList;
            }

            commandList->ResetAllocator();
            commandList->Reset();
        }

        return commandList;
    }

    void ReleaseUploadCommandList(CommandList* commandList, bool isMainThread)
    {
        commandList->Execute();

        if (isMainThread)
        {
            s_MainThreadUploadFenceValue = commandList->FenceValue;
            commandList->Reset();
        }
        else
            commandList->Wait();
    }

    void UploadBufferData(ResourceData* resourceData, uint64_t size, const void* data, bool isMainThread)
    {
        const std::thread::id threadId = std::this_thread::get_id();

        ID3D12Resource* bufferUploadHeap = GetUploadBuffer(threadId, size, isMainThread);
        CommandList* commandList = GetUploadCommandList(threadId, isMainThread);

        TransitionResource(resourceData, isMainThread ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON, commandList->List);

        void* mapped = nullptr;
        const D3D12_RANGE range = CD3DX12_RANGE(0, 0);
        bufferUploadHeap->Map(0, &range, &mapped);
        memcpy(mapped, data, size);
        bufferUploadHeap->Unmap(0, nullptr);
        commandList->List->CopyBufferRegion(resourceData->Resource, 0, bufferUploadHeap, 0, size);

        TransitionResource(resourceData, isMainThread ? D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON, commandList->List);

        ReleaseUploadCommandList(commandList, isMainThread);
    }

    void UploadTextureData(ResourceData* resourceData, uint32_t firstSubresource, uint64_t totalSize, uint64_t rowPitch, uint64_t slicePitch, const void* data, bool isMainThread)
    {
        const std::thread::id threadId = std::this_thread::get_id();

        ID3D12Resource* bufferUploadHeap = GetUploadBuffer(threadId, totalSize, isMainThread);
        CommandList* commandList = GetUploadCommandList(threadId, isMainThread);

        D3D12_SUBRESOURCE_DATA subresourceData{};
        subresourceData.pData = data;
        subresourceData.RowPitch = rowPitch;
        subresourceData.SlicePitch = slicePitch;

        TransitionResource(resourceData, isMainThread ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON, commandList->List);
        UpdateSubresources<1>(commandList->List, resourceData->Resource, bufferUploadHeap, 0, firstSubresource, 1, &subresourceData);
        TransitionResource(resourceData, isMainThread ? D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON, commandList->List);

        ReleaseUploadCommandList(commandList, isMainThread);
    }

    void InitRootSignature()
    {
		constexpr int rootParametersCount = 3;
        CD3DX12_ROOT_PARAMETER1 rootParameters[rootParametersCount];

		constexpr int resourceRangesCount = 6;
        CD3DX12_DESCRIPTOR_RANGE1 resourceRanges[resourceRangesCount];
        resourceRanges[0].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, k_MaxTexturesPerDraw, 0, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE); // textures
        resourceRanges[1].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, k_MaxResourcesPerDraw, 0, 1, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE); // buffers
        resourceRanges[2].Init(D3D12_DESCRIPTOR_RANGE_TYPE_CBV, k_MaxResourcesPerDraw, 0, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE); // constant buffers
        resourceRanges[3].Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, k_MaxResourcesPerDraw, 0, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE); // RW textures
        resourceRanges[4].Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, k_MaxResourcesPerDraw, 0, 1, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE); // RW buffers
        resourceRanges[5].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, k_MaxRTResources, 0, 3, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE); // RT resources

        CD3DX12_DESCRIPTOR_RANGE1 samplersRange;
        samplersRange.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, k_MaxResourcesPerDraw, 0, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE);

        // Bindless buffers and textures share one region of the heap: every range starts at offset 0 and is told apart by register space
        constexpr int bindlessRangesCount = 2;
        CD3DX12_DESCRIPTOR_RANGE1 bindlessRanges[bindlessRangesCount];
        bindlessRanges[0].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 0, 2, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE, 0); // bindless buffers
        bindlessRanges[1].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 0, 4, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE, 0); // bindless textures

        CD3DX12_ROOT_PARAMETER1 resourceParameter{};
        resourceParameter.InitAsDescriptorTable(resourceRangesCount, &resourceRanges[0], D3D12_SHADER_VISIBILITY_ALL);
        rootParameters[0] = resourceParameter;

        CD3DX12_ROOT_PARAMETER1 samplersParameter{};
        samplersParameter.InitAsDescriptorTable(1, &samplersRange, D3D12_SHADER_VISIBILITY_ALL);
        rootParameters[1] = samplersParameter;

		CD3DX12_ROOT_PARAMETER1 bindlessResourcesParameter{};
        bindlessResourcesParameter.InitAsDescriptorTable(bindlessRangesCount, &bindlessRanges[0], D3D12_SHADER_VISIBILITY_ALL);
		rootParameters[2] = bindlessResourcesParameter;

        D3D12_VERSIONED_ROOT_SIGNATURE_DESC rootSignatureDesc{};
        rootSignatureDesc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
        rootSignatureDesc.Desc_1_1.NumParameters = rootParametersCount;
        rootSignatureDesc.Desc_1_1.pParameters = &rootParameters[0];
        rootSignatureDesc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ID3DBlob* rootSignatureBlob;
        ID3DBlob* errorBlob;
        if (!SUCCEEDED(D3D12SerializeVersionedRootSignature(&rootSignatureDesc, &rootSignatureBlob, &errorBlob)))
        {
            Debug::LogError(static_cast<const char *>(errorBlob->GetBufferPointer()));
            throw std::runtime_error(static_cast<const char *>(errorBlob->GetBufferPointer()));
        }

        ThrowIfFailed(DX12Local::s_Device->CreateRootSignature(0, rootSignatureBlob->GetBufferPointer(), rootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&s_RootSignature)));
    }
}

#define ThrowIfFailed DX12Local::ThrowIfFailed

void GraphicsBackendDX12::Init(void* data)
{
    GraphicsBackendBase::Init(data);

    const int debugLayer = Arguments::Get<int>("-debuglayer");
    const bool enableAftermath = Arguments::Contains("-aftermath");

    Aftermath::SetEnabled(enableAftermath);

    // The PIX capturer has to be loaded before any D3D12 call to hook the device
    if (Arguments::Contains("-pix"))
        PixCapture::Load();

    if (debugLayer)
    {
        ID3D12Debug3* debugController;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
        {
            if (debugLayer > 0)
				debugController->EnableDebugLayer();
            if (debugLayer > 1)
            {
                debugController->SetEnableGPUBasedValidation(TRUE);
                debugController->SetEnableSynchronizedCommandQueueValidation(true);
            }
		}
    }

    IDXGIFactory7* factory;
    ThrowIfFailed(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));

    IDXGIAdapter4* adapter;
    DX12Local::GetHardwareAdapter(factory, &adapter);

    ThrowIfFailed(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_1, IID_PPV_ARGS(&DX12Local::s_Device)));

	Aftermath::Initialize(DX12Local::s_Device);

    if (debugLayer)
        ThrowIfFailed(DX12Local::s_Device->QueryInterface(IID_PPV_ARGS(&DX12Local::s_InfoQueue)));

    D3D12_COMMAND_QUEUE_DESC commandQueueDesc{};
    commandQueueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ThrowIfFailed(DX12Local::s_Device->CreateCommandQueue(&commandQueueDesc, IID_PPV_ARGS(&DX12Local::s_RenderQueue)));

    commandQueueDesc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    ThrowIfFailed(DX12Local::s_Device->CreateCommandQueue(&commandQueueDesc, IID_PPV_ARGS(&DX12Local::s_CopyQueue)));

    DX12Local::SetObjectName(DX12Local::s_RenderQueue, "RenderQueue");
    DX12Local::SetObjectName(DX12Local::s_CopyQueue, "CopyQueue");

    DX12Local::s_ColorBackbufferDescriptorHeap.Init(GraphicsBackend::GetMaxFramesInFlight(), 0, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, "Color Backbuffer Descriptors");
    DX12Local::s_DepthBackbufferDescriptorHeap.Init(GraphicsBackend::GetMaxFramesInFlight(), 0, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, "Depth Backbuffer Descriptors");

	DX12Local::s_AllocatedResourcesIndexPool.Init(DX12Local::k_ResourceDescriptorHeapCapacity);
	DX12Local::s_AllocatedSamplersIndexPool.Init(DX12Local::k_SamplerDescriptorHeapCapacity);
    DX12Local::s_AllocatedResourcesDescriptorHeap.Init(DX12Local::k_ResourceDescriptorHeapCapacity, 0, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, "Allocated Resources Descriptors");
    DX12Local::s_AllocatedSamplersDescriptorHeap.Init(DX12Local::k_SamplerDescriptorHeapCapacity, 0, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, "Allocated Samplers Descriptors");

    DX12Local::s_Window = static_cast<HWND>(data);
    DX12Local::CreateSwapChain(DX12Local::s_Window, factory);

    DX12Local::s_BoundResourceDescriptorHeap.Init(DX12Local::k_ResourceDescriptorHeapCapacity, DX12Local::k_ResourceDescriptorHeapCapacity, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, "Bound Resources Descriptors", true, true);
    DX12Local::s_BoundResourceStagingDescriptorHeap.Init(DX12Local::k_ResourceDescriptorHeapAdvance, 0, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, "Bound Resources Staging Descriptor", false);
    DX12Local::s_BoundSamplerDescriptorHeap.Init(DX12Local::k_SamplerDescriptorHeapCapacity, 0, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, "Bound Samplers Descriptor", true);
    DX12Local::s_BoundSamplerStagingDescriptorHeap.Init(DX12Local::k_SamplerDescriptorHeapAdvance, 0, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, "Bound Samplers Staging Descriptors");

    DX12Local::s_ColorTargetDescriptorHeap.Init(1024, 0, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, "Color Target Descriptors");
    DX12Local::s_DepthTargetDescriptorHeap.Init(1024, 0, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, "Depth Target Descriptors");

    DX12Local::s_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&DX12Local::s_RenderQueueFence));
    DX12Local::s_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&DX12Local::s_CopyQueueFence));
    DX12Local::s_RenderQueueFenceEvent = CreateEvent(nullptr, false, false, nullptr);
    DX12Local::s_CopyQueueFenceEvent = CreateEvent(nullptr, false, false, nullptr);
    DX12Local::s_FenceValue = 1;

    DX12Local::s_RenderCommandList = new DX12Local::CommandList(DX12Local::s_RenderQueue, D3D12_COMMAND_LIST_TYPE_DIRECT, "RenderCommandList");
    DX12Local::s_CopyCommandList = new DX12Local::CommandList(DX12Local::s_CopyQueue, D3D12_COMMAND_LIST_TYPE_COPY, "CopyCommandList");

    DX12Local::InitRootSignature();
    DX12Local::ResetRenderTargetStates();

    DX12Local::s_RenderTimestampCollector.Init(D3D12_QUERY_HEAP_TYPE_TIMESTAMP);

    D3D12_FEATURE_DATA_D3D12_OPTIONS3 options3;
    ThrowIfFailed(DX12Local::s_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3, &options3, sizeof(options3)));
    m_CopyTimestampSupported = options3.CopyQueueTimestampQueriesSupported;
    if (m_CopyTimestampSupported)
        DX12Local::s_CopyTimestampCollector.Init(D3D12_QUERY_HEAP_TYPE_COPY_QUEUE_TIMESTAMP);

    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5;
    ThrowIfFailed(DX12Local::s_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5)));
    m_RaytracingTier = options5.RaytracingTier;

    ThrowIfFailed(DX12Local::s_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&DX12Local::s_TimestampFence)));

    DX12Local::SetObjectName(DX12Local::s_TimestampFence, "TimestampFence");

    uint64_t cpuTimestamp;
    DX12Local::s_CpuStartTimestamp = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    ThrowIfFailed(DX12Local::s_RenderQueue->GetClockCalibration(&DX12Local::s_GpuStartTimestamp, &cpuTimestamp));

    DX12Local::s_RenderCommandList->Reset();
    DX12Local::s_CopyCommandList->Reset();

    Aftermath::CreateContextHandle(DX12Local::s_RenderCommandList->List);
    Aftermath::CreateContextHandle(DX12Local::s_CopyCommandList->List);
}

GraphicsBackendName GraphicsBackendDX12::GetName()
{
    return GraphicsBackendName::DX12;
}

void GraphicsBackendDX12::InitNewFrame()
{
    GraphicsBackendBase::InitNewFrame();

    int windowWidth;
    int windowHeight;
    DX12Local::GetWindowSize(DX12Local::s_Window, windowWidth, windowHeight);
    if (windowWidth != DX12Local::s_SwapChainWidth || windowHeight != DX12Local::s_SwapChainHeight)
    {
        DX12Local::WaitForFrameEnd();

        for (DX12Local::ResourceData& backbuffer : DX12Local::s_ColorBackbuffers)
            backbuffer.Resource->Release();

        for (DX12Local::ResourceData& backbuffer : DX12Local::s_DepthBackbuffers)
            backbuffer.Resource->Release();

        const DXGI_FORMAT format = DX12Helpers::ToTextureInternalFormat(DX12Local::k_SwapChainColorFormat, true);
        DX12Local::s_SwapChain->ResizeBuffers(GraphicsBackend::GetMaxFramesInFlight(), windowWidth, windowHeight, format, 0);
        DX12Local::s_SwapChainWidth = windowWidth;
        DX12Local::s_SwapChainHeight = windowHeight;

        DX12Local::CreateBackbufferResourcesAndViews();
    }
}

void GraphicsBackendDX12::WaitForPreviousFrame()
{
    DX12Local::WaitForFrameEnd();

    DeleteResources();
    
    DX12Local::s_RenderCommandList->Close();
    DX12Local::s_RenderCommandList->ResetAllocator();
    DX12Local::s_RenderCommandList->Reset();
    
    DX12Local::s_CopyCommandList->Close();
    DX12Local::s_CopyCommandList->ResetAllocator();
    DX12Local::s_CopyCommandList->Reset();

    if (DX12Local::s_BoundResourceDescriptorHeap.CheckSize())
        DX12Local::s_BoundResourceDescriptorHeap.CopyBindlessDescriptors(DX12Local::s_AllocatedResourcesDescriptorHeap, 0, 0, DX12Local::s_BoundResourceDescriptorHeap.BindlessDescriptorsCount);
    DX12Local::s_BoundSamplerDescriptorHeap.CheckSize();
    DX12Local::s_ColorTargetDescriptorHeap.CheckSize();
    DX12Local::s_DepthTargetDescriptorHeap.CheckSize();
	DX12Local::s_ImGuiDescriptorHeap.CheckSize();
}

void GraphicsBackendDX12::FillImGuiInitData(void* data)
{
    struct InitDataDX12
    {
        void* Window;
        ID3D12Device* Device;
        ID3D12CommandQueue* CommandQueue;
        int MaxFramesInFlight;
        DXGI_FORMAT ColorFormat;
        DXGI_FORMAT DepthFormat;
        ID3D12DescriptorHeap* DescriptorHeap;
        std::function<void(D3D12_CPU_DESCRIPTOR_HANDLE*, D3D12_GPU_DESCRIPTOR_HANDLE*)> SrvDescriptorAllocFn;
        std::function<void(D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE)> SrvDescriptorFreeFn;
    };

    InitDataDX12* initData = static_cast<InitDataDX12*>(data);
    initData->Window = DX12Local::s_Window;
    initData->Device = DX12Local::s_Device;
    initData->CommandQueue = DX12Local::s_RenderQueue;
    initData->MaxFramesInFlight = GraphicsBackend::GetMaxFramesInFlight();
    initData->ColorFormat = DX12Helpers::ToTextureInternalFormat(DX12Local::k_SwapChainColorFormat, true);
    initData->DepthFormat = DX12Helpers::ToTextureInternalFormat(DX12Local::k_SwapChainDepthFormat, true);

	DX12Local::s_ImGuiDescriptorIndexPool.Init(64);
    DX12Local::s_ImGuiDescriptorHeap.Init(64, 64, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, "ImGui Descriptors", true);

    initData->DescriptorHeap = DX12Local::s_ImGuiDescriptorHeap.Heap;
    initData->SrvDescriptorAllocFn = [](D3D12_CPU_DESCRIPTOR_HANDLE* outCpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE* outGpuHandle)
        {
            const uint32_t index = DX12Local::s_ImGuiDescriptorIndexPool.GetFreeIndex();
            *outCpuHandle = DX12Local::s_ImGuiDescriptorHeap.GetBindlessCPUHandle(index);
			*outGpuHandle = DX12Local::s_ImGuiDescriptorHeap.GetBindlessGPUHandle(index);
        };
    initData->SrvDescriptorFreeFn = [](D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle)
        {
            const uint32_t index = DX12Local::s_ImGuiDescriptorHeap.GetDescriptorHandleIndex(cpuHandle);
            DX12Local::s_ImGuiDescriptorIndexPool.ReturnIndex(index);
        };
}

void GraphicsBackendDX12::FillImGuiFrameData(void *data)
{
    struct FrameDataDX12
    {
        ID3D12GraphicsCommandList* CommandList;
    };

    D3D12_CPU_DESCRIPTOR_HANDLE backbufferHandle = DX12Local::s_ColorBackbufferDescriptorHeap.GetCPUHandle(DX12Local::s_SwapChain->GetCurrentBackBufferIndex());

    DX12Local::s_RenderCommandList->List->OMSetRenderTargets(1, &backbufferHandle, false, nullptr);
    DX12Local::s_RenderCommandList->List->SetDescriptorHeaps(1, &DX12Local::s_ImGuiDescriptorHeap.Heap);

    FrameDataDX12* imguiData = reinterpret_cast<FrameDataDX12*>(data);
    imguiData->CommandList = DX12Local::s_RenderCommandList->List;
}

GraphicsBackendTexture GraphicsBackendDX12::CreateTexture(const GraphicsBackendTextureDescriptor& descriptor, const std::string& name)
{
    DXGI_FORMAT dxResourceFormat = DX12Helpers::ToTextureInternalFormat(descriptor.Format, descriptor.Linear);

    D3D12_CLEAR_VALUE clearValue;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE;
    if (descriptor.RenderTarget)
    {
        if (IsDepthFormat(descriptor.Format))
        {
            flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
            clearValue = CD3DX12_CLEAR_VALUE(dxResourceFormat, DX12Local::s_ClearDepth, 0);
        }
        else
        {
            flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            state = D3D12_RESOURCE_STATE_RENDER_TARGET;
            clearValue = CD3DX12_CLEAR_VALUE(dxResourceFormat, DX12Local::s_ClearColor);
        }
    }

    if (descriptor.ReadWrite)
        flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    switch (dxResourceFormat)
    {
        case DXGI_FORMAT_D16_UNORM:
            dxResourceFormat = DXGI_FORMAT_R16_TYPELESS;
            break;
        case DXGI_FORMAT_D32_FLOAT:
            dxResourceFormat = DXGI_FORMAT_R32_TYPELESS;
            break;
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
            dxResourceFormat = DXGI_FORMAT_R24G8_TYPELESS;
            break;
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
            dxResourceFormat = DXGI_FORMAT_R32G8X24_TYPELESS;
            break;
    }

    uint32_t depth = max(descriptor.Depth, 1);
    D3D12_RESOURCE_DESC desc;
    switch (descriptor.Type)
    {
        case TextureType::TEXTURE_1D:
        case TextureType::TEXTURE_1D_ARRAY:
            desc = CD3DX12_RESOURCE_DESC::Tex1D(dxResourceFormat, descriptor.Width, depth, descriptor.MipLevels, flags);
            break;
        case TextureType::TEXTURE_2D:
        case TextureType::TEXTURE_2D_MULTISAMPLE:
        case TextureType::TEXTURE_2D_ARRAY:
        case TextureType::TEXTURE_2D_MULTISAMPLE_ARRAY:
            desc = CD3DX12_RESOURCE_DESC::Tex2D(dxResourceFormat, descriptor.Width, descriptor.Height, depth, descriptor.MipLevels, 1, 0, flags);
            break;
        case TextureType::TEXTURE_CUBEMAP:
        case TextureType::TEXTURE_CUBEMAP_ARRAY:
            desc = CD3DX12_RESOURCE_DESC::Tex2D(dxResourceFormat, descriptor.Width, descriptor.Height, 6 * depth, descriptor.MipLevels, 1, 0, flags);
            break;
        case TextureType::TEXTURE_3D:
            desc = CD3DX12_RESOURCE_DESC::Tex3D(dxResourceFormat, descriptor.Width, descriptor.Height, depth, descriptor.MipLevels, flags);
            break;
        case TextureType::TEXTURE_RECTANGLE:
        case TextureType::TEXTURE_BUFFER:
            break;
    }

    const D3D12_HEAP_PROPERTIES heapProps = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);

    ID3D12Resource* dxTexture;
    ThrowIfFailed(DX12Local::s_Device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc, state, descriptor.RenderTarget ? &clearValue : nullptr, IID_PPV_ARGS(&dxTexture)));

    DX12Local::SetResourceName(dxTexture, name);

    DX12Local::ResourceData* resourceData = new DX12Local::ResourceData();
    resourceData->Resource = dxTexture;
    resourceData->State = state;

    GraphicsBackendTexture texture;
    texture.Texture = reinterpret_cast<uint64_t>(resourceData);
    texture.Format = descriptor.Format;
    texture.Type = descriptor.Type;
    texture.IsLinear = descriptor.Linear;
    return texture;
}

GraphicsBackendTextureView GraphicsBackendDX12::CreateTextureView(const GraphicsBackendTextureViewDescriptor& descriptor, const GraphicsBackendTexture& texture, const std::string& name)
{
    DX12Local::ResourceData* resourceData = reinterpret_cast<DX12Local::ResourceData*>(texture.Texture);
    DXGI_FORMAT dxViewFormat = DX12Helpers::ToTextureInternalFormat(descriptor.Format, texture.IsLinear);

    switch (dxViewFormat)
    {
    case DXGI_FORMAT_D16_UNORM:
        dxViewFormat = DXGI_FORMAT_R16_UNORM;
        break;
    case DXGI_FORMAT_D32_FLOAT:
        dxViewFormat = DXGI_FORMAT_R32_FLOAT;
        break;
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
        dxViewFormat = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        break;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        dxViewFormat = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        break;
    }

    DX12Local::ResourceViewData* resourceViewData = new DX12Local::ResourceViewData();
    resourceViewData->ResourceData = resourceData;
    resourceViewData->DescriptorIndex = DX12Local::s_AllocatedResourcesIndexPool.GetFreeIndex();
    resourceViewData->DescriptorHandle = DX12Local::s_AllocatedResourcesDescriptorHeap.GetCPUHandle(resourceViewData->DescriptorIndex);

    if (descriptor.ReadWrite)
    {
        D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
        uavDesc.Format = dxViewFormat;
        uavDesc.ViewDimension = DX12Helpers::ToUAVDimension(texture.Type);

        switch (uavDesc.ViewDimension)
        {
        case D3D12_UAV_DIMENSION_TEXTURE1D:
            uavDesc.Texture1D.MipSlice = descriptor.MipLevel;
            break;
        case D3D12_UAV_DIMENSION_TEXTURE1DARRAY:
            uavDesc.Texture1DArray.MipSlice = descriptor.MipLevel;
            uavDesc.Texture1DArray.ArraySize = -1;
            break;
        case D3D12_UAV_DIMENSION_TEXTURE2D:
            uavDesc.Texture2D.MipSlice = descriptor.MipLevel;
            break;
        case D3D12_UAV_DIMENSION_TEXTURE2DARRAY:
            uavDesc.Texture2DArray.MipSlice = descriptor.MipLevel;
            uavDesc.Texture2DArray.ArraySize = -1;
            break;
        case D3D12_UAV_DIMENSION_TEXTURE3D:
            uavDesc.Texture3D.MipSlice = descriptor.MipLevel;
            break;
        case D3D12_UAV_DIMENSION_TEXTURE2DMSARRAY:
            uavDesc.Texture2DMSArray.ArraySize = -1;
            break;
        }

        DX12Local::s_Device->CreateUnorderedAccessView(resourceData->Resource, nullptr, &uavDesc, resourceViewData->DescriptorHandle);
    }
    else
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = dxViewFormat;
        srvDesc.ViewDimension = DX12Helpers::ToSRVDimension(texture.Type);
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;

        switch (srvDesc.ViewDimension)
        {
        case D3D12_SRV_DIMENSION_TEXTURE1D:
            srvDesc.Texture1D.MipLevels = -1;
            break;
        case D3D12_SRV_DIMENSION_TEXTURE1DARRAY:
            srvDesc.Texture1DArray.MipLevels = -1;
            srvDesc.Texture1DArray.ArraySize = -1;
            break;
        case D3D12_SRV_DIMENSION_TEXTURE2D:
            srvDesc.Texture2D.MipLevels = -1;
            break;
        case D3D12_SRV_DIMENSION_TEXTURE2DARRAY:
            srvDesc.Texture2DArray.MipLevels = -1;
            srvDesc.Texture2DArray.ArraySize = -1;
            break;
        case D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY:
            srvDesc.Texture2DMSArray.ArraySize = -1;
            break;
        case D3D12_SRV_DIMENSION_TEXTURE3D:
            srvDesc.Texture3D.MipLevels = -1;
            break;
        case D3D12_SRV_DIMENSION_TEXTURECUBE:
            srvDesc.TextureCube.MipLevels = -1;
            break;
        case D3D12_SRV_DIMENSION_TEXTURECUBEARRAY:
            srvDesc.TextureCubeArray.MipLevels = -1;
            srvDesc.TextureCubeArray.NumCubes = -1;
            break;
        }

        DX12Local::s_Device->CreateShaderResourceView(resourceData->Resource, &srvDesc, resourceViewData->DescriptorHandle);
        DX12Local::s_BoundResourceDescriptorHeap.CopyBindlessDescriptors(DX12Local::s_AllocatedResourcesDescriptorHeap, resourceViewData->DescriptorIndex, resourceViewData->DescriptorIndex, 1);
    }

    GraphicsBackendTextureView textureView{};
    textureView.TextureView = reinterpret_cast<void*>(resourceViewData);
	textureView.BindlessIndex = resourceViewData->DescriptorIndex;
    return textureView;
}

GraphicsBackendSampler GraphicsBackendDX12::CreateSampler(const GraphicsBackendSamplerDescriptor& descriptor, const std::string& name)
{
    const D3D12_TEXTURE_ADDRESS_MODE dxWrapMode = DX12Helpers::ToTextureWrapMode(descriptor.WrapMode);

    D3D12_SAMPLER_DESC samplerDesc{};
    samplerDesc.Filter = DX12Helpers::ToTextureFilterMode(descriptor.FilteringMode, descriptor.ComparisonFunction);
    samplerDesc.AddressU = dxWrapMode;
    samplerDesc.AddressV = dxWrapMode;
    samplerDesc.AddressW = dxWrapMode;
    samplerDesc.MipLODBias = 0;
    samplerDesc.MaxAnisotropy = 1;
    samplerDesc.ComparisonFunc = DX12Helpers::ToComparisonFunction(descriptor.ComparisonFunction);
    if (descriptor.HasBorderColor)
	    memcpy(&samplerDesc.BorderColor[0], &descriptor.BorderColor[0], 4 * sizeof(float));
    samplerDesc.MinLOD = descriptor.MinLod;
    samplerDesc.MaxLOD = D3D12_FLOAT32_MAX;

    DX12Local::SamplerData* samplerData = new DX12Local::SamplerData();
	samplerData->DescriptorIndex = DX12Local::s_AllocatedSamplersIndexPool.GetFreeIndex();
    samplerData->DescriptorHandle = DX12Local::s_AllocatedSamplersDescriptorHeap.GetCPUHandle(samplerData->DescriptorIndex);
    DX12Local::s_Device->CreateSampler(&samplerDesc, samplerData->DescriptorHandle);

    GraphicsBackendSampler sampler{};
    sampler.Sampler = reinterpret_cast<uint64_t>(samplerData);
    return sampler;
}

void* GraphicsBackendDX12::GetImGuiTextureId(const GraphicsBackendTextureView& textureView)
{
	const DX12Local::ResourceViewData* resourceViewData = reinterpret_cast<DX12Local::ResourceViewData*>(textureView.TextureView);

	const uint32_t descriptorIndex = resourceViewData->DescriptorIndex;
	DX12Local::s_ImGuiDescriptorHeap.CopyDescriptors(DX12Local::s_AllocatedResourcesDescriptorHeap, descriptorIndex, 0, 1);

	const D3D12_GPU_DESCRIPTOR_HANDLE handle = DX12Local::s_ImGuiDescriptorHeap.GetGPUHandle(0);
	DX12Local::s_ImGuiDescriptorHeap.AdvanceIndex(1);
	return reinterpret_cast<void*>(handle.ptr);
}

void GraphicsBackendDX12::DeleteTexture_Internal(const GraphicsBackendTexture& texture)
{
    const DX12Local::ResourceData* resourceData = reinterpret_cast<DX12Local::ResourceData*>(texture.Texture);
    resourceData->Resource->Release();
    delete resourceData;
}

void GraphicsBackendDX12::DeleteTextureView_Internal(const GraphicsBackendTextureView& textureView)
{
    const DX12Local::ResourceViewData* resourceViewData = static_cast<DX12Local::ResourceViewData*>(textureView.TextureView);
    DX12Local::s_AllocatedResourcesIndexPool.ReturnIndex(resourceViewData->DescriptorIndex);
    delete resourceViewData;
}

void GraphicsBackendDX12::DeleteSampler_Internal(const GraphicsBackendSampler& sampler)
{
    const DX12Local::SamplerData* samplerData = reinterpret_cast<DX12Local::SamplerData*>(sampler.Sampler);
    DX12Local::s_AllocatedSamplersIndexPool.ReturnIndex(samplerData->DescriptorIndex);
    delete samplerData;
}

void GraphicsBackendDX12::BindTexture_Internal(const GraphicsBackendTextureView& textureView, uint32_t index)
{
    assert(index < DX12Local::k_MaxTexturesPerDraw);

    const DX12Local::ResourceViewData* resourceViewData = static_cast<DX12Local::ResourceViewData*>(textureView.TextureView);
	DX12Local::AddPendingResourceTransition(resourceViewData->ResourceData, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);

    const D3D12_CPU_DESCRIPTOR_HANDLE destHandle = DX12Local::s_BoundResourceStagingDescriptorHeap.GetCPUHandle(index + DX12Local::k_TexturesDescriptorsOffset);
    DX12Local::s_Device->CopyDescriptorsSimple(1, destHandle, resourceViewData->DescriptorHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
}

void GraphicsBackendDX12::BindRWTexture_Internal(const GraphicsBackendTextureView& textureView, uint32_t index)
{
    assert(index < DX12Local::k_MaxResourcesPerDraw);

    const DX12Local::ResourceViewData* resourceViewData = static_cast<DX12Local::ResourceViewData*>(textureView.TextureView);
    DX12Local::AddPendingResourceTransition(resourceViewData->ResourceData, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

    const D3D12_CPU_DESCRIPTOR_HANDLE destHandle = DX12Local::s_BoundResourceStagingDescriptorHeap.GetCPUHandle(index + DX12Local::k_RWTexturesDescriptorsOffset);
    DX12Local::s_Device->CopyDescriptorsSimple(1, destHandle, resourceViewData->DescriptorHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

	DX12Local::s_BoundRWTextures[index] = resourceViewData->ResourceData;
}

void GraphicsBackendDX12::BindSampler_Internal(const GraphicsBackendSampler& sampler, uint32_t index)
{
    assert(index < DX12Local::k_MaxResourcesPerDraw);

    const DX12Local::SamplerData* samplerData = reinterpret_cast<DX12Local::SamplerData*>(sampler.Sampler);

    const D3D12_CPU_DESCRIPTOR_HANDLE destHandle = DX12Local::s_BoundSamplerStagingDescriptorHeap.GetCPUHandle(index);
    DX12Local::s_Device->CopyDescriptorsSimple(1, destHandle, samplerData->DescriptorHandle, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
}

void GraphicsBackendDX12::GenerateMipmaps(const GraphicsBackendTexture& texture)
{
}

void GraphicsBackendDX12::UploadImagePixels(const GraphicsBackendTexture& texture, int level, CubemapFace cubemapFace, int width, int height, int depth, int imageSize, const void* pixelsData)
{
    DX12Local::ResourceData* resourceData = reinterpret_cast<DX12Local::ResourceData*>(texture.Texture);
    ID3D12Resource* dxTexture = resourceData->Resource;

    int bytesPerRow;
    if (IsCompressedTextureFormat(texture.Format))
    {
        int blockSize = GetBlockSize(texture.Format);
        int blocksPerRow = (width + (blockSize - 1)) / blockSize;
        bytesPerRow = blocksPerRow * GetBlockBytes(texture.Format);
    }
    else
    {
        bytesPerRow = imageSize / height;
    }

    UINT firstSubresource = level;
    if (texture.Type == TextureType::TEXTURE_CUBEMAP || texture.Type == TextureType::TEXTURE_CUBEMAP_ARRAY)
    {
        int totalSize = width << level;
        int mipLevels = std::log2(totalSize) + 1;
        firstSubresource = static_cast<UINT>(cubemapFace) * mipLevels + level;
    }

    UINT64 uploadBufferSize = GetRequiredIntermediateSize(dxTexture, firstSubresource, 1);
    DX12Local::UploadTextureData(resourceData, firstSubresource, uploadBufferSize, bytesPerRow, imageSize, pixelsData, IsMainThread());
}

void GraphicsBackendDX12::AttachRenderTarget(const GraphicsBackendRenderTargetDescriptor& descriptor)
{
    const int attachmentIndex = static_cast<int>(descriptor.Attachment);
    DX12Local::RenderTargetState& state = DX12Local::s_RenderTargetStates[attachmentIndex];

    bool isDepth = IsDepthAttachment(descriptor.Attachment);
    bool isNullTarget = descriptor.Texture.Texture == 0;
    bool isEnabled = descriptor.IsBackbuffer || !isNullTarget;
    TextureInternalFormat backbufferFormat = isDepth ? DX12Local::k_SwapChainDepthFormat : DX12Local::k_SwapChainColorFormat;

    TextureInternalFormat format = descriptor.IsBackbuffer ? backbufferFormat : descriptor.Texture.Format;
    if (!isEnabled)
        format = TextureInternalFormat::INVALID;

    state.IsEnabled = isEnabled;
    state.NeedClear = descriptor.LoadAction == LoadAction::CLEAR;
    state.IsLinear = descriptor.IsBackbuffer || descriptor.Texture.IsLinear;
    state.Format = format;
    state.ResourceData = nullptr;

    if (!state.IsEnabled)
        return;

    if (isDepth)
    {
        if (descriptor.IsBackbuffer)
        {
            state.DescriptorHandle = DX12Local::s_DepthBackbufferDescriptorHeap.GetCPUHandle(DX12Local::s_SwapChain->GetCurrentBackBufferIndex());
            state.ResourceData = &DX12Local::GetCurrentDepthBackbuffer();
        }
        else
        {
            state.DescriptorHandle = DX12Local::s_DepthTargetDescriptorHeap.GetCPUHandle(0);
            DX12Local::s_DepthTargetDescriptorHeap.AdvanceIndex(1);

            D3D12_DEPTH_STENCIL_VIEW_DESC desc{};
            desc.Format = DX12Helpers::ToTextureInternalFormat(descriptor.Texture.Format, descriptor.Texture.IsLinear);
            desc.ViewDimension = DX12Helpers::ToDepthTargetViewDimension(descriptor.Texture.Type);

            switch (desc.ViewDimension)
            {
                case D3D12_DSV_DIMENSION_TEXTURE1D:
                    desc.Texture1D.MipSlice = descriptor.Level;
                    break;
                case D3D12_DSV_DIMENSION_TEXTURE1DARRAY:
                    desc.Texture1DArray.MipSlice = descriptor.Level;
                    desc.Texture1DArray.ArraySize = 1;
                    desc.Texture1DArray.FirstArraySlice = descriptor.Layer;
                    break;
                case D3D12_DSV_DIMENSION_TEXTURE2D:
                    desc.Texture2D.MipSlice = descriptor.Level;
                    break;
                case D3D12_DSV_DIMENSION_TEXTURE2DARRAY:
                    desc.Texture2DArray.MipSlice = descriptor.Level;
                    desc.Texture2DArray.ArraySize = 1;
                    desc.Texture2DArray.FirstArraySlice = descriptor.Layer;
                    break;
                case D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY:
                    desc.Texture2DMSArray.ArraySize = 1;
                    desc.Texture2DMSArray.FirstArraySlice = descriptor.Layer;
                    break;
            }

            state.ResourceData = reinterpret_cast<DX12Local::ResourceData*>(descriptor.Texture.Texture);
            DX12Local::s_Device->CreateDepthStencilView(state.ResourceData->Resource, &desc, state.DescriptorHandle);
        }
    }
    else
    {
        if (descriptor.IsBackbuffer)
        {
            state.DescriptorHandle = DX12Local::s_ColorBackbufferDescriptorHeap.GetCPUHandle(DX12Local::s_SwapChain->GetCurrentBackBufferIndex());
            state.ResourceData = &DX12Local::GetCurrentColorBackbuffer();
        }
        else
        {
            state.DescriptorHandle = DX12Local::s_ColorTargetDescriptorHeap.GetCPUHandle(0);
            DX12Local::s_ColorTargetDescriptorHeap.AdvanceIndex(1);

            D3D12_RENDER_TARGET_VIEW_DESC desc{};
            desc.Format = DX12Helpers::ToTextureInternalFormat(descriptor.Texture.Format, descriptor.Texture.IsLinear);
            desc.ViewDimension = DX12Helpers::ToColorTargetViewDimension(descriptor.Texture.Type);

            switch (desc.ViewDimension)
            {
                case D3D12_RTV_DIMENSION_TEXTURE1D:
                    desc.Texture1D.MipSlice = descriptor.Level;
                    break;
                case D3D12_RTV_DIMENSION_TEXTURE1DARRAY:
                    desc.Texture1DArray.MipSlice = descriptor.Level;
                    desc.Texture1DArray.ArraySize = 1;
                    desc.Texture1DArray.FirstArraySlice = descriptor.Layer;
                    break;
                case D3D12_RTV_DIMENSION_TEXTURE2D:
                    desc.Texture2D.MipSlice = descriptor.Level;
                    break;
                case D3D12_RTV_DIMENSION_TEXTURE2DARRAY:
                    desc.Texture2DArray.MipSlice = descriptor.Level;
                    desc.Texture2DArray.ArraySize = 1;
                    desc.Texture2DArray.FirstArraySlice = descriptor.Layer;
                    break;
                case D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY:
                    desc.Texture2DMSArray.ArraySize = 1;
                    desc.Texture2DMSArray.FirstArraySlice = descriptor.Layer;
                    break;
                case D3D12_RTV_DIMENSION_TEXTURE3D:
                    desc.Texture3D.MipSlice = descriptor.Level;
                    desc.Texture3D.FirstWSlice = descriptor.Layer;
                    desc.Texture3D.WSize = -1;
                    break;
            }

            state.ResourceData = reinterpret_cast<DX12Local::ResourceData*>(descriptor.Texture.Texture);
            DX12Local::s_Device->CreateRenderTargetView(state.ResourceData->Resource, &desc, state.DescriptorHandle);
        }
    }
}

TextureInternalFormat GraphicsBackendDX12::GetRenderTargetFormat(FramebufferAttachment attachment, bool* outIsLinear)
{
    DX12Local::RenderTargetState& state = DX12Local::s_RenderTargetStates[static_cast<int>(attachment)];

    if (!state.IsEnabled && IsDepthAttachment(attachment))
    {
        for (int i = static_cast<int>(FramebufferAttachment::DEPTH_ATTACHMENT); i < static_cast<int>(FramebufferAttachment::MAX); ++i)
        {
            DX12Local::RenderTargetState& depthState = DX12Local::s_RenderTargetStates[i];
            if (depthState.IsEnabled)
            {
                state = depthState;
                break;
            }
        }
    }

    if (outIsLinear)
        *outIsLinear = state.IsLinear;
    return state.Format;
}

GraphicsBackendBuffer GraphicsBackendDX12::CreateBuffer(const GraphicsBackendBufferDescriptor& descriptor, const std::string& name, const void* data)
{
    DX12Local::ResourceData* resourceData = CreateBufferInternal(descriptor, ResourceState::COMMON, name, data);

    GraphicsBackendBuffer buffer{};
    buffer.Buffer = reinterpret_cast<uint64_t>(resourceData);
    buffer.Size = descriptor.Size;
    return buffer;
}

GraphicsBackendBufferView GraphicsBackendDX12::CreateBufferView(const GraphicsBackendBufferViewDescriptor& descriptor, const GraphicsBackendBuffer& buffer, const std::string& name)
{
    DX12Local::ResourceData* resourceData = reinterpret_cast<DX12Local::ResourceData*>(buffer.Buffer);

    DX12Local::ResourceViewData* resourceViewData = new DX12Local::ResourceViewData();
	resourceViewData->ResourceData = resourceData;
	resourceViewData->DescriptorIndex = DX12Local::s_AllocatedResourcesIndexPool.GetFreeIndex();
    resourceViewData->DescriptorHandle = DX12Local::s_AllocatedResourcesDescriptorHeap.GetCPUHandle(resourceViewData->DescriptorIndex);

    if (descriptor.ReadWrite)
    {
        D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
        uavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;

        if (descriptor.Type == BufferType::STRUCTURED_BUFFER)
        {
            const int elementSize = descriptor.Size / descriptor.ElementsCount;
            const int elementOffset = descriptor.Offset / elementSize;

            uavDesc.Format = DXGI_FORMAT_UNKNOWN;
            uavDesc.Buffer.FirstElement = elementOffset;
            uavDesc.Buffer.NumElements = descriptor.ElementsCount;
            uavDesc.Buffer.StructureByteStride = elementSize;
        }
        else if (descriptor.Type == BufferType::TYPED_BUFFER)
        {
            uavDesc.Format = DX12Helpers::ToTextureInternalFormat(descriptor.Format, true);
            uavDesc.Buffer.FirstElement = descriptor.Offset / GetFormatSize(descriptor.Format);
            uavDesc.Buffer.NumElements = descriptor.ElementsCount;
        }
        else if (descriptor.Type == BufferType::BYTE_ADDRESS_BUFFER)
        {
            uavDesc.Format = DXGI_FORMAT_R32_TYPELESS;
            uavDesc.Buffer.FirstElement = descriptor.Offset / 4;
            uavDesc.Buffer.NumElements = descriptor.Size / 4;
            uavDesc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
        }
        
        DX12Local::s_Device->CreateUnorderedAccessView(resourceData->Resource, nullptr, &uavDesc, resourceViewData->DescriptorHandle);
    }
    else
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;

        if (descriptor.Type == BufferType::STRUCTURED_BUFFER)
        {
            const int elementSize = descriptor.Size / descriptor.ElementsCount;
            const int elementOffset = descriptor.Offset / elementSize;

            srvDesc.Format = DXGI_FORMAT_UNKNOWN;
            srvDesc.Buffer.FirstElement = elementOffset;
            srvDesc.Buffer.NumElements = descriptor.ElementsCount;
            srvDesc.Buffer.StructureByteStride = elementSize;
        }
        else if (descriptor.Type == BufferType::TYPED_BUFFER)
        {
            srvDesc.Format = DX12Helpers::ToTextureInternalFormat(descriptor.Format, true);
            srvDesc.Buffer.FirstElement = descriptor.Offset / GetFormatSize(descriptor.Format);
            srvDesc.Buffer.NumElements = descriptor.ElementsCount;
        }
        else if (descriptor.Type == BufferType::BYTE_ADDRESS_BUFFER)
        {
            srvDesc.Format = DXGI_FORMAT_R32_TYPELESS;
            srvDesc.Buffer.FirstElement = descriptor.Offset / 4;
            srvDesc.Buffer.NumElements = descriptor.Size / 4;
            srvDesc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
        }
        
        DX12Local::s_Device->CreateShaderResourceView(resourceData->Resource, &srvDesc, resourceViewData->DescriptorHandle);
		DX12Local::s_BoundResourceDescriptorHeap.CopyBindlessDescriptors(DX12Local::s_AllocatedResourcesDescriptorHeap, resourceViewData->DescriptorIndex, resourceViewData->DescriptorIndex, 1);
    }

    GraphicsBackendBufferView bufferView{};
    bufferView.BufferView = reinterpret_cast<void*>(resourceViewData);
	bufferView.BindlessIndex = resourceViewData->DescriptorIndex;
    return bufferView;
}

void GraphicsBackendDX12::DeleteBuffer_Internal(const GraphicsBackendBuffer& buffer)
{
    const DX12Local::ResourceData* resourceData = reinterpret_cast<DX12Local::ResourceData*>(buffer.Buffer);
    resourceData->Resource->Release();
    delete resourceData;
}

void GraphicsBackendDX12::DeleteBufferView_Internal(const GraphicsBackendBufferView& bufferView)
{
    const DX12Local::ResourceViewData* resourceViewData = static_cast<DX12Local::ResourceViewData*>(bufferView.BufferView);
    DX12Local::s_AllocatedResourcesIndexPool.ReturnIndex(resourceViewData->DescriptorIndex);
    delete resourceViewData;
}

void GraphicsBackendDX12::BindBuffer_Internal(const GraphicsBackendBufferView& bufferView, uint32_t index)
{
    assert(index < DX12Local::k_MaxResourcesPerDraw);
    
    const DX12Local::ResourceViewData* resourceViewData = static_cast<DX12Local::ResourceViewData*>(bufferView.BufferView);
    DX12Local::AddPendingResourceTransition(resourceViewData->ResourceData, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);

    const D3D12_CPU_DESCRIPTOR_HANDLE destHandle = DX12Local::s_BoundResourceStagingDescriptorHeap.GetCPUHandle(index + DX12Local::k_BuffersDescriptorsOffset);
    DX12Local::s_Device->CopyDescriptorsSimple(1, destHandle, resourceViewData->DescriptorHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
}

void GraphicsBackendDX12::BindConstantBuffer_Internal(const GraphicsBackendBuffer &buffer, uint32_t index, int offset, int size)
{
    assert(index < DX12Local::k_MaxResourcesPerDraw);

    size = Math::Align(size, GetConstantBufferOffsetAlignment());

    DX12Local::ResourceData* resourceData = reinterpret_cast<DX12Local::ResourceData*>(buffer.Buffer);
	DX12Local::AddPendingResourceTransition(resourceData, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);

    D3D12_CONSTANT_BUFFER_VIEW_DESC cbvDesc{};
    cbvDesc.BufferLocation = resourceData->Resource->GetGPUVirtualAddress() + offset;
    cbvDesc.SizeInBytes = size;
    
    DX12Local::s_Device->CreateConstantBufferView(&cbvDesc, DX12Local::s_BoundResourceStagingDescriptorHeap.GetCPUHandle(index + DX12Local::k_ConstantBuffersDescriptorsOffset));
}

void GraphicsBackendDX12::BindRWBuffer_Internal(const GraphicsBackendBufferView& bufferView, uint32_t index)
{
    assert(index < DX12Local::k_MaxResourcesPerDraw);
    
    const DX12Local::ResourceViewData* resourceViewData = static_cast<DX12Local::ResourceViewData*>(bufferView.BufferView);
	DX12Local::AddPendingResourceTransition(resourceViewData->ResourceData, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

    const D3D12_CPU_DESCRIPTOR_HANDLE destHandle = DX12Local::s_BoundResourceStagingDescriptorHeap.GetCPUHandle(index + DX12Local::k_RWBufferDescriptorsOffset);
    DX12Local::s_Device->CopyDescriptorsSimple(1, destHandle, resourceViewData->DescriptorHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

	DX12Local::s_BoundRWBuffers[index] = resourceViewData->ResourceData;
}

void GraphicsBackendDX12::BindTLAS_Internal(const GraphicsBackendTLAS& TLAS, uint32_t index)
{
    assert(index < DX12Local::k_MaxRTResources);

    const DX12Local::ResourceViewData* tlasViewData = static_cast<DX12Local::ResourceViewData*>(TLAS.TLAS);

    const D3D12_CPU_DESCRIPTOR_HANDLE destHandle = DX12Local::s_BoundResourceStagingDescriptorHeap.GetCPUHandle(index + DX12Local::k_RTResourcesDescriptorsOffset);
    DX12Local::s_Device->CopyDescriptorsSimple(1, destHandle, tlasViewData->DescriptorHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
}

void GraphicsBackendDX12::SetBufferData(const GraphicsBackendBuffer& buffer, long offset, long size, const void* data)
{
    const DX12Local::ResourceData* resourceData = reinterpret_cast<DX12Local::ResourceData*>(buffer.Buffer);
    ID3D12Resource* dxBuffer = resourceData->Resource;

    const CD3DX12_RANGE readRange(0, 0);
    const CD3DX12_RANGE writeRange(offset, offset + size);

    UINT8* bufferData;
    ThrowIfFailed(dxBuffer->Map(0, &readRange, reinterpret_cast<void **>(&bufferData)));
    memcpy(bufferData + offset, data, size);
    dxBuffer->Unmap(0, &writeRange);
}

void GraphicsBackendDX12::CopyBufferSubData(const GraphicsBackendBuffer& source, const GraphicsBackendBuffer& destination, int sourceOffset, int destinationOffset, int size)
{
    DX12Local::ResourceData* resources[2];
    resources[0] = reinterpret_cast<DX12Local::ResourceData*>(source.Buffer);
    resources[1] = reinterpret_cast<DX12Local::ResourceData*>(destination.Buffer);

    // Buffers decay to the common state once the command lists that used them finish, and the copy queue waits for those
    // with a fence. So a state left by another queue, such as UNORDERED_ACCESS, is stale and isn't valid in a copy queue barrier.
    // Readback buffers never leave the copy destination state
    for (DX12Local::ResourceData* resource : resources)
    {
        if (!DX12Local::IsReadbackResource(resource->Resource))
            resource->State = D3D12_RESOURCE_STATE_COMMON;
    }

    D3D12_RESOURCE_STATES states[] = {D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST};
    DX12Local::TransitionResources(2, resources, states, DX12Local::s_CopyCommandList->List);

    DX12Local::s_CopyCommandList->List->CopyBufferRegion(resources[1]->Resource, destinationOffset, resources[0]->Resource, sourceOffset, size);

    for (DX12Local::ResourceData* resource : resources)
    {
        if (!DX12Local::IsReadbackResource(resource->Resource))
            resource->State = D3D12_RESOURCE_STATE_COMMON;
    }
}

uint64_t GraphicsBackendDX12::GetMaxConstantBufferSize()
{
    return 0;
}

int GraphicsBackendDX12::GetConstantBufferOffsetAlignment()
{
    return 256;
}

GraphicsBackendGeometry GraphicsBackendDX12::CreateGeometry(const GraphicsBackendBuffer& vertexBuffer, const GraphicsBackendBuffer& indexBuffer, const std::vector<GraphicsBackendVertexAttributeDescriptor>& vertexAttributes, IndicesDataType indicesDataType, const std::string& name)
{
    const DX12Local::ResourceData* vertexResourceData = reinterpret_cast<DX12Local::ResourceData*>(vertexBuffer.Buffer);
    const DX12Local::ResourceData* indexResourceData = reinterpret_cast<DX12Local::ResourceData*>(indexBuffer.Buffer);

    ID3D12Resource* dxVertexBuffer = vertexResourceData->Resource;
    ID3D12Resource* dxIndexBuffer = indexResourceData->Resource;

    D3D12_VERTEX_BUFFER_VIEW* vertexBufferView = new D3D12_VERTEX_BUFFER_VIEW;
    vertexBufferView->BufferLocation = dxVertexBuffer->GetGPUVirtualAddress();
    vertexBufferView->SizeInBytes = vertexBuffer.Size;
    vertexBufferView->StrideInBytes = vertexAttributes[0].Stride;

    D3D12_INDEX_BUFFER_VIEW* indexBufferView = nullptr;
    if (dxIndexBuffer)
    {
        indexBufferView = new D3D12_INDEX_BUFFER_VIEW;
        indexBufferView->BufferLocation = dxIndexBuffer->GetGPUVirtualAddress();
        indexBufferView->SizeInBytes = indexBuffer.Size;
        indexBufferView->Format = DX12Helpers::ToIndicesDataType(indicesDataType);
    }

    DX12Local::GeometryData* geometryData = new DX12Local::GeometryData;
    geometryData->VertexBufferView = vertexBufferView;
    geometryData->IndexBufferView = indexBufferView;

    GraphicsBackendGeometry geometry;
    geometry.Geometry = reinterpret_cast<uint64_t>(geometryData);
    geometry.VertexBuffer = vertexBuffer;
    geometry.IndexBuffer = indexBuffer;
    return geometry;
}

void GraphicsBackendDX12::DeleteGeometry_Internal(const GraphicsBackendGeometry &geometry)
{
    DX12Local::GeometryData* geometryData = reinterpret_cast<DX12Local::GeometryData*>(geometry.Geometry);
    delete geometryData->VertexBufferView;
    delete geometryData->IndexBufferView;
    delete geometryData;
}

void GraphicsBackendDX12::SetViewport(int x, int y, int width, int height, float depthNear, float depthFar)
{
    DX12Local::s_CurrentViewport = CD3DX12_VIEWPORT(x, y, width, height, depthNear, depthFar);
}

void GraphicsBackendDX12::SetScissorRect(int x, int y, int width, int height)
{
    DX12Local::s_CurrentScissorsRect = CD3DX12_RECT(x, y, width, height);
}

GraphicsBackendShaderObject GraphicsBackendDX12::CompileShader(ShaderType shaderType, const std::string& source, const std::string& name)
{
    ID3DBlob* blob;

    bool isVertex = shaderType == ShaderType::VERTEX_SHADER;
    LPCSTR entryPoint = isVertex ? "vertexMain" : "fragmentMain";
    LPCSTR target = isVertex ? "vs_6_0" : "ps_6_0";
    D3DCompile2(source.c_str(), source.size(), name.c_str(), nullptr, nullptr, entryPoint, target, 0, 0, 0, nullptr, 0, &blob, nullptr);

    GraphicsBackendShaderObject shader{};
    shader.ShaderObject = reinterpret_cast<uint64_t>(blob);
    shader.Type = shaderType;
    return shader;
}

GraphicsBackendShaderObject GraphicsBackendDX12::CompileShaderBinary(ShaderType shaderType, const std::vector<uint8_t> &shaderBinary, const std::string &name)
{
    ID3DBlob* blob;

    D3DCreateBlob(shaderBinary.size(), &blob);
    memcpy(blob->GetBufferPointer(), shaderBinary.data(), shaderBinary.size());

    GraphicsBackendShaderObject shader{};
    shader.ShaderObject = reinterpret_cast<uint64_t>(blob);
    shader.Type = shaderType;
    return shader;
}

GraphicsBackendProgram GraphicsBackendDX12::CreateProgram(const GraphicsBackendProgramDescriptor& descriptor)
{
    ID3D12PipelineState* pso = nullptr;
    const std::vector<GraphicsBackendShaderObject>& shaders = *descriptor.Shaders;

    if (descriptor.Type == ProgramType::RENDER)
    {
        const std::vector<GraphicsBackendVertexAttributeDescriptor>& vertexAttributes = *descriptor.VertexAttributes;

        std::vector<D3D12_INPUT_ELEMENT_DESC> dxVertexAttributes;
        for (const GraphicsBackendVertexAttributeDescriptor& attr : vertexAttributes)
        {
            D3D12_INPUT_ELEMENT_DESC desc{};
            desc.SemanticName = DX12Helpers::ToSemanticName(attr.Semantic);
            desc.SemanticIndex = 0;
            desc.Format = DX12Helpers::ToVertexAttributeDataType(attr.DataType, attr.Dimensions, attr.IsNormalized);
            desc.InputSlot = 0;
            desc.AlignedByteOffset = attr.Offset;
            desc.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
            desc.InstanceDataStepRate = 0;

            dxVertexAttributes.push_back(desc);
        }

        ID3DBlob* vertexBlob = reinterpret_cast<ID3DBlob*>(shaders[0].ShaderObject);
        ID3DBlob* fragmentBlob = reinterpret_cast<ID3DBlob*>(shaders[1].ShaderObject);

        D3D12_BLEND_DESC blendDescriptor = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        for (int i = 0; i < 8; ++i)
        {
			const GraphicsBackendColorAttachmentDescriptor& attachmentDescriptor = descriptor.ColorAttachmentDescriptors[i];
            if (attachmentDescriptor.Format != TextureInternalFormat::INVALID)
            {
                blendDescriptor.RenderTarget[i].BlendEnable = attachmentDescriptor.BlendDescriptor.Enabled;
                blendDescriptor.RenderTarget[i].SrcBlend = DX12Helpers::ToBlendFactor(attachmentDescriptor.BlendDescriptor.SourceFactor);
                blendDescriptor.RenderTarget[i].DestBlend = DX12Helpers::ToBlendFactor(attachmentDescriptor.BlendDescriptor.DestinationFactor);
                blendDescriptor.RenderTarget[i].RenderTargetWriteMask = static_cast<UINT8>(attachmentDescriptor.BlendDescriptor.ColorWriteMask);
            }
        }

        D3D12_RASTERIZER_DESC rasterizerDesc = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        rasterizerDesc.CullMode = DX12Helpers::ToCullFace(descriptor.RasterizerDescriptor.Face);
        rasterizerDesc.FrontCounterClockwise = descriptor.RasterizerDescriptor.Orientation == CullFaceOrientation::COUNTER_CLOCKWISE;

        auto GetStencilOpDesc = [](GraphicsBackendStencilOperationDescriptor stencilOpDesc)
            {
                D3D12_DEPTH_STENCILOP_DESC opDesc;
                opDesc.StencilFailOp = DX12Helpers::ToStencilOp(stencilOpDesc.FailOp);
                opDesc.StencilDepthFailOp = DX12Helpers::ToStencilOp(stencilOpDesc.DepthFailOp);
                opDesc.StencilPassOp = DX12Helpers::ToStencilOp(stencilOpDesc.PassOp);
                opDesc.StencilFunc = stencilOpDesc.ComparisonFunction != ComparisonFunction::NONE
                    ? DX12Helpers::ToComparisonFunction(stencilOpDesc.ComparisonFunction)
                    : D3D12_COMPARISON_FUNC_NEVER;
                return opDesc;
            };

        D3D12_DEPTH_STENCIL_DESC depthStencilDesc = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        depthStencilDesc.DepthEnable = descriptor.DepthDescriptor.Enabled;
        depthStencilDesc.DepthWriteMask = descriptor.DepthDescriptor.WriteDepth ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        depthStencilDesc.DepthFunc = DX12Helpers::ToComparisonFunction(descriptor.DepthDescriptor.DepthFunction);
        depthStencilDesc.StencilEnable = descriptor.StencilDescriptor.Enabled;
        depthStencilDesc.StencilReadMask = descriptor.StencilDescriptor.ReadMask;
        depthStencilDesc.StencilWriteMask = descriptor.StencilDescriptor.WriteMask;
        depthStencilDesc.StencilWriteMask = descriptor.StencilDescriptor.WriteMask;
        depthStencilDesc.FrontFace = GetStencilOpDesc(descriptor.StencilDescriptor.FrontFaceOpDescriptor);
        depthStencilDesc.BackFace = GetStencilOpDesc(descriptor.StencilDescriptor.BackFaceOpDescriptor);

        D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
        psoDesc.InputLayout = { dxVertexAttributes.data(), static_cast<UINT>(dxVertexAttributes.size()) };
        psoDesc.pRootSignature = DX12Local::s_RootSignature;
        psoDesc.VS = CD3DX12_SHADER_BYTECODE(vertexBlob);
        psoDesc.RasterizerState = rasterizerDesc;
        psoDesc.BlendState = blendDescriptor;
        psoDesc.DepthStencilState = depthStencilDesc;
        psoDesc.SampleMask = UINT_MAX;
        psoDesc.PrimitiveTopologyType = DX12Helpers::ToPrimitiveTopologyType(descriptor.PrimitiveType);
        psoDesc.DSVFormat = DX12Helpers::ToTextureInternalFormat(descriptor.DepthFormat, true);
        psoDesc.SampleDesc.Count = 1;

		uint32_t renderTargetCount = 0;
        for (int i = 0; i < 8; ++i)
        {
            const GraphicsBackendColorAttachmentDescriptor& attachmentDescriptor = descriptor.ColorAttachmentDescriptors[i];
            if (attachmentDescriptor.Format != TextureInternalFormat::INVALID)
            {
                psoDesc.RTVFormats[i] = DX12Helpers::ToTextureInternalFormat(attachmentDescriptor.Format, attachmentDescriptor.IsLinear);
                ++renderTargetCount;
            }
        }
		psoDesc.NumRenderTargets = renderTargetCount;
        psoDesc.PS = renderTargetCount > 0 ? CD3DX12_SHADER_BYTECODE(fragmentBlob) : CD3DX12_SHADER_BYTECODE(nullptr, 0);

        ThrowIfFailed(DX12Local::s_Device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pso)));
    }
    else
    {
        ID3DBlob* computeBlob = reinterpret_cast<ID3DBlob*>(shaders[0].ShaderObject);

        D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc{};
        psoDesc.pRootSignature = DX12Local::s_RootSignature;
        psoDesc.CS = CD3DX12_SHADER_BYTECODE(computeBlob);

        ThrowIfFailed(DX12Local::s_Device->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&pso)));
    }

    if (descriptor.Name && !descriptor.Name->empty())
        DX12Local::SetObjectName(pso, (*descriptor.Name) + "_PSO");

    return GraphicsBackendBase::CreateProgram(reinterpret_cast<uint64_t>(pso), descriptor);
}

void GraphicsBackendDX12::DeleteShader_Internal(GraphicsBackendShaderObject shader)
{
    ID3DBlob* blob = reinterpret_cast<ID3DBlob*>(shader.ShaderObject);
    blob->Release();
}

void GraphicsBackendDX12::DeleteProgram_Internal(GraphicsBackendProgram program)
{
    ID3D12PipelineState* pso = reinterpret_cast<ID3D12PipelineState*>(program.Program);
    pso->Release();
}

void GraphicsBackendDX12::DeleteBLAS_Internal(GraphicsBackendBLAS& blas)
{
    const DX12Local::ResourceData* blasData = static_cast<DX12Local::ResourceData*>(blas.BLAS);
    blasData->Resource->Release();
    delete blasData;
}

void GraphicsBackendDX12::DeleteTLAS_Internal(GraphicsBackendTLAS& tlas)
{
    const DX12Local::ResourceViewData* tlasViewData = static_cast<DX12Local::ResourceViewData*>(tlas.TLAS);
    const DX12Local::ResourceData* tlasData = static_cast<DX12Local::ResourceData*>(tlasViewData->ResourceData);
    DX12Local::s_AllocatedResourcesIndexPool.ReturnIndex(tlasViewData->DescriptorIndex);
    tlasData->Resource->Release();
    delete tlasData;
	delete tlasViewData;
}

void GraphicsBackendDX12::UseProgram(const GraphicsBackendProgram& program)
{
    ID3D12PipelineState* pso = reinterpret_cast<ID3D12PipelineState*>(program.Program);
    if (program.Type == ProgramType::RENDER)
        DX12Local::s_RenderCommandList->List->SetGraphicsRootSignature(DX12Local::s_RootSignature);
    else
        DX12Local::s_RenderCommandList->List->SetComputeRootSignature(DX12Local::s_RootSignature);
    DX12Local::s_RenderCommandList->List->SetPipelineState(pso);

    GraphicsBackendBase::UseProgram(program);
}

void GraphicsBackendDX12::SetClearColor(float r, float g, float b, float a)
{
    DX12Local::s_ClearColor[0] = r;
    DX12Local::s_ClearColor[1] = g;
    DX12Local::s_ClearColor[2] = b;
    DX12Local::s_ClearColor[3] = a;
}

void GraphicsBackendDX12::SetClearDepth(double depth)
{
    DX12Local::s_ClearDepth = depth;
}

void GraphicsBackendDX12::SetStencilValue(uint8_t value)
{
    DX12Local::s_RenderCommandList->List->OMSetStencilRef(value);
}

void GraphicsBackendDX12::DrawArrays(const GraphicsBackendGeometry& geometry, PrimitiveType primitiveType, int firstIndex, int count)
{
    DrawArraysInstanced(geometry, primitiveType, firstIndex, count, 1);
}

void GraphicsBackendDX12::DrawArraysInstanced(const GraphicsBackendGeometry& geometry, PrimitiveType primitiveType, int firstIndex, int indicesCount, int instanceCount)
{
    ++m_DrawCallCount;

    BindResources(ProgramType::RENDER);

    const DX12Local::GeometryData* geometryData = reinterpret_cast<DX12Local::GeometryData*>(geometry.Geometry);
    DX12Local::ResourceData* vertexBufferData = reinterpret_cast<DX12Local::ResourceData*>(geometry.VertexBuffer.Buffer);

	DX12Local::AddPendingResourceTransition(vertexBufferData, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    DX12Local::FlushPendingResourceTransitions(DX12Local::s_RenderCommandList->List);

    DX12Local::s_RenderCommandList->List->RSSetViewports(1, &DX12Local::s_CurrentViewport);
    DX12Local::s_RenderCommandList->List->RSSetScissorRects(1, &DX12Local::s_CurrentScissorsRect);
    DX12Local::s_RenderCommandList->List->IASetPrimitiveTopology(DX12Helpers::ToPrimitiveTopology(primitiveType));
    DX12Local::s_RenderCommandList->List->IASetVertexBuffers(0, 1, geometryData->VertexBufferView);
    DX12Local::s_RenderCommandList->List->DrawInstanced(indicesCount, instanceCount, firstIndex, 0);
}

void GraphicsBackendDX12::DrawElements(const GraphicsBackendGeometry& geometry, PrimitiveType primitiveType, int elementsCount, IndicesDataType dataType)
{
    DrawElementsInstanced(geometry, primitiveType, elementsCount, dataType, 1);
}

void GraphicsBackendDX12::DrawElementsInstanced(const GraphicsBackendGeometry& geometry, PrimitiveType primitiveType, int elementsCount, IndicesDataType dataType, int instanceCount)
{
    ++m_DrawCallCount;

    BindResources(ProgramType::RENDER);

    const DX12Local::GeometryData* geometryData = reinterpret_cast<DX12Local::GeometryData*>(geometry.Geometry);
    DX12Local::ResourceData* vertexBufferData = reinterpret_cast<DX12Local::ResourceData*>(geometry.VertexBuffer.Buffer);
    DX12Local::ResourceData* indexBufferData = reinterpret_cast<DX12Local::ResourceData*>(geometry.IndexBuffer.Buffer);

	DX12Local::AddPendingResourceTransition(vertexBufferData, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
	DX12Local::AddPendingResourceTransition(indexBufferData, D3D12_RESOURCE_STATE_INDEX_BUFFER);
	DX12Local::FlushPendingResourceTransitions(DX12Local::s_RenderCommandList->List);

    DX12Local::s_RenderCommandList->List->RSSetViewports(1, &DX12Local::s_CurrentViewport);
    DX12Local::s_RenderCommandList->List->RSSetScissorRects(1, &DX12Local::s_CurrentScissorsRect);
    DX12Local::s_RenderCommandList->List->IASetPrimitiveTopology(DX12Helpers::ToPrimitiveTopology(primitiveType));
    DX12Local::s_RenderCommandList->List->IASetVertexBuffers(0, 1, geometryData->VertexBufferView);
    DX12Local::s_RenderCommandList->List->IASetIndexBuffer(geometryData->IndexBufferView);
    DX12Local::s_RenderCommandList->List->DrawIndexedInstanced(elementsCount, instanceCount, 0, 0, 0);
}

void GraphicsBackendDX12::Dispatch(uint32_t x, uint32_t y, uint32_t z)
{
    BindResources(ProgramType::COMPUTE);

    DX12Local::FlushPendingResourceTransitions(DX12Local::s_RenderCommandList->List);

    const ThreadGroupSize& tgSize = m_CurrentProgram.ThreadGroupSize;
    x = (x + tgSize.X - 1) / tgSize.X;
    y = (y + tgSize.Y - 1) / tgSize.Y;
    z = (z + tgSize.Z - 1) / tgSize.Z;
    
    DX12Local::s_RenderCommandList->List->Dispatch(x, y, z);

    int barrierCount = 0;
    CD3DX12_RESOURCE_BARRIER uavBarriers[DX12Local::k_MaxResourcesPerDraw * 2];
    auto FillUAVBarriers = [&barrierCount, &uavBarriers](DX12Local::ResourceData** boundUAVs, uint32_t shaderBindings)
        {
            for (int i = 0; i < DX12Local::k_MaxResourcesPerDraw; ++i)
            {
                const uint32_t bindingBit = 1 << i;
                if ((shaderBindings & bindingBit) != 0 && boundUAVs[i])
	                uavBarriers[barrierCount++] = CD3DX12_RESOURCE_BARRIER::UAV(boundUAVs[i]->Resource);
            }
        };

	FillUAVBarriers(DX12Local::s_BoundRWBuffers, m_CurrentProgram.RWBufferBindings);
	FillUAVBarriers(DX12Local::s_BoundRWTextures, m_CurrentProgram.RWTextureBindings);
	DX12Local::s_RenderCommandList->List->ResourceBarrier(barrierCount, uavBarriers);
}

void GraphicsBackendDX12::CopyTextureToTexture(const GraphicsBackendTexture& source, const GraphicsBackendRenderTargetDescriptor& destinationDescriptor, unsigned int sourceX, unsigned int sourceY, unsigned int destinationX, unsigned int destinationY, unsigned int width, unsigned int height, GPUQueue queue)
{
    DX12Local::ResourceData* resourcesData[2];
    resourcesData[0] = reinterpret_cast<DX12Local::ResourceData*>(source.Texture);
    resourcesData[1] = nullptr;

    if (destinationDescriptor.IsBackbuffer)
    {
        if (IsDepthAttachment(destinationDescriptor.Attachment))
            resourcesData[1] = &DX12Local::GetCurrentDepthBackbuffer();
        else
            resourcesData[1] = &DX12Local::GetCurrentColorBackbuffer();
    }
    else
        resourcesData[1] = reinterpret_cast<DX12Local::ResourceData*>(destinationDescriptor.Texture.Texture);

    D3D12_RESOURCE_STATES states[] = {D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST};
    DX12Local::TransitionResources(2, resourcesData, states, DX12Local::GetCommandList(queue));

    const D3D12_BOX box = CD3DX12_BOX(sourceX, sourceY, sourceX + width, sourceY + height);

    const D3D12_TEXTURE_COPY_LOCATION sourceLocation = CD3DX12_TEXTURE_COPY_LOCATION(resourcesData[0]->Resource);
    const D3D12_TEXTURE_COPY_LOCATION destinationLocation = CD3DX12_TEXTURE_COPY_LOCATION(resourcesData[1]->Resource);

    DX12Local::GetCommandList(queue)->CopyTextureRegion(&destinationLocation, destinationX, destinationY, 0, &sourceLocation, &box);

    D3D12_RESOURCE_STATES statesAfter[] = { D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON };
    DX12Local::TransitionResources(2, resourcesData, states, DX12Local::GetCommandList(queue));
}

bool GraphicsBackendDX12::ReadbackBuffer(const GraphicsBackendBuffer& buffer, uint32_t offset, uint32_t size, void* outData)
{
    if (offset + size > buffer.Size)
    {
        Debug::LogErrorFormat("[GraphicsBackend] ReadbackBuffer range {}-{} is out of the buffer size {}", offset, offset + size, buffer.Size);
        return false;
    }

    // Submit what is recorded on the render queue and wait for both queues. The copy into the buffer is submitted by
    // EndCopyPass. An open copy command list is left alone, so it keeps its place relative to cross-queue fences
    DX12Local::s_RenderCommandList->Execute();
    DX12Local::s_RenderCommandList->Wait();
    DX12Local::s_RenderCommandList->Reset();
    DX12Local::s_CopyCommandList->Wait();

    const DX12Local::ResourceData* resourceData = reinterpret_cast<DX12Local::ResourceData*>(buffer.Buffer);

    const D3D12_RANGE readRange = CD3DX12_RANGE(offset, offset + size);
    uint8_t* mapped = nullptr;
    ThrowIfFailed(resourceData->Resource->Map(0, &readRange, reinterpret_cast<void**>(&mapped)));
    memcpy(outData, mapped + offset, size);

    const D3D12_RANGE emptyRange{0, 0};
    resourceData->Resource->Unmap(0, &emptyRange);
    return true;
}

void GraphicsBackendDX12::PushDebugGroup(const std::string& name, GPUQueue queue)
{
    ID3D12GraphicsCommandList* commandList = DX12Local::GetCommandList(queue);
    PIXBeginEvent(commandList, 0, name.c_str());
    Aftermath::SetEventMarker(commandList, name);
}

void GraphicsBackendDX12::PopDebugGroup(GPUQueue queue)
{
    ID3D12GraphicsCommandList* commandList = DX12Local::GetCommandList(queue);
    PIXEndEvent(commandList);
    Aftermath::SetLastEventMarker(commandList);
}

GraphicsBackendProfilerMarker GraphicsBackendDX12::PushProfilerMarker(GPUQueue queue)
{
    auto FillMarkerInfo = [](GraphicsBackendProfilerMarker::MarkerInfo& info, DX12Local::TimestampCollector& collector, ID3D12GraphicsCommandList* commandList)
    {
        info.StartMarker = collector.GetNextTimestampIndex();
        info.EndMarker = collector.GetNextTimestampIndex();

        collector.QueryTimestamp(commandList, info.StartMarker);
    };

    GraphicsBackendProfilerMarker marker{};
    marker.Frame = GetFrameNumber();
    marker.Queue = queue;

    if (queue == GPUQueue::RENDER)
		FillMarkerInfo(marker.Info, DX12Local::s_RenderTimestampCollector, DX12Local::s_RenderCommandList->List);
    else if (queue == GPUQueue::COPY)
    {
        if (m_CopyTimestampSupported)
            FillMarkerInfo(marker.Info, DX12Local::s_CopyTimestampCollector, DX12Local::s_CopyCommandList->List);
    }

    return marker;
}

void GraphicsBackendDX12::PopProfilerMarker(GraphicsBackendProfilerMarker& marker)
{
    auto PopMarker = [](GraphicsBackendProfilerMarker::MarkerInfo& info, DX12Local::TimestampCollector& collector, ID3D12GraphicsCommandList* commandList)
    {
        collector.QueryTimestamp(commandList, info.EndMarker);
        collector.ResolveTimestamps(commandList, info.StartMarker, 2);
    };

    if (marker.Queue == GPUQueue::RENDER)
		PopMarker(marker.Info, DX12Local::s_RenderTimestampCollector, DX12Local::s_RenderCommandList->List);
    else if (marker.Queue == GPUQueue::COPY)
    {
        if (m_CopyTimestampSupported)
            PopMarker(marker.Info, DX12Local::s_CopyTimestampCollector, DX12Local::s_CopyCommandList->List);
    }
}

bool GraphicsBackendDX12::ResolveProfilerMarker(const GraphicsBackendProfilerMarker& marker, ProfilerMarkerResolveResult& outResult)
{
    static uint64_t renderQueueFrequency = 0;
    if (renderQueueFrequency == 0)
        ThrowIfFailed(DX12Local::s_RenderQueue->GetTimestampFrequency(&renderQueueFrequency));

    if (DX12Local::s_TimestampFence->GetCompletedValue() < marker.Frame)
        return false;

    auto ToCPUTimestamp = [](uint64_t gpuTimestamp)
    {
        return (static_cast<double>(gpuTimestamp - DX12Local::s_GpuStartTimestamp) / renderQueueFrequency) * 1000000 + DX12Local::s_CpuStartTimestamp;
    };

    auto FillResults = [&ToCPUTimestamp, &marker, &outResult](DX12Local::TimestampCollector& collector)
    {
        const bool isActive = marker.Info.StartMarker != marker.Info.EndMarker;
        outResult.IsActive = isActive;

        if (isActive)
        {
            uint64_t timestamps[2];
            collector.ReadbackTimestamps(marker.Info.StartMarker, 2, &timestamps[0]);

            outResult.StartTimestamp = ToCPUTimestamp(timestamps[0]);
            outResult.EndTimestamp = ToCPUTimestamp(timestamps[1]);
        }
    };

    if (marker.Queue == GPUQueue::RENDER)
		FillResults(DX12Local::s_RenderTimestampCollector);
    else if (marker.Queue == GPUQueue::COPY)
    {
        if (m_CopyTimestampSupported)
            FillResults(DX12Local::s_CopyTimestampCollector);
    }

    return true;
}

void GraphicsBackendDX12::BeginRenderPass(const std::string& name)
{
    PushDebugGroup(name, GPUQueue::RENDER);

    static std::vector<bool> colorTargetNeedsClear;
    static std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> colorTargetHandles;
    static std::vector<DX12Local::ResourceData*> resourcesForTransition;
    static std::vector<D3D12_RESOURCE_STATES> resourceAfterStates;

    bool hasDepthTarget = false;
    bool depthTargetNeedsClear = false;
    D3D12_CPU_DESCRIPTOR_HANDLE depthTargetHandle;

    colorTargetNeedsClear.clear();
    colorTargetHandles.clear();
    resourcesForTransition.clear();
    resourceAfterStates.clear();

    for (int i = 0; i < static_cast<int>(FramebufferAttachment::MAX); ++i)
    {
        const DX12Local::RenderTargetState& state = DX12Local::s_RenderTargetStates[i];
        if (!state.IsEnabled)
            continue;

        const FramebufferAttachment attachment = static_cast<FramebufferAttachment>(i);

        D3D12_RESOURCE_STATES resourceState;
        if (IsDepthAttachment(attachment))
        {
            hasDepthTarget = true;
            depthTargetHandle = state.DescriptorHandle;
            depthTargetNeedsClear = state.NeedClear;
            resourceState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        }
        else
        {
            colorTargetHandles.push_back(state.DescriptorHandle);
            colorTargetNeedsClear.push_back(state.NeedClear);
            resourceState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        }

        if (state.ResourceData && state.ResourceData->State != resourceState)
        {
            resourcesForTransition.push_back(state.ResourceData);
            resourceAfterStates.push_back(resourceState);
        }
    }

	SetResourceDescriptorHeaps();

    if (!resourcesForTransition.empty())
        DX12Local::TransitionResources(resourcesForTransition.size(), resourcesForTransition.data(), resourceAfterStates.data(), DX12Local::s_RenderCommandList->List);

    DX12Local::s_RenderCommandList->List->OMSetRenderTargets(colorTargetHandles.size(), colorTargetHandles.empty() ? nullptr : colorTargetHandles.data(), false, hasDepthTarget ? &depthTargetHandle : nullptr);

    for (int i = 0; i < colorTargetHandles.size(); ++i)
    {
        if (colorTargetNeedsClear[i])
            DX12Local::s_RenderCommandList->List->ClearRenderTargetView(colorTargetHandles[i], DX12Local::s_ClearColor, 0, nullptr);
    }

    if (hasDepthTarget && depthTargetNeedsClear)
        DX12Local::s_RenderCommandList->List->ClearDepthStencilView(depthTargetHandle, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, DX12Local::s_ClearDepth, 0, 0, nullptr);
}

void GraphicsBackendDX12::EndRenderPass()
{
    GraphicsBackendBase::EndRenderPass();

    DX12Local::ResetRenderTargetStates();
    PopDebugGroup(GPUQueue::RENDER);

    DX12Local::s_RenderCommandList->Execute();
    DX12Local::s_RenderCommandList->Reset();
}

void GraphicsBackendDX12::BeginCopyPass(const std::string& name)
{
    PushDebugGroup(name, GPUQueue::COPY);
}

void GraphicsBackendDX12::EndCopyPass()
{
    PopDebugGroup(GPUQueue::COPY);

    DX12Local::s_CopyCommandList->Execute();
    DX12Local::s_CopyCommandList->Reset();
}

void GraphicsBackendDX12::BeginComputePass(const std::string& name)
{
    PushDebugGroup(name, GPUQueue::RENDER);

	SetResourceDescriptorHeaps();
}

void GraphicsBackendDX12::EndComputePass()
{
    PopDebugGroup(GPUQueue::RENDER);

    DX12Local::s_RenderCommandList->Execute();
    DX12Local::s_RenderCommandList->Reset();

    for (int i = 0; i < DX12Local::k_MaxResourcesPerDraw; ++i)
    {
        DX12Local::s_BoundRWTextures[i] = nullptr;
		DX12Local::s_BoundRWBuffers[i] = nullptr;
    }
}

GraphicsBackendFence GraphicsBackendDX12::CreateFence(FenceType fenceType, const std::string& name)
{
    ID3D12Fence* dxFence;
    DX12Local::s_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&dxFence));

    DX12Local::SetObjectName(dxFence, name);

    GraphicsBackendFence fence;
    fence.Fence = reinterpret_cast<uint64_t>(dxFence);
    fence.Type = fenceType;
    return fence;
}

void GraphicsBackendDX12::DeleteFence(const GraphicsBackendFence& fence)
{
    ID3D12Fence* dxFence = reinterpret_cast<ID3D12Fence*>(fence.Fence);
    dxFence->Release();
}

void GraphicsBackendDX12::SignalFence(const GraphicsBackendFence& fence)
{
    ID3D12Fence* dxFence = reinterpret_cast<ID3D12Fence*>(fence.Fence);
    
    switch (fence.Type)
    {
        case FenceType::RENDER_TO_COPY:
            DX12Local::s_RenderQueue->Signal(dxFence, GetFrameNumber());
            break;
        case FenceType::COPY_TO_RENDER:
            DX12Local::s_CopyQueue->Signal(dxFence, GetFrameNumber());
            break;
    }
}

void GraphicsBackendDX12::WaitForFence(const GraphicsBackendFence& fence)
{
    ID3D12Fence* dxFence = reinterpret_cast<ID3D12Fence*>(fence.Fence);
    
    switch (fence.Type)
    {
        case FenceType::RENDER_TO_COPY:
            DX12Local::s_CopyQueue->Wait(dxFence, GetFrameNumber());
            break;
        case FenceType::COPY_TO_RENDER:
            DX12Local::s_RenderQueue->Wait(dxFence, GetFrameNumber());
            break;
    }
}

void GraphicsBackendDX12::Flush()
{
}

void GraphicsBackendDX12::Present()
{
    DX12Local::TransitionResource(&DX12Local::GetCurrentColorBackbuffer(), D3D12_RESOURCE_STATE_PRESENT, DX12Local::s_RenderCommandList->List);
    DX12Local::s_RenderCommandList->Execute();
    DX12Local::s_RenderCommandList->Reset();

    DX12Local::s_SwapChain->Present(1, 0);
    DX12Local::PrintInfoQueueMessages();

    const uint64_t fenceValue = DX12Local::s_FenceValue++;
    ThrowIfFailed(DX12Local::s_RenderQueue->Signal(DX12Local::s_RenderQueueFence, fenceValue));
    ThrowIfFailed(DX12Local::s_CopyQueue->Signal(DX12Local::s_CopyQueueFence, fenceValue));

    ThrowIfFailed(DX12Local::s_RenderQueue->Signal(DX12Local::s_TimestampFence, GetFrameNumber()));
}

void GraphicsBackendDX12::TransitionRenderTarget(const GraphicsBackendRenderTargetDescriptor &descriptor, ResourceState state, GPUQueue queue)
{
    DX12Local::ResourceData* resourceData = nullptr;
    if (descriptor.IsBackbuffer)
    {
        if (IsDepthAttachment(descriptor.Attachment))
            resourceData = &DX12Local::GetCurrentDepthBackbuffer();
        else
            resourceData = &DX12Local::GetCurrentColorBackbuffer();
    }
    else
        resourceData = reinterpret_cast<DX12Local::ResourceData*>(descriptor.Texture.Texture);

    DX12Local::TransitionResource(resourceData, DX12Helpers::ToResourceState(state), DX12Local::GetCommandList(queue));
}

void GraphicsBackendDX12::TransitionTexture(const GraphicsBackendTexture& texture, ResourceState state, GPUQueue queue)
{
    DX12Local::ResourceData* resourceData = reinterpret_cast<DX12Local::ResourceData*>(texture.Texture);
    DX12Local::TransitionResource(resourceData, DX12Helpers::ToResourceState(state), DX12Local::GetCommandList(queue));
}

void GraphicsBackendDX12::TransitionBuffer(const GraphicsBackendBuffer& buffer, ResourceState state, GPUQueue queue)
{
    DX12Local::ResourceData* resourceData = reinterpret_cast<DX12Local::ResourceData*>(buffer.Buffer);
    DX12Local::TransitionResource(resourceData, DX12Helpers::ToResourceState(state), DX12Local::GetCommandList(queue));
}

bool GraphicsBackendDX12::RequireVertexAttributesForPSO() const
{
    return true;
}

bool GraphicsBackendDX12::RequirePrimitiveTypeForPSO() const
{
    return true;
}

bool GraphicsBackendDX12::RequireRTFormatsForPSO() const
{
    return true;
}

bool GraphicsBackendDX12::RequireStencilStateForPSO() const
{
    return true;
}

bool GraphicsBackendDX12::RequireDepthStateForPSO() const
{
    return true;
}

bool GraphicsBackendDX12::RequireRasterizerStateForPSO() const
{
    return true;
}

bool GraphicsBackendDX12::RequireBlendStateForPSO() const
{
    return true;
}

bool GraphicsBackendDX12::SupportsPixCapture() const
{
    return PixCapture::IsLoaded();
}

void GraphicsBackendDX12::CapturePixFrame()
{
    PixCapture::CaptureNextFrame();
}

bool GraphicsBackendDX12::PollFinishedPixCapture(std::filesystem::path& outPath)
{
    return PixCapture::PollFinishedCapture(outPath);
}

void GraphicsBackendDX12::OpenPixCapture(const std::filesystem::path& path)
{
    PixCapture::OpenCapture(path);
}

bool GraphicsBackendDX12::SupportsRaytracing() const
{
    return m_RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED;
}

GraphicsBackendBLAS GraphicsBackendDX12::CreateBLAS(const GraphicsBackendBLASDescriptor& descriptor, const std::string& name)
{
    const DX12Local::GeometryData* geometryData = reinterpret_cast<DX12Local::GeometryData*>(descriptor.Geometry.Geometry);

    D3D12_RAYTRACING_GEOMETRY_DESC geomDesc{};
    geomDesc.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    geomDesc.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    geomDesc.Triangles.VertexBuffer.StartAddress = geometryData->VertexBufferView->BufferLocation;
    geomDesc.Triangles.VertexBuffer.StrideInBytes = geometryData->VertexBufferView->StrideInBytes;
    geomDesc.Triangles.VertexFormat = DX12Helpers::ToVertexAttributeDataType(descriptor.VertexAttributeDescriptor.DataType, descriptor.VertexAttributeDescriptor.Dimensions, descriptor.VertexAttributeDescriptor.IsNormalized);
    geomDesc.Triangles.VertexCount = descriptor.VertexCount;
    geomDesc.Triangles.IndexBuffer = geometryData->IndexBufferView->BufferLocation;
    geomDesc.Triangles.IndexFormat = DX12Helpers::ToIndicesDataType(descriptor.IndicesDataType);
    geomDesc.Triangles.IndexCount = descriptor.IndexCount;

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS blasInputs{};
    blasInputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    blasInputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    blasInputs.NumDescs = 1;
    blasInputs.pGeometryDescs = &geomDesc;

    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO blasInfo{};
    DX12Local::s_Device->GetRaytracingAccelerationStructurePrebuildInfo(&blasInputs, &blasInfo);

	DX12Local::ResourceData* scratchBufferData = GetRTScratchBuffer(blasInfo.ScratchDataSizeInBytes);

    GraphicsBackendBufferDescriptor bufferDesc{};
    bufferDesc.AllowGPUWrites = true;
    bufferDesc.Size = blasInfo.ResultDataMaxSizeInBytes;
    DX12Local::ResourceData* resultBufferData = CreateBufferInternal(bufferDesc, ResourceState::RAYTRACING_ACCELERATION_STRUCTURE, name + "_BLAS", nullptr);

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC blasDesc{};
    blasDesc.Inputs = blasInputs;
    blasDesc.ScratchAccelerationStructureData = scratchBufferData->Resource->GetGPUVirtualAddress();
    blasDesc.DestAccelerationStructureData = resultBufferData->Resource->GetGPUVirtualAddress();

    DX12Local::s_RenderCommandList->List->BuildRaytracingAccelerationStructure(&blasDesc, 0, nullptr);

    const D3D12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::UAV(resultBufferData->Resource);
    DX12Local::s_RenderCommandList->List->ResourceBarrier(1, &barrier);

    GraphicsBackendBLAS blas{};
    blas.BLAS = resultBufferData;
    return blas;
}

GraphicsBackendTLAS GraphicsBackendDX12::CreateTLAS(const std::vector<GraphicsBackendRaytracingInstanceDescriptor>& instanceDescriptors, const std::string& name)
{
    std::vector<D3D12_RAYTRACING_INSTANCE_DESC> dxDescriptors;
    dxDescriptors.reserve(instanceDescriptors.size());

    for (int i = 0; i < instanceDescriptors.size(); ++i)
    {
        const GraphicsBackendRaytracingInstanceDescriptor& desc = instanceDescriptors[i];
        const DX12Local::ResourceData* blasData = static_cast<DX12Local::ResourceData*>(desc.BLAS.BLAS);

        D3D12_RAYTRACING_INSTANCE_DESC instanceDesc{};
        instanceDesc.Transform[0][0] = desc.Transform.m00;
        instanceDesc.Transform[0][1] = desc.Transform.m10;
        instanceDesc.Transform[0][2] = desc.Transform.m20;
        instanceDesc.Transform[0][3] = desc.Transform.m30;
        instanceDesc.Transform[1][0] = desc.Transform.m01;
        instanceDesc.Transform[1][1] = desc.Transform.m11;
        instanceDesc.Transform[1][2] = desc.Transform.m21;
        instanceDesc.Transform[1][3] = desc.Transform.m31;
        instanceDesc.Transform[2][0] = desc.Transform.m02;
        instanceDesc.Transform[2][1] = desc.Transform.m12;
        instanceDesc.Transform[2][2] = desc.Transform.m22;
        instanceDesc.Transform[2][3] = desc.Transform.m32;

        instanceDesc.InstanceID = i;
        // Shadow rays only trace against the last bit. Keep in sync with RT_INSTANCE_MASK_SHADOW_CASTER in raytracing_common.h
        constexpr UINT shadowCasterMask = 0x80;
        instanceDesc.InstanceMask = desc.CastShadows ? 0xFF : 0xFF & ~shadowCasterMask;
        instanceDesc.InstanceContributionToHitGroupIndex = 0;
        instanceDesc.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_OPAQUE;
        instanceDesc.AccelerationStructure = blasData->Resource->GetGPUVirtualAddress();

        dxDescriptors.push_back(instanceDesc);
    }

	const uint32_t instanceBufferSize = sizeof(D3D12_RAYTRACING_INSTANCE_DESC) * dxDescriptors.size();
	DX12Local::ResourceData* instanceBufferData = GetRTInstancesBuffer(instanceBufferSize);

	DX12Local::UploadBufferData(instanceBufferData, instanceBufferSize, dxDescriptors.data(), IsMainThread());
    DX12Local::TransitionResource(instanceBufferData, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, DX12Local::s_RenderCommandList->List);

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tlasInputs{};
    tlasInputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    tlasInputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    tlasInputs.NumDescs = dxDescriptors.size();
    tlasInputs.InstanceDescs = instanceBufferData->Resource->GetGPUVirtualAddress();

    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tlasInfo{};
    DX12Local::s_Device->GetRaytracingAccelerationStructurePrebuildInfo(&tlasInputs, &tlasInfo);

	DX12Local::ResourceData* scratchBufferData = GetRTScratchBuffer(tlasInfo.ScratchDataSizeInBytes);

    GraphicsBackendBufferDescriptor bufferDesc{};
    bufferDesc.AllowGPUWrites = true;
    bufferDesc.Size = tlasInfo.ResultDataMaxSizeInBytes;
    DX12Local::ResourceData* resultBufferData = CreateBufferInternal(bufferDesc, ResourceState::RAYTRACING_ACCELERATION_STRUCTURE, name + "_TLAS", nullptr);

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC tlasDesc{};
    tlasDesc.Inputs = tlasInputs;
    tlasDesc.ScratchAccelerationStructureData = scratchBufferData->Resource->GetGPUVirtualAddress();
    tlasDesc.DestAccelerationStructureData = resultBufferData->Resource->GetGPUVirtualAddress();

    DX12Local::s_RenderCommandList->List->BuildRaytracingAccelerationStructure(&tlasDesc, 0, nullptr);

    const D3D12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::UAV(resultBufferData->Resource);
    DX12Local::s_RenderCommandList->List->ResourceBarrier(1, &barrier);

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.RaytracingAccelerationStructure.Location = resultBufferData->Resource->GetGPUVirtualAddress();

	DX12Local::ResourceViewData* tlasViewData = new DX12Local::ResourceViewData();
	tlasViewData->ResourceData = resultBufferData;
	tlasViewData->DescriptorIndex = DX12Local::s_AllocatedResourcesIndexPool.GetFreeIndex();
    tlasViewData->DescriptorHandle = DX12Local::s_AllocatedResourcesDescriptorHeap.GetCPUHandle(tlasViewData->DescriptorIndex);
    DX12Local::s_Device->CreateShaderResourceView(nullptr, &srvDesc, tlasViewData->DescriptorHandle);

    GraphicsBackendTLAS tlas{};
    tlas.TLAS = tlasViewData;
    return tlas;
}

void GraphicsBackendDX12::BindResources(ProgramType programType)
{
    if (IsBoundResourcesDirty())
    {
        GraphicsBackendBase::BindResources();

        DX12Local::s_BoundResourceDescriptorHeap.CopyDescriptors(DX12Local::s_BoundResourceStagingDescriptorHeap, 0, 0, DX12Local::k_ResourceDescriptorHeapAdvance);
        DX12Local::s_BoundSamplerDescriptorHeap.CopyDescriptors(DX12Local::s_BoundSamplerStagingDescriptorHeap, 0, 0, DX12Local::k_SamplerDescriptorHeapAdvance);

        if (programType == ProgramType::RENDER)
        {
            DX12Local::s_RenderCommandList->List->SetGraphicsRootDescriptorTable(0, DX12Local::s_BoundResourceDescriptorHeap.GetGPUHandle(0));
            DX12Local::s_RenderCommandList->List->SetGraphicsRootDescriptorTable(1, DX12Local::s_BoundSamplerDescriptorHeap.GetGPUHandle(0));
			DX12Local::s_RenderCommandList->List->SetGraphicsRootDescriptorTable(2, DX12Local::s_BoundResourceDescriptorHeap.GetBindlessGPUHandle(0));
        }
        else
        {
            DX12Local::s_RenderCommandList->List->SetComputeRootDescriptorTable(0, DX12Local::s_BoundResourceDescriptorHeap.GetGPUHandle(0));
            DX12Local::s_RenderCommandList->List->SetComputeRootDescriptorTable(1, DX12Local::s_BoundSamplerDescriptorHeap.GetGPUHandle(0));
			DX12Local::s_RenderCommandList->List->SetComputeRootDescriptorTable(2, DX12Local::s_BoundResourceDescriptorHeap.GetBindlessGPUHandle(0));
        }

        DX12Local::s_BoundResourceDescriptorHeap.AdvanceIndex(DX12Local::k_ResourceDescriptorHeapAdvance);
        DX12Local::s_BoundSamplerDescriptorHeap.AdvanceIndex(DX12Local::k_SamplerDescriptorHeapAdvance);
    }
}

DX12Local::ResourceData* GraphicsBackendDX12::CreateBufferInternal(const GraphicsBackendBufferDescriptor& descriptor, ResourceState state, const std::string& name, const void* data) const
{
    ID3D12Resource* dxBuffer;

    assert(!(descriptor.AllowCPUReads && (descriptor.AllowCPUWrites || descriptor.AllowGPUWrites || data)));

    D3D12_HEAP_TYPE heapType = D3D12_HEAP_TYPE_DEFAULT;
    if (descriptor.AllowCPUReads)
        heapType = D3D12_HEAP_TYPE_READBACK;
    else if (descriptor.AllowCPUWrites)
        heapType = D3D12_HEAP_TYPE_UPLOAD;

    // Readback heap resources must start in, and never leave, the copy destination state
    const D3D12_RESOURCE_STATES dxState = descriptor.AllowCPUReads ? D3D12_RESOURCE_STATE_COPY_DEST : DX12Helpers::ToResourceState(state);
    const CD3DX12_HEAP_PROPERTIES heapProps(heapType);

    D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE;
    if (descriptor.AllowGPUWrites)
        flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    const D3D12_RESOURCE_DESC resourceDesc = CD3DX12_RESOURCE_DESC::Buffer(descriptor.Size, flags);
    ThrowIfFailed(DX12Local::s_Device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &resourceDesc, dxState, nullptr, IID_PPV_ARGS(&dxBuffer)));

    DX12Local::SetResourceName(dxBuffer, name);

    DX12Local::ResourceData* resourceData = new DX12Local::ResourceData();
    resourceData->Resource = dxBuffer;
    resourceData->State = dxState;

    if (data)
    {
        if (descriptor.AllowCPUWrites)
        {
            const CD3DX12_RANGE readRange(0, 0);

            UINT8* bufferData;
            ThrowIfFailed(dxBuffer->Map(0, &readRange, reinterpret_cast<void**>(&bufferData)));
            memcpy(bufferData, data, descriptor.Size);
            dxBuffer->Unmap(0, nullptr);
        }
        else
	        DX12Local::UploadBufferData(resourceData, descriptor.Size, data, IsMainThread());
    }

    return resourceData;
}

DX12Local::ResourceData* GraphicsBackendDX12::GetRTScratchBuffer(uint32_t requiredSize)
{
    if (m_RaytracingScratchBuffer.Buffer == 0 || m_RaytracingScratchBuffer.Size < requiredSize)
    {
        if (m_RaytracingScratchBuffer.Buffer != 0)
            DeleteBuffer(m_RaytracingScratchBuffer);

        GraphicsBackendBufferDescriptor bufferDesc{};
		bufferDesc.AllowGPUWrites = true;
        bufferDesc.Size = requiredSize;
        m_RaytracingScratchBuffer = CreateBuffer(bufferDesc, "RT_Scratch", nullptr);
    }

    return reinterpret_cast<DX12Local::ResourceData*>(m_RaytracingScratchBuffer.Buffer);
}

DX12Local::ResourceData* GraphicsBackendDX12::GetRTInstancesBuffer(uint32_t requiredSize)
{
    if (m_RaytracingInstancesBuffer.Buffer == 0 || m_RaytracingInstancesBuffer.Size < requiredSize)
    {
        if (m_RaytracingInstancesBuffer.Buffer != 0)
            DeleteBuffer(m_RaytracingInstancesBuffer);

        GraphicsBackendBufferDescriptor bufferDesc{};
        bufferDesc.Size = requiredSize;
        m_RaytracingInstancesBuffer = CreateBuffer(bufferDesc, "RT_Instances", nullptr);
    }

    return reinterpret_cast<DX12Local::ResourceData*>(m_RaytracingInstancesBuffer.Buffer);
}

void GraphicsBackendDX12::SetResourceDescriptorHeaps()
{
    ID3D12DescriptorHeap* heaps[] = { DX12Local::s_BoundResourceDescriptorHeap.Heap, DX12Local::s_BoundSamplerDescriptorHeap.Heap };
    DX12Local::s_RenderCommandList->List->SetDescriptorHeaps(2, heaps);
}

#undef ThrowIfFailed

#endif // RENDER_BACKEND_DX12