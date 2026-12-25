// Copyright (c) 2026 bgzsdzzl
// Acceleration structures (BLAS / TLAS) and Shader Binding Table for ray tracing.
#pragma once

#include "Resources.h"

namespace aether_lumina_rhi {

class IRayTracingPipeline;

enum class BuildAccelerationStructureFlags : uint32_t {
    None = 0,
    AllowUpdate = 1u << 0,
    PreferFastBuild = 1u << 1,
    PreferFastTrace = 1u << 2,
    AllowCompaction = 1u << 3,
    MinimizeMemory = 1u << 4,
};
using BuildFlagsT = Flags<BuildAccelerationStructureFlags>;

enum class BuildGeometryFlags : uint32_t {
    None = 0,
    Opaque = 1u << 0,
    NoDuplicateAnyHitInvocation = 1u << 1,
    TriangleFacingCullDisable = 1u << 2,
    TriangleFrontCounterclockwise = 1u << 3,
};
using BuildGeometryFlagsT = Flags<BuildGeometryFlags>;

enum class InstanceFlags : uint32_t {
    None = 0,
    TriangleFacingCullDisable = 1u << 0,
    TriangleFrontCounterclockwise = 1u << 1,
    ForceOpaque = 1u << 2,
    ForceNonOpaque = 1u << 3,
};
using InstanceFlagsT = Flags<InstanceFlags>;

enum class BuildAccelerationStructureType : uint32_t { BottomLevel, TopLevel };
enum class GeometryType : uint32_t { Triangles, AABBs };

struct TriangleGeometryDesc {
    IBuffer* vertexBuffer = nullptr;
    uint64_t vertexOffset = 0;
    uint32_t vertexCount = 0;
    uint32_t vertexStride = sizeof(float) * 3;
    Format vertexFormat = Format::RGB32Float;
    IBuffer* indexBuffer = nullptr;
    uint64_t indexOffset = 0;
    uint32_t indexCount = 0;
    IndexType indexType = IndexType::Uint32;
    IBuffer* transformBuffer = nullptr;
    uint64_t transformOffset = 0;
};

struct AABBGeometryDesc {
    IBuffer* buffer = nullptr;
    uint64_t offset = 0;
    uint32_t count = 0;
    uint32_t stride = sizeof(float) * 6;
};

struct BuildGeometryDesc {
    GeometryType type = GeometryType::Triangles;
    TriangleGeometryDesc triangles{};
    AABBGeometryDesc aabbs{};
    BuildGeometryFlagsT flags = BuildGeometryFlags::None;
};

struct BLASDesc {
    std::vector<BuildGeometryDesc> geometries;
    BuildFlagsT buildFlags = BuildAccelerationStructureFlags::None;
    const char* name = nullptr;
};

struct TLASInstanceDesc {
    IAccelerationStructure* blas = nullptr;
    uint32_t instanceIndex = 0;
    uint32_t instanceContributionToHitGroupIndex = 0;
    uint32_t instanceMask = 0xFF;
    float transform[12] = {1.f, 0.f, 0.f, 0.f,
                           0.f, 1.f, 0.f, 0.f,
                           0.f, 0.f, 1.f, 0.f};
    InstanceFlagsT flags = InstanceFlags::None;
};

struct TLASDesc {
    std::vector<TLASInstanceDesc> instances;
    BuildFlagsT buildFlags = BuildAccelerationStructureFlags::None;
    const char* name = nullptr;
};

// When pipeline is null, size/shaderRecordStride describe a manually populated
// table. Otherwise records are initialized from pipeline shader-group handles.
struct ShaderBindingTableDesc {
    IRayTracingPipeline* pipeline = nullptr;
    uint32_t firstGroup = 0;
    uint32_t groupCount = 0;  // 0 = all remaining groups
    uint32_t recordDataSize = 0;
    const void* recordData = nullptr;  // groupCount consecutive payloads
    uint64_t size = 0;                 // manual mode only
    uint32_t shaderRecordStride = 0;   // optional explicit/manual stride
    const char* name = nullptr;
};

class IAccelerationStructure {
public:
    virtual ~IAccelerationStructure() = default;
    bool isTLAS() const noexcept { return type() == BuildAccelerationStructureType::TopLevel; }
    virtual BuildAccelerationStructureType type() const noexcept = 0;
    virtual uint64_t size() const noexcept = 0;
    virtual uint64_t scratchSize() const noexcept = 0;
    virtual uint64_t updateScratchSize() const noexcept = 0;
    virtual uint64_t deviceAddress() const noexcept = 0;
    virtual bool updateInstances(std::span<const TLASInstanceDesc> instances) noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;
};

class IShaderBindingTable {
public:
    virtual ~IShaderBindingTable() = default;
    virtual void* data() const noexcept = 0;
    virtual uint64_t size() const noexcept = 0;
    virtual uint32_t stride() const noexcept = 0;
    virtual uint64_t deviceAddress() const noexcept = 0;
    virtual void* nativeHandle() const noexcept = 0;
};

}  // namespace aether_lumina_rhi
