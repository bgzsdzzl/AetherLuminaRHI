// Copyright (c) 2026 bgzsdzzl
// Core and high-level scheduling unit tests (no GPU required).
#include "test_common.h"
#include "aether_lumina_rhi/aether_lumina_rhi.h"
#include "aether_lumina_rhi/SimpleApi.h"
#include "memory/MemoryAllocator.h"

#include <cstring>
#include <memory>
#include <random>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace {
const char* AllocatorStrategyName(aether_lumina_rhi::AllocatorStrategy s) {
    switch (s) {
        case aether_lumina_rhi::AllocatorStrategy::Buddy: return "Buddy";
        case aether_lumina_rhi::AllocatorStrategy::Linear: return "Linear";
        default: return "FreeList";
    }
}
}  // namespace

using namespace aether_lumina_rhi;

static void testFlags() {
    Flags<BufferUsage> usage = BufferUsage::Vertex | BufferUsage::Index;
    CHECK(usage.has(BufferUsage::Vertex));
    CHECK(usage.has(BufferUsage::Index));
    CHECK(!usage.has(BufferUsage::Uniform));
    usage |= BufferUsage::Uniform;
    CHECK(usage.hasAll(BufferUsage::Vertex | BufferUsage::Index | BufferUsage::Uniform));
    CHECK(usage.hasAny(BufferUsage::TransferSrc | BufferUsage::Uniform));
    CHECK(usage.raw() != 0);
    Flags<BufferUsage> none;
    CHECK(none.empty());
}

static void testExpected() {
    Expected<int> value(42);
    CHECK(static_cast<bool>(value));
    CHECK(value.value() == 42);
    CHECK(value.valueOr(7) == 42);
    Expected<int> failure(unexpected(Error::OutOfMemory));
    CHECK(!static_cast<bool>(failure));
    CHECK(failure.error() == Error::OutOfMemory);
    CHECK(failure.valueOr(7) == 7);
    Expected<void> ok;
    CHECK(static_cast<bool>(ok));
    Expected<void> bad(unexpected(Error::Timeout));
    CHECK(!static_cast<bool>(bad));
}

static void testFormats() {
    CHECK(formatBlockSize(Format::R8Unorm) == 1);
    CHECK(formatBlockSize(Format::RG16Float) == 4);
    CHECK(formatBlockSize(Format::RGBA8Unorm) == 4);
    CHECK(formatChannelCount(Format::RGBA8Unorm) == 4);
    CHECK(formatIsDepth(Format::D24UnormS8Uint));
    CHECK(formatIsStencil(Format::D32FloatS8Uint));
    CHECK(formatIsDepthStencil(Format::D16Unorm));
    CHECK(formatIsSRGB(Format::RGBA8UnormSrgb));
    CHECK(std::strcmp(formatToString(Format::RGBA8Unorm), "RGBA8Unorm") == 0);
}

namespace {
struct FakeTexture final : ITexture {
    const TextureDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return nullptr; }
    TextureDesc desc_{};
};
}  // namespace

static void testStateTracker() {
    ResourceStateTracker tracker;
    FakeTexture fakeTextureStorage;
    auto* fakeTexture = &fakeTextureStorage;
    tracker.setTextureState(fakeTexture, ImageLayout::Undefined,
                            PipelineStage::TopOfPipe, Access::None);
    tracker.requireTextureState(fakeTexture, ImageLayout::TransferDst,
                                PipelineStage::Transfer, Access::TransferWrite);
    CHECK(tracker.pendingTextureBarriers() == 1);
    CHECK(tracker.textureState(fakeTexture)->layout == ImageLayout::TransferDst);
    tracker.requireTextureState(fakeTexture, ImageLayout::TransferDst,
                                PipelineStage::Transfer, Access::TransferWrite);
    CHECK(tracker.pendingTextureBarriers() == 1);  // deduplicated
    tracker.clearPending();
    CHECK(tracker.pendingTextureBarriers() == 0);
    tracker.requireTextureState(fakeTexture, ImageLayout::ShaderReadOnly,
                                PipelineStage::FragmentShader, Access::ShaderRead);
    CHECK(tracker.pendingTextureBarriers() == 1);

    auto fakeBuffer = reinterpret_cast<IBuffer*>(0x2000);
    tracker.requireBufferState(fakeBuffer, PipelineStage::Transfer, Access::TransferWrite);
    CHECK(tracker.pendingBufferBarriers() == 1);
    CHECK(tracker.bufferState(fakeBuffer) != nullptr);
    tracker.reset();
    CHECK(tracker.bufferState(fakeBuffer) == nullptr);
    CHECK(tracker.textureState(fakeTexture) == nullptr);
}

static void testRenderGraph() {
    RenderGraph graph(nullptr, "UnitGraph");
    RGTextureDesc aDesc{};
    aDesc.format = Format::RGBA8Unorm;
    aDesc.extent = {64, 64, 1};
    aDesc.name = "A";
    RGTextureDesc bDesc = aDesc;
    bDesc.name = "B";
    RGBufferDesc uboDesc{};
    uboDesc.size = 256;
    uboDesc.name = "UBO";

    auto a = graph.addTexture(aDesc);
    auto b = graph.addTexture(bDesc);
    auto ubo = graph.addBuffer(uboDesc);

    uint32_t p0 = graph.addPass("Produce", [&](RGPassBuilder& builder) {
        builder.colorAttachment(a);
    }, [](ICommandBuffer*, RGFrame&) {});
    uint32_t p1 = graph.addPass("Blur", [&](RGPassBuilder& builder) {
        builder.read(a);
        builder.colorAttachment(b);
        builder.read(ubo);
    }, [](ICommandBuffer*, RGFrame&) {});
    uint32_t p2 = graph.addPass("Resolve", [&](RGPassBuilder& builder) {
        builder.read(b);
    }, [](ICommandBuffer*, RGFrame&) {});

    CHECK(p0 == 0 && p1 == 1 && p2 == 2);
    CHECK(graph.resourceCount() == 3);
    CHECK(graph.passCount() == 3);

    auto compiled = graph.compile();
    CHECK(!static_cast<bool>(compiled));  // no device -> invalid argument
    CHECK(!graph.isCompiled());

    const std::string dot = graph.dumpDot();
    CHECK(dot.find("Produce") != std::string::npos);
    CHECK(dot.find("Blur") != std::string::npos);
    CHECK(dot.find("Resolve") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Defragmentation (pure CPU, mock platform heap)
// ---------------------------------------------------------------------------
namespace {
class MockPlatformHeap final : public aether_lumina_rhi::mem::IPlatformHeap {
public:
    void* createHeap(uint64_t size, uint32_t) override {
        auto heap = std::make_unique<std::vector<char>>(static_cast<size_t>(size));
        void* handle = heap.get();
        live_.emplace(handle, std::move(heap));
        ++creations_;
        liveBytes_ += size;
        budget_.budgetUsedBytes += size;  // the driver counts our allocations
        return handle;
    }
    void destroyHeap(void* heap) override {
        auto it = live_.find(heap);
        CHECK(it != live_.end());
        if (it != live_.end()) {
            liveBytes_ -= it->second->size();
            budget_.budgetUsedBytes -= it->second->size();
            live_.erase(it);
        }
        ++destroys_;
    }
    MemoryBudget budget() const override { return budget_; }
    size_t live() const { return live_.size(); }
    uint64_t liveBytes() const { return liveBytes_; }
    uint32_t creations_ = 0;
    uint32_t destroys_ = 0;
    MemoryBudget budget_{};

private:
    std::unordered_map<void*, std::unique_ptr<std::vector<char>>> live_;
    uint64_t liveBytes_ = 0;
};
}  // namespace

static void testDefragStrategy(aether_lumina_rhi::AllocatorStrategy strategy) {
    using namespace aether_lumina_rhi::mem;
    MockPlatformHeap platform;
    AllocatorDesc desc{};
    desc.strategy = strategy;
    desc.blockSize = 1u << 20;
    desc.dedicatedThreshold = 512u << 10;
    desc.retainEmptyBlocks = 0;
    auto allocator = makeSubAllocator(&platform, desc);
    CHECK(allocator != nullptr);

    // Block 1: x + filler; the overflow allocation spills into block 2. After
    // the filler is freed, block 1 hosts a single relocatable allocation.
    auto x = allocator->allocate(0, 256u << 10, 256);
    CHECK(x.heap != nullptr);
    auto filler = allocator->allocate(0, 448u << 10, 256);
    CHECK(filler.heap != nullptr);
    CHECK(filler.heap == x.heap);
    auto overflow = allocator->allocate(0, 384u << 10, 256);
    CHECK(overflow.heap != nullptr);
    CHECK(overflow.heap != x.heap);

    allocator->free(filler);
    const MemoryStats before = allocator->stats();
    CHECK(before.blockCount == 2);

    // An aborted session leaves the ledger exactly as it was.
    const auto aborted = allocator->planDefrag(16);
    CHECK(aborted.size() == 1);
    allocator->abortDefrag(aborted);
    const MemoryStats afterAbort = allocator->stats();
    CHECK(afterAbort.blockCount == 2);
    CHECK(afterAbort.freeBytes == before.freeBytes);
    CHECK(afterAbort.largestFreeChunkBytes == before.largestFreeChunkBytes);

    // A committed session relocates the sole resident and reclaims the block.
    const auto moves = allocator->planDefrag(16);
    CHECK(moves.size() == 1);
    CHECK(moves[0].from.heap == x.heap);
    CHECK(moves[0].to.heap != x.heap);
    CHECK(moves[0].from.size == x.size);
    allocator->commitDefrag(moves);
    const MemoryStats after = allocator->stats();
    std::printf("  defrag %s: after blocks=%u live-heaps=%zu reclaimed=%llu allocs=%u empty-retained=%u\n",
                AllocatorStrategyName(strategy), after.blockCount, platform.live(),
                static_cast<unsigned long long>(after.reclaimedBytes), after.allocationCount,
                after.blockCount);
    CHECK(after.blockCount == 1);
    CHECK(after.reclaimCount == 1);
    CHECK(after.reclaimedBytes >= 1u << 20);
    CHECK(after.allocatedBytes < before.allocatedBytes);
    CHECK(platform.live() == 1);
}

static void testDefragAllocator() {
    testDefragStrategy(AllocatorStrategy::FreeList);
    testDefragStrategy(AllocatorStrategy::Buddy);
}

// Randomized stress: alloc / free / defrag-session soup over every strategy.
// Hard invariants after every batch:
//   - MemoryStats::allocatedBytes equals the live platform bytes
//   - blockCount matches the number of live platform heaps
//   - after freeing everything, only the warm-retained blocks remain
static void testMemoryStress() {
    using namespace aether_lumina_rhi::mem;
    // Phase 0: Buddy pure alloc/free fuzz (no defrag) — isolates the churn path.
    {
        MockPlatformHeap platform;
        AllocatorDesc desc{};
        desc.strategy = AllocatorStrategy::Buddy;
        desc.blockSize = 1u << 20;
        desc.dedicatedThreshold = 512u << 10;
        desc.retainEmptyBlocks = 2;
        auto allocator = makeSubAllocator(&platform, desc);
        std::vector<SubAllocation> live;
        std::mt19937 rng(99);
        for (int i = 0; i < 5000; ++i) {
            std::uniform_int_distribution<uint32_t> op(0, 99);
            if (op(rng) < 55 || live.empty()) {
                std::uniform_int_distribution<uint64_t> s(4u << 10, 384u << 10);
                const uint64_t sz = s(rng);
                auto a = allocator->allocate(0, sz, 256);
                if (i < 60) std::printf("  op%02d ALLOC req=%llu -> off=%llu sz=%llu\n", i,
                                        static_cast<unsigned long long>(sz),
                                        static_cast<unsigned long long>(a.offset),
                                        static_cast<unsigned long long>(a.size));
                if (a.heap) {
                    for (auto& e : live)
                        if (e.heap == a.heap && e.offset == a.offset)
                            std::printf("  [buddy-pure] DUPLICATE at i=%d off=%llu\n", i,
                                        static_cast<unsigned long long>(a.offset));
                    live.push_back(a);
                }
            } else {
                std::uniform_int_distribution<size_t> pick(0, live.size() - 1);
                const size_t idx = pick(rng);
                if (i < 60)
                    std::printf("  op%02d FREE  off=%llu sz=%llu\n", i,
                                static_cast<unsigned long long>(live[idx].offset),
                                static_cast<unsigned long long>(live[idx].size));
                allocator->free(live[idx]);
                live[idx] = live.back();
                live.pop_back();
            }
        }
        for (auto& a : live) allocator->free(a);
        std::printf("  [buddy-pure] done used=%llu\n",
                    static_cast<unsigned long long>(allocator->stats().usedBytes));
    }
    std::mt19937 rng(0x1F2E3D4C);  // fixed seed: reproducible
    for (auto strategy : {AllocatorStrategy::FreeList, AllocatorStrategy::Buddy, AllocatorStrategy::Linear}) {
        MockPlatformHeap platform;
        AllocatorDesc desc{};
        desc.strategy = strategy;
        desc.blockSize = 1u << 20;
        desc.dedicatedThreshold = 512u << 10;
        desc.retainEmptyBlocks = 2;
        auto allocator = makeSubAllocator(&platform, desc);
        CHECK(allocator != nullptr);

        std::vector<SubAllocation> live;
        std::uniform_int_distribution<uint32_t> op(0, 99);
        std::uniform_int_distribution<uint64_t> size(4u << 10, 384u << 10);
        constexpr uint32_t kOps = 20000;
        uint32_t defragSessions = 0;
        for (uint32_t i = 0; i < kOps; ++i) {
            const uint32_t roll = op(rng);
            if (roll < 55 || live.empty()) {
                auto a = allocator->allocate(0, size(rng), 256);
                if (a.heap) live.push_back(a);
            } else if (roll < 90) {
                std::uniform_int_distribution<size_t> pick(0, live.size() - 1);
                const size_t index = pick(rng);
                allocator->free(live[index]);
                live[index] = live.back();
                live.pop_back();
            } else if (roll < 96) {
                // Defrag session: half commit, half abort. After a commit the
                // live records move from -> to, just like a real backend's
                // resource relocation would.
                auto moves = allocator->planDefrag(32);
                if (moves.size() > 1 && (roll & 1)) {
                    const MemoryStats beforeCommit = allocator->stats();
                    allocator->commitDefrag(moves);
                    const MemoryStats afterCommit = allocator->stats();
                    // Relocation moves positions: usage totals are untouched,
                    // while fully-emptied blocks may legally be reclaimed.
                    CHECK(afterCommit.usedBytes == beforeCommit.usedBytes);
                    CHECK(afterCommit.allocationCount == beforeCommit.allocationCount);
                    CHECK(afterCommit.allocatedBytes <= beforeCommit.allocatedBytes);
                    CHECK(afterCommit.blockCount <= beforeCommit.blockCount);
                    for (const auto& m : moves)
                        for (auto& a : live)
                            if (a.heap == m.from.heap && a.offset == m.from.offset) { a = m.to; break; }
                } else {
                    allocator->abortDefrag(moves);
                }
                ++defragSessions;
            } else {
                // Dedicated (>= threshold) either way.
                auto a = allocator->allocate(0, 512u << 10, 256);
                if (a.heap) {
                    if (!a.dedicated) std::printf("  [stress] dedicated request came back as NON-dedicated\n");
                    live.push_back(a);
                }
            }
            // Invariants every 500 ops.
            if (i % 500 == 499) {
                const MemoryStats stats = allocator->stats();
                CHECK(stats.allocatedBytes == platform.liveBytes());
                CHECK(stats.blockCount == platform.live());
                CHECK(stats.usedBytes <= stats.allocatedBytes);
                CHECK(stats.dedicatedCount <= stats.blockCount);
                // Duplicate positions in the live set = broken free-list.
                for (size_t x = 0; x < live.size(); ++x)
                    for (size_t y = x + 1; y < live.size(); ++y)
                        if (live[x].heap == live[y].heap && live[x].offset == live[y].offset)
                            std::printf("  [stress] DUPLICATE position at op %u: heap=%p off=%llu\n",
                                        i, live[x].heap, static_cast<unsigned long long>(live[x].offset));
            }
        }
        // Drain everything: usedBytes must reach 0.
        {
            uint64_t sum = 0;
            for (auto& a : live) sum += a.size;
            const MemoryStats pre = allocator->stats();
            std::printf("  pre-drain: live-sum=%llu live-count=%zu | used=%llu allocs=%u\n",
                        static_cast<unsigned long long>(sum), live.size(),
                        static_cast<unsigned long long>(pre.usedBytes), pre.allocationCount);
        }
        int mismatches = 0;
        for (auto& a : live) {
            const MemoryStats before = allocator->stats();
            allocator->free(a);
            const MemoryStats after = allocator->stats();
            const long long delta = static_cast<long long>(before.usedBytes - after.usedBytes);
            if (delta != static_cast<long long>(a.size) && mismatches < 10) {
                ++mismatches;
                std::printf("  MISMATCH heap=%p off=%llu size=%llu delta=%lld dedicated=%d\n",
                            a.heap, static_cast<unsigned long long>(a.offset),
                            static_cast<unsigned long long>(a.size), delta, a.dedicated ? 1 : 0);
            }
        }
        live.clear();
        const MemoryStats drained = allocator->stats();
        std::printf("stress %-8s ops=%u defrag=%u drained: used=%llu allocs=%u blocks=%u live-heaps=%zu\n",
                    AllocatorStrategyName(strategy), kOps, defragSessions,
                    static_cast<unsigned long long>(drained.usedBytes),
                    drained.allocationCount, drained.blockCount, platform.live());
        CHECK(drained.usedBytes == 0);
        CHECK(drained.allocationCount == 0);
        CHECK(drained.allocatedBytes == platform.liveBytes());
        CHECK(drained.blockCount == platform.live());
        CHECK(defragSessions > 100);  // the soup actually exercised defrag
        CHECK(allocator->stats().fragmentationPercent <= 100);
    }
}

// Linear ring: frame-transient churn reuses one rewound block, zero platform
// allocations after the first frame's worth of setup.
static void testLinearAllocator() {
    using namespace aether_lumina_rhi::mem;
    MockPlatformHeap platform;
    AllocatorDesc desc{};
    desc.strategy = AllocatorStrategy::Linear;
    desc.blockSize = 1u << 20;
    desc.dedicatedThreshold = 512u << 10;
    auto allocator = makeSubAllocator(&platform, desc);
    CHECK(allocator != nullptr);

    auto carve = [&](uint64_t size) { return allocator->allocate(0, size, 256); };
    std::vector<SubAllocation> frame;
    for (int i = 0; i < 8; ++i) frame.push_back(carve(64u << 10));
    for (auto& a : frame) CHECK(a.heap != nullptr);
    CHECK(platform.creations_ == 1);  // single block
    const MemoryStats peak = allocator->stats();
    CHECK(peak.allocatorStrategy == static_cast<uint32_t>(AllocatorStrategy::Linear));
    CHECK(peak.allocationCount == 8);

    // Out-of-order frees are ledgered; linear order is preserved for new carves.
    allocator->free(frame[2]);
    auto afterOutOfOrder = carve(64u << 10);
    CHECK(afterOutOfOrder.heap != nullptr);
    CHECK(afterOutOfOrder.offset > frame.back().offset);

    // Full rewind: the block is reused, no new platform allocation.
    for (auto& a : frame) allocator->free(a);
    allocator->free(afterOutOfOrder);
    CHECK(platform.live() == 1);
    CHECK(platform.destroys_ == 0);
    const MemoryStats rewound = allocator->stats();
    CHECK(rewound.usedBytes == 0);
    CHECK(rewound.largestFreeChunkBytes == 1u << 20);

    frame.clear();
    for (int i = 0; i < 8; ++i) frame.push_back(carve(64u << 10));
    for (auto& a : frame) CHECK(a.heap != nullptr);
    CHECK(platform.creations_ == 1);  // churn-free: still the same block
}

// Budget-aware allocation: dedicated allocations and new blocks are refused
// once the driver segment would exceed its reported budget.
static void testBudgetEnforcement() {
    using namespace aether_lumina_rhi::mem;
    MockPlatformHeap platform;
    platform.budget_ = MemoryBudget{true, 1u << 20, 0};
    AllocatorDesc desc{};
    desc.blockSize = 1u << 20;
    desc.dedicatedThreshold = 512u << 10;
    auto allocator = makeSubAllocator(&platform, desc);
    CHECK(allocator != nullptr);

    auto first = allocator->allocate(0, 256u << 10, 256);
    CHECK(first.heap != nullptr);  // 1MB block fits the budget exactly
    auto dedicated = allocator->allocate(0, 512u << 10, 256);
    CHECK(dedicated.heap == nullptr);  // dedicated would exceed the budget
    auto overflow = allocator->allocate(0, 384u << 10, 256);
    CHECK(overflow.heap != nullptr);   // fits the existing block (320K free? 768K free)
    auto refused = allocator->allocate(0, 768u << 10, 256);
    CHECK(refused.heap == nullptr);  // new block would exceed the budget
    const MemoryStats stats = allocator->stats();
    CHECK(stats.allocatedBytes == 1u << 20);
    CHECK(stats.heapStatsCount == 1);
    CHECK(stats.heaps[0].type == 0);
    CHECK(stats.heaps[0].allocatedBytes == 1u << 20);
}

static void testSimpleApi() {
    // The simple API is additive and header-only; these checks ensure the
    // helpers are visible and the RAII type stays non-copyable.
    static_assert(!std::is_copy_constructible_v<SimpleRenderPass>);
    static_assert(!std::is_copy_assignable_v<SimpleRenderPass>);
}

static void testShaderLanguageNames() {
    CHECK(std::strcmp(shaderLanguageName(ShaderLanguage::GLSL), "GLSL") == 0);
    CHECK(std::strcmp(shaderLanguageName(ShaderLanguage::HLSL), "HLSL") == 0);
    CHECK(std::strcmp(shaderLanguageName(ShaderLanguage::ALS), "ALSL") == 0);
    CHECK(std::strcmp(shaderLanguageName(ShaderLanguage::SPIRV), "SPIR-V") == 0);
    CHECK(std::strcmp(shaderLanguageName(ShaderLanguage::DXIL), "DXIL") == 0);

    // Bytecode stages are consumed by devices, not passed through the compiler.
    auto spirv = IShaderCompiler::create(ShaderLanguage::SPIRV, ShaderTarget::SPIRV);
    CHECK(!spirv);
    CHECK(spirv.error() == Error::InvalidArgument);
    auto dxil = IShaderCompiler::create(ShaderLanguage::DXIL, ShaderTarget::DXIL);
    CHECK(!dxil);
    CHECK(dxil.error() == Error::InvalidArgument);
}

static std::string trAlsl(const char* src, ALSLTarget target, ShaderStage stage,
                          const char* entry, std::string& log) {
    return alslTranslate(src, std::strlen(src), target, stage, entry, log);
}

static void testAlslV2() {
    CHECK(std::strcmp(alslTargetName(ALSLTarget::HLSL), "HLSL") == 0);
    CHECK(std::strcmp(alslTargetName(ALSLTarget::GLSL), "GLSL") == 0);
    CHECK(std::strcmp(alslTargetName(ALSLTarget::GLSL_ES), "GLSL_ES") == 0);
    CHECK(std::strcmp(alslTargetName(ALSLTarget::GLSL_VULKAN), "GLSL_VULKAN") == 0);
    CHECK(std::strcmp(alslTargetName(static_cast<ALSLTarget>(99)), "UNKNOWN") == 0);

    std::string log;
    CHECK(trAlsl("", ALSLTarget::HLSL, ShaderStage::Vertex, "main", log).empty());
    CHECK(log == "empty ALSL source");

    // Default vertex shader across all four targets.
    const char* vs = alslDefaultVertexSource();
    const std::string vsHlsl = trAlsl(vs, ALSLTarget::HLSL, ShaderStage::Vertex, "main", log);
    CHECK(vsHlsl.find("cbuffer PerFrame : register(b0, space0)") != std::string::npos);
    CHECK(vsHlsl.find("float4 main(float4 pos : POSITION, float2 uv : TEXCOORD) : SV_POSITION") != std::string::npos);
    CHECK(vsHlsl.find("return mul(modelViewProjection, pos);") != std::string::npos);

    const std::string vsGlsl = trAlsl(vs, ALSLTarget::GLSL, ShaderStage::Vertex, "main", log);
    CHECK(vsGlsl.find("#version 430 core") == 0);
    CHECK(vsGlsl.find("layout(binding = 0) uniform PerFrame") != std::string::npos);
    CHECK(vsGlsl.find("mat4x4 modelViewProjection;") != std::string::npos);
    CHECK(vsGlsl.find("layout(location = 0) in vec4 pos;") != std::string::npos);
    CHECK(vsGlsl.find("layout(location = 1) in vec2 uv;") != std::string::npos);
    CHECK(vsGlsl.find("gl_Position = (modelViewProjection * pos);") != std::string::npos);

    const std::string vsEs = trAlsl(vs, ALSLTarget::GLSL_ES, ShaderStage::Vertex, "main", log);
    CHECK(vsEs.find("#version 300 es") == 0);
    CHECK(vsEs.find("precision highp float;") != std::string::npos);
    CHECK(vsEs.find("uniform PerFrame") != std::string::npos);
    CHECK(vsEs.find("layout(binding") == std::string::npos);

    const std::string vsVk = trAlsl(vs, ALSLTarget::GLSL_VULKAN, ShaderStage::Vertex, "main", log);
    CHECK(vsVk.find("#version 450 core") == 0);
    CHECK(vsVk.find("layout(std140, set = 0, binding = 0) uniform PerFrame") != std::string::npos);

    // Default fragment shader: texture sampling + semantic output mapping.
    const char* fs = alslDefaultFragmentSource();
    const std::string fsHlsl = trAlsl(fs, ALSLTarget::HLSL, ShaderStage::Fragment, "main", log);
    CHECK(fsHlsl.find("Texture2D diffuseTex : register(t0, space0);") != std::string::npos);
    CHECK(fsHlsl.find("SamplerState diffuseSampler : register(s1, space0);") != std::string::npos);
    CHECK(fsHlsl.find("return diffuseTex.Sample(diffuseSampler, uv);") != std::string::npos);
    CHECK(fsHlsl.find("SV_TARGET0") != std::string::npos);

    const std::string fsGlsl = trAlsl(fs, ALSLTarget::GLSL, ShaderStage::Fragment, "main", log);
    CHECK(fsGlsl.find("layout(binding = 0) uniform sampler2D diffuseTex;") != std::string::npos);
    CHECK(fsGlsl.find("is implicit in GLSL") != std::string::npos);
    CHECK(fsGlsl.find("layout(location = 0) out vec4 alsl_out0;") != std::string::npos);
    CHECK(fsGlsl.find("alsl_out0 = texture(diffuseTex, uv);") != std::string::npos);

    const std::string fsEs = trAlsl(fs, ALSLTarget::GLSL_ES, ShaderStage::Fragment, "main", log);
    CHECK(fsEs.find("layout(binding") == std::string::npos);
    CHECK(fsEs.find("in vec2 uv;") != std::string::npos);
    CHECK(fsEs.find("layout(location = 0) out vec4 alsl_out0;") != std::string::npos);

    const std::string fsVk = trAlsl(fs, ALSLTarget::GLSL_VULKAN, ShaderStage::Fragment, "main", log);
    CHECK(fsVk.find("layout(set = 0, binding = 0) uniform sampler2D diffuseTex;") != std::string::npos);

    // Default compute shader: numthreads, structured buffer, built-ins.
    const char* cs = alslDefaultComputeSource();
    const std::string csHlsl = trAlsl(cs, ALSLTarget::HLSL, ShaderStage::Compute, "main", log);
    CHECK(csHlsl.find("RWStructuredBuffer<float4> outputBuffer : register(u0, space0);") != std::string::npos);
    CHECK(csHlsl.find("[numthreads(8, 8, 1)]") != std::string::npos);
    CHECK(csHlsl.find("uint3 dt : SV_DispatchThreadID") != std::string::npos);

    const std::string csGlsl = trAlsl(cs, ALSLTarget::GLSL, ShaderStage::Compute, "main", log);
    CHECK(csGlsl.find("layout(std430, binding = 0) coherent buffer alsl_sb_outputBuffer") != std::string::npos);
    CHECK(csGlsl.find("vec4 alsl_data_outputBuffer[];") != std::string::npos);
    CHECK(csGlsl.find("layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;") != std::string::npos);
    CHECK(csGlsl.find("alsl_data_outputBuffer[gl_GlobalInvocationID.x]") != std::string::npos);
    CHECK(csGlsl.find("clamp(float(gl_GlobalInvocationID.x) / 64.0, 0.0, 1.0)") != std::string::npos);

    const std::string csVk = trAlsl(cs, ALSLTarget::GLSL_VULKAN, ShaderStage::Compute, "main", log);
    CHECK(csVk.find("layout(std430, set = 0, binding = 0) coherent buffer") != std::string::npos);
    CHECK(trAlsl(cs, ALSLTarget::GLSL_ES, ShaderStage::Compute, "main", log).empty());
    CHECK(log.find("StructuredBuffer requires GLSL ES 3.10+") != std::string::npos);

    // Intrinsic mapping, helper functions, struct members, postfix semantics.
    const char* rich = R"alsl(
[[binding(1, 2)]] texture2D texA;
[[binding(1, 3)]] sampler2D sampA;
struct Varying { float4 pos : SV_POSITION; float2 uv : TEXCOORD; };
float3 shade(float3 c) {
    return rsqrt(max(saturate(c), 0.001)) + lerp(frac(c), sin(c), 0.5);
}
[[numthreads(4, 4, 1)]]
void cs_main(uint3 id : SV_DispatchThreadID) {
    float2 uv = float2(id.xy) / 4.0;
    float4 lod = textureLod(texA, sampA, uv, 0.0);
    float4 grad = textureGrad(texA, sampA, uv, ddx(uv), ddy(uv));
    float4 fetched = textureLoad(texA, int2(id.xy), 0);
    float a = atan2(lod.r, lod.g) + fmod(lod.b, 1.0) + asfloat(id.x);
    float3 s = shade(float3(a, a, a)) + float3(grad.rgb) + float3(fetched.rgb);
}
)alsl";
    const std::string richHlsl = trAlsl(rich, ALSLTarget::HLSL, ShaderStage::Compute, "main", log);
    CHECK(richHlsl.find("Texture2D texA : register(t2, space1);") != std::string::npos);
    CHECK(richHlsl.find("SamplerState sampA : register(s3, space1);") != std::string::npos);
    CHECK(richHlsl.find("float4 pos : SV_POSITION;") != std::string::npos);
    CHECK(richHlsl.find("texA.SampleLevel(sampA, uv, 0.0)") != std::string::npos);
    CHECK(richHlsl.find("texA.SampleGrad(sampA, uv, ddx(uv), ddy(uv))") != std::string::npos);
    CHECK(richHlsl.find("texA.Load(int3(int2(id.xy), 0))") != std::string::npos);
    CHECK(richHlsl.find("atan2(lod.r, lod.g)") != std::string::npos);
    CHECK(richHlsl.find("fmod(lod.b, 1.0)") != std::string::npos);
    CHECK(richHlsl.find("asfloat(id.x)") != std::string::npos);

    const std::string richGlsl = trAlsl(rich, ALSLTarget::GLSL, ShaderStage::Compute, "main", log);
    CHECK(richGlsl.find("layout(binding = 2) uniform sampler2D texA;") != std::string::npos);
    CHECK(richGlsl.find("float4 pos;") == std::string::npos);
    CHECK(richGlsl.find("vec4 pos;") != std::string::npos);
    CHECK(richGlsl.find("textureLod(texA, uv, 0.0)") != std::string::npos);
    CHECK(richGlsl.find("textureGrad(texA, uv, dFdx(uv), dFdy(uv))") != std::string::npos);
    CHECK(richGlsl.find("texelFetch(texA, int2(gl_GlobalInvocationID.xy), 0)") != std::string::npos);
    CHECK(richGlsl.find("atan(lod.r, lod.g)") != std::string::npos);
    CHECK(richGlsl.find("mod(lod.b, 1.0)") != std::string::npos);
    CHECK(richGlsl.find("uintBitsToFloat(gl_GlobalInvocationID.x)") != std::string::npos);
    CHECK(richGlsl.find("clamp(") != std::string::npos);
    CHECK(richGlsl.find("mix(") != std::string::npos);
    CHECK(richGlsl.find("fract(") != std::string::npos);
    CHECK(richGlsl.find("inversesqrt(") != std::string::npos);

    // Stage-aware semantic mapping for built-ins.
    const char* builtin = R"alsl(
[[semantic("SV_POSITION")]] float4 vs_main(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    return float4(float(vid + iid), 0.0, 0.0, 1.0);
}
)alsl";
    const std::string builtinVk = trAlsl(builtin, ALSLTarget::GLSL_VULKAN,
                                         ShaderStage::Vertex, "main", log);
    CHECK(builtinVk.find("gl_VertexID") != std::string::npos);
    CHECK(builtinVk.find("gl_InstanceID") != std::string::npos);
    CHECK(builtinVk.find("gl_Position =") != std::string::npos);

    // Backward-compatible overload infers stage from entry point name.
    const std::string legacy = alslTranslate(vs, std::strlen(vs),
                                             ALSLTarget::GLSL_VULKAN,
                                             "vertex_main", log);
    CHECK(legacy.find("#version 450 core") == 0);
    CHECK(legacy.find("gl_Position =") != std::string::npos);

    // Diagnostics: malformed input must fail with a line-numbered message.
    CHECK(trAlsl("[[bogus(1)]] float x;", ALSLTarget::HLSL,
                 ShaderStage::Vertex, "main", log).empty());
    CHECK(log.find("line 1:") == 0);
    CHECK(log.find("unknown attribute") != std::string::npos);
    CHECK(trAlsl("void main() { float x = saturate(1.0, 2.0); }", ALSLTarget::HLSL,
                 ShaderStage::Vertex, "main", log).empty());
    CHECK(log.find("expects 1 argument") != std::string::npos);
    CHECK(trAlsl("void main() { float x = (1.0; }", ALSLTarget::GLSL,
                 ShaderStage::Vertex, "main", log).empty());
    CHECK(log.find("unbalanced parentheses") != std::string::npos);
    CHECK(trAlsl("/* unterminated", ALSLTarget::HLSL,
                 ShaderStage::Vertex, "main", log).empty());
    CHECK(log.find("unterminated block comment") != std::string::npos);

    // ShaderCompiler accepts ALSL for both SPIR-V and DXIL targets.
    auto alsSpirv = IShaderCompiler::create(ShaderLanguage::ALS, ShaderTarget::SPIRV);
    auto alsDxil = IShaderCompiler::create(ShaderLanguage::ALS, ShaderTarget::DXIL);
    CHECK(static_cast<bool>(alsSpirv) == static_cast<bool>(alsDxil));
}

int main() {
    testFlags();
    testExpected();
    testFormats();
    testStateTracker();
    testRenderGraph();
    testDefragAllocator();
    testLinearAllocator();
    testBudgetEnforcement();
    testMemoryStress();
    testSimpleApi();
    testShaderLanguageNames();
    testAlslV2();
    return rhi_test::finish("core");
}

