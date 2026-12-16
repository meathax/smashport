#include "dxr_lighting.hpp"
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <vector>
#include <cmath>
#include "dxr_shader.hpp"

namespace stv::host {
using Microsoft::WRL::ComPtr;
namespace {
// The Windows SDK and MinGW headers provide different UUID declarations.
constexpr GUID fence11_id{0xaffde9d1, 0x1df7, 0x4bb7, {0x8a, 0x34, 0x0f, 0x46, 0x25, 0x1d, 0xab, 0x80}};
constexpr GUID context4_id{0x917600da, 0xf58c, 0x4c33, {0x98, 0xd8, 0x3e, 0x15, 0xb3, 0x90, 0xfa, 0x24}};
constexpr GUID device5_id{0x8ffde202, 0xa0e7, 0x45df, {0x9e, 0x01, 0xe8, 0x37, 0x80, 0x1b, 0x5e, 0xa0}};
void require(HRESULT hr, const char *operation) {
    if (FAILED(hr))
        throw std::runtime_error(std::string(operation) + " (" + std::to_string(static_cast<unsigned>(hr)) +
                                 ")");
}
struct Float4 {
    float x, y, z, w;
};
// Must match cbuffer Scene in dxr_lighting.hlsl.
struct Constants {
    Float4 extent, floor, ambient, world, tone;
    Float4 previousFloor, previousAmbient, previousTone;
    Float4 fog; // on, column height, samples, light-map x origin
    Float4 temporal; // history weight
    // Tone match (room_exposure): floor/wall/margin scale and colour balance.
    Float4 exposure, balance, previousExposure, previousBalance;
    GpuLight lights[RoomLightRig::MaxLights];
};
// One front/cross pair per retail object, plus walls and the active set's
// floor fixtures. This covers the original 420-object pool without an
// enhancement-only sprite cap.
constexpr UINT capacity = 1024;
constexpr UINT actorCapacity = 420;
constexpr UINT coverageBytes = 512 * (32 + 256 + 256) * 4;
constexpr UINT constantBytes = (sizeof(Constants) + 255) & ~255u;
struct Handle {
    HANDLE value{};
    ~Handle() {
        if (value)
            CloseHandle(value);
    }
};
} // namespace
struct DxrLighting::Impl {
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12GraphicsCommandList4> list;
    ComPtr<ID3D12Fence> produced, consumed;
    ComPtr<ID3D11Fence> produced11, consumed11;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D12Resource> vertices, quadVertices, blas, quadBlas, tlas, scratch, image;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    struct Slot {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12Resource> instances, constants, coverage, actors;
        void *instancesPtr{}, *constantsPtr{}, *coveragePtr{}, *actorsPtr{};
        UINT64 serial{};
    };
    std::array<Slot, 3> slots{};
    UINT64 submitted{}, released{}, awaited{};
    bool simultaneous{};
    LightingFrame lastFrame;
    std::array<float, 11> lastHistoryKey{};
    uint64_t lastFrameNumber{};
    bool historyKeyValid{};
    D3D12_RAYTRACING_GEOMETRY_DESC geometry{}, quadGeometry{};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS bottom{}, quadBottom{}, top{};
    // Development GPU timer (STV_PASS_TIMING): trace milliseconds per slot,
    // read back when the slot is reused (its fence has then completed).
    bool staticReady{};   // wall and billboard BLASes built (warmUp)
    bool timing = GetEnvironmentVariableW(L"STV_PASS_TIMING", nullptr, 0) > 0;
    ComPtr<ID3D12QueryHeap> timers;
    ComPtr<ID3D12Resource> timerReadback;
    UINT64 timerFrequency{};
    std::array<bool, 3> timed{};
    double traceSum{}, traceMax{}, traceLast{};
    uint64_t traceCount{};
    struct Placed { float foot; bool bossPart; unsigned tag; };
    std::vector<Placed> placed;

    ComPtr<ID3D12Resource> buffer(UINT64 bytes, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES props{};
        props.Type = type;
        props.CreationNodeMask = props.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = bytes;
        desc.Height = 1;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (type == D3D12_HEAP_TYPE_DEFAULT)
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> resource;
        require(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                                IID_PPV_ARGS(&resource)),
                "DXR buffer");
        return resource;
    }
    void init(ID3D11Device *owner, ID3D11DeviceContext *ctx) {
        ComPtr<IDXGIDevice> dx;
        require(owner->QueryInterface(IID_PPV_ARGS(&dx)), "DXGI owner");
        ComPtr<IDXGIAdapter> adapter;
        require(dx->GetAdapter(&adapter), "DXGI adapter");
        ComPtr<IDXGIAdapter1> adapter1;
        require(adapter.As(&adapter1), "DXGI adapter flags");
        DXGI_ADAPTER_DESC1 adapterDesc{};
        require(adapter1->GetDesc1(&adapterDesc), "DXGI adapter info");
        if (adapterDesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            throw std::runtime_error("Hardware adapter required");
        require(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)),
                "D3D12 hardware device");
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        require(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options)),
                "DXR tier");
        if (options.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
            throw std::runtime_error("DXR 1.1 required");
        ComPtr<ID3D11Device5> device11;
        require(owner->QueryInterface(device5_id, reinterpret_cast<void **>(device11.GetAddressOf())),
                "D3D11 shared fences");
        require(ctx->QueryInterface(context4_id, reinterpret_cast<void **>(context.GetAddressOf())),
                "D3D11 fence context");
        D3D12_COMMAND_QUEUE_DESC q{};
        q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        // The compositor waits on this trace every arcade frame: ask the GPU
        // scheduler to run it ahead of other work (falls back to normal).
        q.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
        if (FAILED(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)))) {
            q.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
            require(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)), "DXR queue");
        }
        auto fence = [&](ComPtr<ID3D12Fence> &f, ComPtr<ID3D11Fence> &peer) {
            require(device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&f)), "DXR fence");
            Handle handle;
            require(device->CreateSharedHandle(f.Get(), nullptr, GENERIC_ALL, nullptr, &handle.value),
                    "share fence");
            require(device11->OpenSharedFence(handle.value, fence11_id,
                                              reinterpret_cast<void **>(peer.GetAddressOf())), "open fence");
        };
        fence(produced, produced11);
        fence(consumed, consumed11);
        D3D12_RANGE emptyRead{};
        for (auto &slot : slots) {
            require(device->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&slot.allocator)), "DXR allocator");
            slot.instances = buffer(capacity * sizeof(D3D12_RAYTRACING_INSTANCE_DESC), D3D12_HEAP_TYPE_UPLOAD,
                                    D3D12_RESOURCE_STATE_GENERIC_READ);
            slot.constants = buffer(constantBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            slot.coverage = buffer(coverageBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            slot.actors = buffer(actorCapacity * 48, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            require(slot.instances->Map(0, &emptyRead, &slot.instancesPtr), "map DXR instances");
            require(slot.constants->Map(0, &emptyRead, &slot.constantsPtr), "map DXR scene");
            require(slot.coverage->Map(0, &emptyRead, &slot.coveragePtr), "map DXR coverage");
            require(slot.actors->Map(0, &emptyRead, &slot.actorsPtr), "map DXR actors");
        }
        require(device->CreateCommandList(0, q.Type, slots[0].allocator.Get(), nullptr, IID_PPV_ARGS(&list)),
                "DXR command list");
        require(list->Close(), "close initial list");
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[5]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; // t0 TLAS
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = {1, &range};
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; // b0 scene and lights
        params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; // t1 sprite coverage bits
        params[3].Descriptor = {1, 0};
        params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; // t2 actor billboards
        params[4].Descriptor = {2, 0};
        D3D12_ROOT_SIGNATURE_DESC sig{};
        sig.NumParameters = 5;
        sig.pParameters = params;
        ComPtr<ID3DBlob> binary;
        require(D3D12SerializeRootSignature(&sig, D3D_ROOT_SIGNATURE_VERSION_1, &binary, nullptr),
                "DXR root layout");
        require(device->CreateRootSignature(0, binary->GetBufferPointer(), binary->GetBufferSize(),
                                            IID_PPV_ARGS(&root)),
                "DXR root signature");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = root.Get();
        pso.CS = {stv_dxr_shader, sizeof(stv_dxr_shader)};
        require(device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&pipeline)),
                "DXR inline lighting shader");
        D3D11_TEXTURE2D_DESC tex{};
        tex.Width = 2048;
        tex.Height = 1024;
        tex.ArraySize = tex.MipLevels = 1;
        // HDR irradiance (2x ground + native sprites + full-res volumetrics).
        tex.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        tex.SampleDesc.Count = 1;
        tex.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET;
        tex.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED;
        ComPtr<ID3D11Texture2D> texture;
        require(owner->CreateTexture2D(&tex, nullptr, &texture), "DXR shared lighting texture");
        ComPtr<IDXGIResource1> share;
        require(texture.As(&share), "DXGI light map");
        Handle handle;
        require(share->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                          nullptr, &handle.value),
                "share light map");
        require(device->OpenSharedHandle(handle.value, IID_PPV_ARGS(&image)), "open DXR light map");
        // A cross-API shared texture starts in COMMON. Textures are not
        // implicitly promoted to UNORDERED_ACCESS unless simultaneous access
        // was granted, so the trace brackets its writes with explicit barriers.
        simultaneous = (image->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS) != 0;
        require(owner->CreateShaderResourceView(texture.Get(), nullptr, &view), "DXR light view");
        D3D12_DESCRIPTOR_HEAP_DESC dh{};
        dh.NumDescriptors = 1;
        dh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        dh.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        require(device->CreateDescriptorHeap(&dh, IID_PPV_ARGS(&heap)), "DXR descriptor heap");
        device->CreateUnorderedAccessView(image.Get(), nullptr, nullptr,
                                          heap->GetCPUDescriptorHandleForHeapStart());
        createGeometry();
        if (timing) {
            D3D12_QUERY_HEAP_DESC qh{};
            qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
            qh.Count = UINT(slots.size() * 2);
            require(device->CreateQueryHeap(&qh, IID_PPV_ARGS(&timers)), "DXR timers");
            timerReadback = buffer(slots.size() * 16, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            require(queue->GetTimestampFrequency(&timerFrequency), "DXR timer frequency");
        }
        warmUp();
    }
    // Build the static wall/billboard BLASes and run the pipeline once on an
    // empty scene (zero extent: every thread returns at once). The driver's
    // first-use work then happens here, on the preparation thread, instead of
    // stalling the first arena frame by ~11 ms.
    void warmUp() {
        auto &slot = slots[0];
        require(slot.allocator->Reset(), "warm DXR allocator");
        require(list->Reset(slot.allocator.Get(), pipeline.Get()), "warm DXR list");
        build(bottom, blas.Get());
        build(quadBottom, quadBlas.Get());
        auto inputs = top;
        inputs.NumDescs = 0;
        inputs.InstanceDescs = slot.instances->GetGPUVirtualAddress();
        build(inputs, tlas.Get());
        void *out;
        D3D12_RANGE empty{};
        require(slot.constants->Map(0, &empty, &out), "map warm DXR scene");
        memset(out, 0, sizeof(Constants));
        slot.constants->Unmap(0, nullptr);
        list->SetComputeRootSignature(root.Get());
        auto *descriptorHeap = heap.Get();
        list->SetDescriptorHeaps(1, &descriptorHeap);
        list->SetComputeRootShaderResourceView(0, tlas->GetGPUVirtualAddress());
        list->SetComputeRootDescriptorTable(1, heap->GetGPUDescriptorHandleForHeapStart());
        list->SetComputeRootConstantBufferView(2, slot.constants->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(3, slot.coverage->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(4, slot.actors->GetGPUVirtualAddress());
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = image.Get();
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        if (!simultaneous) list->ResourceBarrier(1, &b);
        list->Dispatch(1, 1, 1);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        if (!simultaneous) list->ResourceBarrier(1, &b);
        require(list->Close(), "close warm DXR list");
        ID3D12CommandList *commands[] = {list.Get()};
        queue->ExecuteCommandLists(1, commands);
        ComPtr<ID3D12Fence> done;
        require(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&done)), "warm DXR fence");
        require(queue->Signal(done.Get(), 1), "signal warm DXR");
        require(done->SetEventOnCompletion(1, nullptr), "wait warm DXR");
        staticReady = true;
    }
    void createGeometry() {
        constexpr int faces[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 2, 6, 4},
                                     {1, 5, 7, 3}, {0, 4, 5, 1}, {2, 3, 7, 6}};
        std::array<float, 108> coords{};
        size_t n = 0;
        for (auto &face : faces)
            for (int i : {0, 1, 2, 0, 2, 3})
                for (int axis = 0; axis < 3; ++axis)
                    coords[n++] = float((face[i] >> axis) & 1);
        vertices = buffer(sizeof(coords), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        void *out;
        D3D12_RANGE empty{};
        require(vertices->Map(0, &empty, &out), "map DXR vertices");
        memcpy(out, coords.data(), sizeof(coords));
        vertices->Unmap(0, nullptr);
        geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geometry.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        geometry.Triangles.VertexBuffer = {vertices->GetGPUVirtualAddress(), 12};
        geometry.Triangles.VertexCount = 36;
        geometry.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        bottom.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        bottom.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        bottom.NumDescs = 1;
        bottom.pGeometryDescs = &geometry;
        // Sprite billboards: a non-opaque unit quad in local XZ, alpha tested
        // in the shader against the displayed sprite pixels.
        const float quad[18] = {0, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 1};
        quadVertices = buffer(sizeof(quad), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        require(quadVertices->Map(0, &empty, &out), "map DXR billboard");
        memcpy(out, quad, sizeof(quad));
        quadVertices->Unmap(0, nullptr);
        quadGeometry = geometry;
        quadGeometry.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
        quadGeometry.Triangles.VertexBuffer = {quadVertices->GetGPUVirtualAddress(), 12};
        quadGeometry.Triangles.VertexCount = 6;
        quadBottom = bottom;
        quadBottom.pGeometryDescs = &quadGeometry;
        top.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        top.NumDescs = capacity;
        // Actor transforms rebuild the TLAS every arcade frame; optimize the
        // repeated small rebuild rather than a static scene's traversal.
        top.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO b{}, q{}, t{};
        device->GetRaytracingAccelerationStructurePrebuildInfo(&bottom, &b);
        device->GetRaytracingAccelerationStructurePrebuildInfo(&quadBottom, &q);
        device->GetRaytracingAccelerationStructurePrebuildInfo(&top, &t);
        blas = buffer(b.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                      D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        quadBlas = buffer(q.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                          D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        tlas = buffer(t.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                      D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        scratch = buffer(std::max({b.ScratchDataSizeInBytes, q.ScratchDataSizeInBytes, t.ScratchDataSizeInBytes}),
                         D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    void build(const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS &inputs, ID3D12Resource *target) {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
        desc.Inputs = inputs;
        desc.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
        desc.DestAccelerationStructureData = target->GetGPUVirtualAddress();
        list->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = target;
        list->ResourceBarrier(1, &barrier);
    }
    ID3D11ShaderResourceView *render(const EffectPacket &p, LightingFrame lighting, int width, int height, int offset,
                                     std::span<const uint32_t> coverage) {
        auto &slot = slots[submitted % slots.size()];
        // Reuse the last queued map only while its receiver coordinates still
        // match. Never stall the input thread waiting for a command allocator.
        // Hold the most recently completed map while a slot is busy. A stale
        // map is a smoother handoff than dropping every room/scaffold light for
        // a frame during a camera move or on a slower DXR tier.
        if (produced->GetCompletedValue() < slot.serial)
            return view.Get();
        const size_t slotIndex = size_t(submitted % slots.size());
        if (timing && timed[slotIndex]) {
            UINT64 *ticks = nullptr;
            D3D12_RANGE range{slotIndex * 16, slotIndex * 16 + 16};
            if (SUCCEEDED(timerReadback->Map(0, &range, reinterpret_cast<void **>(&ticks)))) {
                const UINT64 a = ticks[slotIndex * 2], b = ticks[slotIndex * 2 + 1];
                D3D12_RANGE none{};
                timerReadback->Unmap(0, &none);
                if (b > a && timerFrequency) {
                    traceLast = 1000.0 * double(b - a) / double(timerFrequency);
                    traceSum += traceLast; traceMax = std::max(traceMax, traceLast); ++traceCount;
                }
            }
            timed[slotIndex] = false;
        }
        const auto f = p.geometry.floor;
        if (f.w <= 0 || f.h <= 0 || width > 1024 || height > 512)
            return nullptr;
        auto *outInstances = static_cast<D3D12_RAYTRACING_INSTANCE_DESC *>(slot.instancesPtr);
        auto *outActors = static_cast<Float4 *>(slot.actorsPtr);
        // Mutoid/MC and Scarface are assembled from overlapping retail sprites.
        // Shade the assembled figure continuously, not one cylinder per tile.
        const unsigned bossType = (p.room == 10 || p.room == 0x20015) ? 24u : p.room == 0x10007 ? 25u : 0u;
        struct BossRect { float x, y, w, h; };
        std::array<BossRect, 128> bossRects{};
        size_t bossRectCount = 0;
        float bossLeft = 1e6f, bossTop = 1e6f, bossRight = -1e6f, bossFoot = -1e6f;
        if (bossType) {
            for (const auto &part : p.foreground) {
                if (((part.oid >> 8) & 31) != bossType) continue;
                bossLeft = std::min(bossLeft, part.x + offset);
                bossTop = std::min(bossTop, part.y);
                bossRight = std::max(bossRight, part.x + offset + part.w);
                bossFoot = std::max(bossFoot, part.y + part.h);
                if (bossRectCount < bossRects.size())
                    bossRects[bossRectCount++] = {part.x, part.y, part.w, part.h};
            }
        }
        UINT count = 0, actorCount = 0, firstBoss = 0;
        const D3D12_GPU_VIRTUAL_ADDRESS blasGpu = blas->GetGPUVirtualAddress();
        const D3D12_GPU_VIRTUAL_ADDRESS quadBlasGpu = quadBlas->GetGPUVirtualAddress();
        // Opaque proxies (walls, floor obstacles): mask 2, ID tagged above actor range.
        auto box = [&](float x, float y, float z, float w, float d, float h, unsigned mask) {
            if (count == capacity || w <= 0 || d <= 0 || h <= 0)
                return;
            D3D12_RAYTRACING_INSTANCE_DESC inst{};
            inst.Transform[0][0] = w;
            inst.Transform[1][1] = d;
            inst.Transform[2][2] = h;
            inst.Transform[0][3] = x;
            inst.Transform[1][3] = y;
            inst.Transform[2][3] = z;
            inst.InstanceID = 0x800000;
            inst.InstanceMask = mask;
            inst.AccelerationStructure = blasGpu;
            outInstances[count++] = inst;
        };
        // Each sprite stands as a front billboard on its foot line plus a crossing
        // card, so light from any side meets the same animated silhouette.
        auto actor = [&](float x, float y, float w, float foot, float tag, float material, bool bossPart) {
            const float h = foot - y;
            if (actorCount == actorCapacity || count + 2 > capacity || w < 2 || h < 2 || w > 200 || h > 200 ||
                x + w < -160 || x > width + 160)
                return;
            const float depth = std::clamp(w * .5f, 4.f, 48.f);
            // Floor items (6 icon, 7 mine) are top-down art lying on the floor.
            // An upright card would throw a tall shadow down-screen, below the
            // item. Lay one card at a small lift: screen y = world y - z, so the
            // card maps back to the same sprite pixels and its shadow sits under it.
            const bool flat = material >= 6;
            if (flat) material = material >= 7 ? 1.f : 3.f;
            outActors[actorCount * 3] = {x, w, foot, h};
            outActors[actorCount * 3 + 1] = {tag, material, flat ? -1.f : depth, bossPart ? 1.f : 0.f};
            outActors[actorCount * 3 + 2] = bossPart ? Float4{bossLeft, bossRight - bossLeft, bossFoot, bossFoot - bossTop}
                                                     : Float4{x, w, foot, h};
            if (bossPart && !firstBoss) firstBoss = actorCount + 1;
            // Bit 0 = all actors, bit 3 = boss actors (hardware InstanceMask separation).
            const UINT instMask = bossPart ? 9u : 1u;
            if (flat) {
                const float lift = material == 1.f ? 1.f : 2.f;
                D3D12_RAYTRACING_INSTANCE_DESC card{};
                card.Transform[0][0] = w;
                card.Transform[0][3] = x;
                card.Transform[1][2] = -h;
                card.Transform[1][3] = foot + lift;
                card.Transform[2][1] = 1;
                card.Transform[2][3] = lift;
                card.InstanceID = actorCount;
                card.InstanceMask = instMask;
                card.AccelerationStructure = quadBlasGpu;
                outInstances[count++] = card;
                ++actorCount;
                return;
            }
            D3D12_RAYTRACING_INSTANCE_DESC front{};
            front.Transform[0][0] = w;
            front.Transform[1][1] = 1;
            front.Transform[2][2] = h;
            front.Transform[0][3] = x;
            front.Transform[1][3] = foot;
            front.InstanceID = actorCount;
            front.InstanceMask = instMask;
            front.AccelerationStructure = quadBlasGpu;
            outInstances[count++] = front;
            D3D12_RAYTRACING_INSTANCE_DESC cross{};
            cross.Transform[0][1] = 1;
            cross.Transform[0][3] = x + w * .5f;
            cross.Transform[1][0] = depth;
            cross.Transform[1][3] = foot - depth;
            cross.Transform[2][2] = h;
            cross.InstanceID = actorCount;
            cross.InstanceMask = instMask;
            cross.AccelerationStructure = quadBlasGpu;
            outInstances[count++] = cross;
            ++actorCount;
        };
        lastFrame = std::move(lighting);
        const float fx = lastFrame.floor[0], fy = lastFrame.floor[1];
        const auto &floor = lastFrame.floor;
        // Walls: rear (live retracting top gate leaves), sides (left/right gates) and the front lip.
        auto walls = [&](float x0, float y0, float w, float h, unsigned open, float leftOpen,
                         int doorL, int doorR, unsigned mask) {
            const float mid = x0 + w * .5f;
            const float topGapL = doorL >= 0 ? std::clamp(40.f - float(doorL), 0.f, 36.f) : (open & 4 ? 36.f : 0.f);
            const float topGapR = doorR >= 0 ? std::clamp(40.f - float(doorR), 0.f, 36.f) : (open & 4 ? 36.f : 0.f);
            box(x0 - 30, y0 - 8, 0, mid - topGapL - (x0 - 30), 8, 44, mask);
            box(mid + topGapR, y0 - 8, 0, x0 + w + 30 - mid - topGapR, 8, 44, mask);
            const float leftGap = 22.f * leftOpen, rightGap = open & 2 ? 22.f : 0.f, door = y0 + h * .5f;
            box(x0 - 8, y0, 0, 8, door - leftGap - y0, 30, mask);
            box(x0 - 8, door + leftGap, 0, 8, y0 + h - door - leftGap, 30, mask);
            box(x0 + w, y0, 0, 8, door - rightGap - y0, 30, mask);
            box(x0 + w, door + rightGap, 0, 8, y0 + h - door - rightGap, 30, mask);
            box(x0 - 8, y0 + h, 0, w + 16, 6, 14, mask);
        };
        walls(fx, fy, floor[2], floor[3], lastFrame.gates, lastFrame.leftGate,
              lastFrame.doorLeft, lastFrame.doorRight, 2);
        if (lastFrame.previousVisible) {
            const auto &old = lastFrame.previousFloor;
            const unsigned open = lastFrame.previousGates;
            walls(old[0], old[1], old[2], old[3], open, lastFrame.previousLeftGate,
                  lastFrame.previousDoorLeft, lastFrame.previousDoorRight, 4);
        }
        // geometry.solids are ROBO TYPTEXT objects (score, timers, message windows):
        // overlay text, so they never occlude room light.
        // Stand every card on its lowest drawn row, not its object rectangle.
        // The floor is one plane (z=0); a rectangle bottom includes transparent
        // rows that change with animation frame, aim and the player's gun part,
        // which lifted the silhouette off the floor and made the shadow start a
        // varying distance below the feet. Players keep one shared foot line:
        // the lowest drawn row of any of their parts.
        const bool scanCoverage = coverage.size() >= size_t(height) * 32;
        const bool scanOwners = coverage.size() >= size_t(height) * (32 + 256);
        auto drawnFoot = [&](float x, float y, float w, float foot, unsigned tag) {
            if (!scanCoverage) return foot;
            const int x0 = std::max(0, int(std::floor(x))), x1 = std::min(width, int(std::ceil(x + w)));
            if (x0 >= x1) return foot;
            const int top = std::max(0, int(std::floor(y)));
            const int bot = std::min(height, int(std::ceil(foot))) - 1;
            if (bot < top) return foot;
            const uint32_t firstWord = uint32_t(x0) >> 5;
            const uint32_t lastWord = uint32_t(x1 - 1) >> 5;
            const uint32_t firstMask = ~0u << (uint32_t(x0) & 31u);
            const uint32_t lastShift = uint32_t(x1) & 31u;
            const uint32_t lastMask = lastShift ? ((1u << lastShift) - 1u) : ~0u;
            const uint32_t *covPtr = coverage.data();
            const uint32_t *ownBase = scanOwners ? covPtr + size_t(height) * 32u : nullptr;
            for (int row = bot; row >= top; --row) {
                const uint32_t *rowCov = covPtr + size_t(row) * 32u;
                const uint32_t *rowOwn = ownBase ? ownBase + size_t(row) * 256u : nullptr;
                for (uint32_t word = firstWord; word <= lastWord; ++word) {
                    uint32_t bits = rowCov[word];
                    if (word == firstWord) bits &= firstMask;
                    if (word == lastWord) bits &= lastMask;
                    if (!bits) continue;
                    if (!rowOwn) return float(row + 1);
                    while (bits) {
                        const uint32_t bit = uint32_t(std::countr_zero(bits));
                        bits &= bits - 1u;
                        const uint32_t col = (word << 5) | bit;
                        if (((rowOwn[col >> 2] >> ((col & 3u) * 8u)) & 255u) == tag)
                            return float(row + 1);
                    }
                }
            }
            return foot;
        };
        placed.clear();
        if (placed.capacity() < p.casters.size()) placed.reserve(p.casters.size());
        float playerFoot[2]{-1e6f, -1e6f};
        for (const auto &c : p.casters) {
            const float bank = std::clamp(c.palette, 0.f, 4095.f);
            const unsigned tag = unsigned(bank) / 64 + 1;
            bool bossPart = false;
            if (bossRectCount) {
                for (size_t b = 0; b < bossRectCount; ++b) {
                    const auto &br = bossRects[b];
                    if (br.x == c.x && br.y == c.y && br.w == c.w && br.h == c.h) {
                        bossPart = true;
                        break;
                    }
                }
            }
            const float foot = bossPart ? c.foot : drawnFoot(c.x + offset, c.y, c.w, c.y + c.h, tag);
            placed.push_back({foot, bossPart, tag});
            const int player = int(c.player);
            if (player == 1 || player == 2) playerFoot[player - 1] = std::max(playerFoot[player - 1], foot);
        }
        for (size_t i = 0; i < p.casters.size(); ++i) {
            const auto &c = p.casters[i];
            const int player = int(c.player);
            const float foot = (!placed[i].bossPart && (player == 1 || player == 2)) ? playerFoot[player - 1] : placed[i].foot;
            actor(c.x + offset, c.y, c.w, std::max(foot, c.y + 2), float(placed[i].tag), c.material, placed[i].bossPart);
        }
        if (actorCount == 0) {
            outActors[0] = outActors[1] = outActors[2] = {};
        }
        const auto &mood = lastFrame.mood;
        Constants c{};
        // Keep the previous light map as history only while it describes the same
        // screen content: same camera, room, floor rectangle and size.
        const std::array<float, 11> historyKey{float(p.camera_x), float(p.camera_y), fx, fy, floor[2], floor[3],
                                               float(p.room), float(width * 4096 + height), float(offset),
                                               lastFrame.previousVisible ? 1.f : 0.f, float(lastFrame.volumetricSteps)};
        // A scene cut (reset) or same-frame re-render never blends with stale history.
        // temporal.y carries current room theme; temporal.z carries previous room theme.
        c.temporal = {!p.reset && historyKeyValid && p.frame != lastFrameNumber && historyKey == lastHistoryKey ? .62f : 0.f,
                      float(lastFrame.mood.theme), float(lastFrame.previousMood.theme), 0};
        lastHistoryKey = historyKey;
        lastFrameNumber = p.frame;
        historyKeyValid = true;
        const bool useCoverage = coverage.size() >= size_t(height) * 32;
        const bool useOwners = coverage.size() >= size_t(height) * (32 + 256);
        const bool useColors = coverage.size() >= size_t(height) * (32 + 256 + 256);
        c.extent = {float(width), float(height), float(offset), lastFrame.lightTime};
        c.floor = {fx, fy, floor[2], floor[3]};
        c.ambient = {mood.ambient[0], mood.ambient[1], mood.ambient[2], mood.gloss};
        auto f4 = [](const std::array<float, 4> &a) { return Float4{a[0], a[1], a[2], a[3]}; };
        c.exposure = f4(lastFrame.exposure.scale);
        c.balance = f4(lastFrame.exposure.balance);
        c.previousExposure = f4(lastFrame.previousExposure.scale);
        c.previousBalance = f4(lastFrame.previousExposure.balance);
        const bool hiRes = width <= 560 && height <= 256;
        c.world = {float(p.camera_x), float(p.camera_y), float(lastFrame.lights.size()),
                   float((useCoverage ? 1 : 0) | (height <= 512 ? 2 : 0) | (useOwners ? 4 : 0) | (hiRes ? 8 : 0) |
                         (useColors ? 16 : 0))};
        c.tone = {mood.actorFloor, mood.occlusion, float(firstBoss), float(actorCount)};
        if (lastFrame.previousVisible) {
            const auto &old = lastFrame.previousFloor;
            const auto &oldMood = lastFrame.previousMood;
            c.previousFloor = {old[0], old[1], old[2], old[3]};
            c.previousAmbient = {oldMood.ambient[0], oldMood.ambient[1], oldMood.ambient[2], oldMood.gloss};
            c.previousTone = {oldMood.actorFloor, oldMood.occlusion, float(lastFrame.previousRoomLights),
                              lastFrame.previousLightTime};
        }
        // Full native-res volumetrics live at (1152, 512) in hiRes mode.
        if (lastFrame.volumetricSteps && width <= 560)
            c.fog = {1, 48, float(std::min(lastFrame.volumetricSteps, 12u)), hiRes ? 1152.f : 560.f};
        std::copy(lastFrame.lights.begin(), lastFrame.lights.end(), c.lights);
        // Linear HDR + filmic tonemapping handles peaks cleanly without clipping.
        constexpr float LightPeak = .74f;
        for (size_t i = 0; i < lastFrame.lights.size(); ++i)
            c.lights[i].intensity *= LightPeak;
        memcpy(slot.constantsPtr, &c, sizeof(c));
        if (useCoverage) {
            const size_t wordsPerRow = useColors ? 544u : useOwners ? 288u : 32u;
            memcpy(slot.coveragePtr, coverage.data(), std::min<size_t>(coverageBytes, size_t(height) * wordsPerRow * 4));
        }
        require(slot.allocator->Reset(), "reset DXR allocator");
        require(list->Reset(slot.allocator.Get(), pipeline.Get()), "reset DXR list");
        if (timing) list->EndQuery(timers.Get(), D3D12_QUERY_TYPE_TIMESTAMP, UINT(slotIndex * 2));
        if (!staticReady) {
            build(bottom, blas.Get());
            build(quadBottom, quadBlas.Get());
            staticReady = true;
        }
        auto inputs = top;
        inputs.NumDescs = count;
        inputs.InstanceDescs = slot.instances->GetGPUVirtualAddress();
        build(inputs, tlas.Get());
        list->SetComputeRootSignature(root.Get());
        auto *descriptorHeap = heap.Get();
        list->SetDescriptorHeaps(1, &descriptorHeap);
        list->SetComputeRootShaderResourceView(0, tlas->GetGPUVirtualAddress());
        list->SetComputeRootDescriptorTable(1, heap->GetGPUDescriptorHandleForHeapStart());
        list->SetComputeRootConstantBufferView(2, slot.constants->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(3, slot.coverage->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(4, slot.actors->GetGPUVirtualAddress());
        auto transition = [&](D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            if (simultaneous)
                return;
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = image.Get();
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = from;
            b.Transition.StateAfter = to;
            list->ResourceBarrier(1, &b);
        };
        transition(D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        const int dispatchW = hiRes ? width * 2 : width;
        const int dispatchH = hiRes ? height * 2 : height;
        list->Dispatch((dispatchW + 7) / 8, (dispatchH + 7) / 8, 1);
        transition(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
        if (timing) {
            list->EndQuery(timers.Get(), D3D12_QUERY_TYPE_TIMESTAMP, UINT(slotIndex * 2 + 1));
            list->ResolveQueryData(timers.Get(), D3D12_QUERY_TYPE_TIMESTAMP, UINT(slotIndex * 2), 2,
                                   timerReadback.Get(), slotIndex * 16);
            timed[slotIndex] = true;
        }
        require(list->Close(), "close DXR list");
        if (released)
            require(queue->Wait(consumed.Get(), released), "wait for light-map reader");
        ID3D12CommandList *commands[] = {list.Get()};
        queue->ExecuteCommandLists(1, commands);
        slot.serial = ++submitted;
        require(queue->Signal(produced.Get(), submitted), "publish DXR map");
        // The D3D11 wait is deferred to acquire(), immediately before the
        // composite reads the map, so independent D3D11 particle, smoke-flow
        // and shadow-mask passes overlap the trace instead of queuing behind it.
        return view.Get();
    }
    void acquire() {
        if (awaited == submitted)
            return;
        require(context->Wait(produced11.Get(), submitted), "wait for DXR map");
        awaited = submitted;
    }
    void finishRead() {
        require(context->Signal(consumed11.Get(), released + 1), "release DXR map");
        context->Flush();
        ++released;
    }
    ~Impl() {
        if (submitted && produced && produced->GetCompletedValue() < submitted)
            produced->SetEventOnCompletion(submitted, nullptr);
    }
};
DxrLighting::DxrLighting() = default;
DxrLighting::~DxrLighting() {
    if (pending_.valid())
        pending_.wait();
}
bool DxrLighting::take(bool wait) {
    if (!pending_.valid())
        return true;
    if (!wait && pending_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return false;
    pending_.get();
    impl_ = std::move(built_);
    if (!impl_ && error_.empty())
        error_ = builtError_.empty() ? "DXR preparation failed" : builtError_;
    return true;
}
void DxrLighting::prepare_async(ID3D11Device *dev, ID3D11DeviceContext *ctx) {
    if (impl_ || pending_.valid() || !error_.empty())
        return;
    ComPtr<ID3D11Device> owner(dev);
    ComPtr<ID3D11DeviceContext> context(ctx);
    pending_ = std::async(std::launch::async, [this, owner, context] {
        try {
            auto next = std::make_unique<Impl>();
            next->init(owner.Get(), context.Get());
            built_ = std::move(next);
        } catch (const std::exception &e) {
            builtError_ = e.what();
        }
    });
}
bool DxrLighting::prepare(ID3D11Device *dev, ID3D11DeviceContext *ctx, bool wait) {
    if (!take(wait))
        return false;
    if (impl_)
        return error_.empty();
    if (!error_.empty())
        return false;
    try {
        auto next = std::make_unique<Impl>();
        next->init(dev, ctx);
        impl_ = std::move(next);
        return true;
    } catch (const std::exception &e) {
        error_ = e.what();
        return false;
    }
}
ID3D11ShaderResourceView *DxrLighting::render(const EffectPacket &p, LightingFrame lighting, int w, int h, int offset,
                                              std::span<const uint32_t> coverage) {
    if (!impl_ || !error_.empty())
        return nullptr;
    try {
        return impl_->render(p, std::move(lighting), w, h, offset, coverage);
    } catch (const std::exception &e) {
        error_ = e.what();
        return nullptr;
    }
}
bool DxrLighting::trace_ms(double &last, double &mean, double &peak) const {
    if (!impl_ || !impl_->traceCount) return false;
    last = impl_->traceLast; mean = impl_->traceSum / double(impl_->traceCount); peak = impl_->traceMax;
    return true;
}
const LightingFrame *DxrLighting::last_frame() const { return impl_ ? &impl_->lastFrame : nullptr; }
void DxrLighting::acquire() {
    if (!impl_ || !error_.empty())
        return;
    try {
        impl_->acquire();
    } catch (const std::exception &e) {
        error_ = e.what();
    }
}
void DxrLighting::consumed() {
    if (!impl_ || !error_.empty())
        return;
    try {
        impl_->finishRead();
    } catch (const std::exception &e) {
        error_ = e.what();
    }
}
} // namespace stv::host
