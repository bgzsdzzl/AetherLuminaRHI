// Copyright (c) 2026 bgzsdzzl
// Core types, flags, result handling, logging and math helpers.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// ---------------------------------------------------------------------------
// Platform / export macros
// ---------------------------------------------------------------------------
#if defined(_WIN32) || defined(_WIN64)
#define RHI_PLATFORM_WINDOWS 1
#else
#define RHI_PLATFORM_WINDOWS 0
#endif

#if defined(RHI_SHARED) && defined(RHI_BUILD_DLL)
#if RHI_PLATFORM_WINDOWS
#define RHI_API __declspec(dllexport)
#else
#define RHI_API __attribute__((visibility("default")))
#endif
#elif defined(RHI_SHARED)
#if RHI_PLATFORM_WINDOWS
#define RHI_API __declspec(dllimport)
#else
#define RHI_API __attribute__((visibility("default")))
#endif
#else
#define RHI_API
#endif

#define RHI_VERSION_MAJOR 0
#define RHI_VERSION_MINOR 3
#define RHI_VERSION_PATCH 0
#define RHI_VERSION_STRING "0.3.0"

// ---------------------------------------------------------------------------
// Strongly typed flags
// ---------------------------------------------------------------------------
namespace aether_lumina_rhi {

template <class E>
class Flags {
public:
    using Enum = E;
    constexpr Flags() noexcept = default;
    constexpr Flags(E e) noexcept : bits_(static_cast<uint32_t>(e)) {}
    constexpr explicit Flags(uint32_t raw) noexcept : bits_(raw) {}

    constexpr Flags operator|(E e) const noexcept { return Flags(bits_ | static_cast<uint32_t>(e)); }
    constexpr Flags operator|(Flags o) const noexcept { return Flags(bits_ | o.bits_); }
    constexpr Flags operator&(E e) const noexcept { return Flags(bits_ & static_cast<uint32_t>(e)); }
    constexpr Flags operator&(Flags o) const noexcept { return Flags(bits_ & o.bits_); }
    constexpr Flags operator^(E e) const noexcept { return Flags(bits_ ^ static_cast<uint32_t>(e)); }
    constexpr Flags operator~(void) const noexcept { return Flags(~bits_); }

    constexpr Flags& operator|=(E e) noexcept { bits_ |= static_cast<uint32_t>(e); return *this; }
    constexpr Flags& operator|=(Flags o) noexcept { bits_ |= o.bits_; return *this; }
    constexpr Flags& operator&=(Flags o) noexcept { bits_ &= o.bits_; return *this; }

    constexpr bool has(E e) const noexcept { return (bits_ & static_cast<uint32_t>(e)) != 0; }
    constexpr bool hasAll(Flags o) const noexcept { return (bits_ & o.bits_) == o.bits_; }
    constexpr bool hasAny(Flags o) const noexcept { return (bits_ & o.bits_) != 0; }
    constexpr bool empty() const noexcept { return bits_ == 0; }
    constexpr uint32_t raw() const noexcept { return bits_; }
    constexpr explicit operator bool() const noexcept { return bits_ != 0; }

private:
    uint32_t bits_ = 0;
};

template <class E>
constexpr Flags<E> operator|(E a, E b) noexcept { return Flags<E>(a) | b; }
template <class E>
constexpr Flags<E> operator|(E a, Flags<E> b) noexcept { return b | a; }
template <class E>
constexpr Flags<E> operator&(E a, E b) noexcept { return Flags<E>(a) & b; }
template <class E>
constexpr Flags<E> operator&(E a, Flags<E> b) noexcept { return b & a; }

// ---------------------------------------------------------------------------
// Error / Expected
// ---------------------------------------------------------------------------
enum class Error : uint32_t {
    None = 0,
    InvalidArgument,
    OutOfMemory,
    NotSupported,
    InitializationFailed,
    DeviceLost,
    OutOfDate,
    Timeout,
    ShaderCompilationFailed,
    ValidationFailed,
    Unknown,
};

RHI_API const char* errorToString(Error e) noexcept;

struct Unexpected {
    Error error;
};
constexpr Unexpected unexpected(Error e) noexcept { return Unexpected{e}; }

template <class T>
class Expected {
public:
    Expected() noexcept = default;
    Expected(T value) noexcept : value_(std::move(value)) {}
    Expected(Unexpected u) noexcept : error_(u.error) {}
    
    template <class U, class = std::enable_if_t<std::is_convertible_v<U, T> && !std::is_same_v<std::decay_t<U>, Unexpected>>>
    Expected(U&& value) noexcept : value_(std::forward<U>(value)) {}

    bool hasValue() const noexcept { return value_.has_value(); }
    explicit operator bool() const noexcept { return hasValue(); }
    T& value() & { return *value_; }
    const T& value() const& { return *value_; }
    T&& value() && { return std::move(*value_); }
    T valueOr(T fallback) const { return value_ ? *value_ : std::move(fallback); }
    Error error() const noexcept { return error_; }

private:
    std::optional<T> value_;
    Error error_ = Error::None;
};

template <>
class Expected<void> {
public:
    Expected() noexcept = default;
    Expected(Unexpected u) noexcept : error_(u.error) {}

    bool hasValue() const noexcept { return error_ == Error::None; }
    explicit operator bool() const noexcept { return hasValue(); }
    Error error() const noexcept { return error_; }

private:
    Error error_ = Error::None;
};

// ---------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------
enum class Severity : uint32_t { Trace = 0, Debug, Info, Warning, Error, Fatal };
RHI_API const char* severityToString(Severity s) noexcept;
using LogSink = std::function<void(Severity, const char*, std::string_view)>;
RHI_API void setLogSink(LogSink sink);
RHI_API void logMessage(Severity severity, const char* category, std::string_view message);

inline void logFatal(const char* msg) { logMessage(Severity::Fatal, "aether_lumina_rhi", msg); }

namespace detail {
template <class... Args>
inline std::string stringify(Args&&... args) {
    std::ostringstream stream;
    (stream << ... << std::forward<Args>(args));
    return stream.str();
}
}  // namespace detail

#define RHI_LOG_DETAIL(sev, cat, ...) \
    ::aether_lumina_rhi::logMessage(::aether_lumina_rhi::Severity::sev, cat, ::aether_lumina_rhi::detail::stringify(__VA_ARGS__))

#define RHI_TRACE(cat, ...) RHI_LOG_DETAIL(Trace, cat, __VA_ARGS__)
#define RHI_DEBUG(cat, ...) RHI_LOG_DETAIL(Debug, cat, __VA_ARGS__)
#define RHI_INFO(cat, ...) RHI_LOG_DETAIL(Info, cat, __VA_ARGS__)
#define RHI_WARN(cat, ...) RHI_LOG_DETAIL(Warning, cat, __VA_ARGS__)
#define RHI_ERROR(cat, ...) RHI_LOG_DETAIL(Error, cat, __VA_ARGS__)

#if defined(RHI_ENABLE_ASSERTIONS)
#define RHI_ASSERT(cond)                                                                 \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::ostringstream _s;                                                        \
            _s << "Assertion failed: " #cond " at " << __FILE__ << ":" << __LINE__;       \
            ::aether_lumina_rhi::logFatal(_s.str().c_str());                                            \
            std::abort();                                                                 \
        }                                                                                \
    } while (false)
#else
#define RHI_ASSERT(cond) ((void)0)
#endif

// ---------------------------------------------------------------------------
// Small math / geometry types
// ---------------------------------------------------------------------------
struct Extent2D {
    uint32_t width = 0;
    uint32_t height = 0;
    bool operator==(const Extent2D& o) const noexcept { return width == o.width && height == o.height; }
};
struct Extent3D {
    uint32_t width = 1, height = 1, depth = 1;
};
struct Offset2D {
    int32_t x = 0, y = 0;
};
struct Offset3D {
    int32_t x = 0, y = 0, z = 0;
};
struct Rect2D {
    Offset2D offset{};
    Extent2D extent{};
};
struct Viewport {
    float x = 0.f, y = 0.f, width = 1.f, height = 1.f;
    float minDepth = 0.f, maxDepth = 1.f;
};
struct Color4f {
    float r = 0.f, g = 0.f, b = 0.f, a = 1.f;
};

inline size_t hashCombine(size_t seed, size_t value) noexcept {
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

// ---------------------------------------------------------------------------
// Enumerations
// ---------------------------------------------------------------------------
enum class Format : uint32_t {
    Undefined = 0,
    R8Unorm, R8Snorm, R8Uint, R8Sint,
    RG8Unorm, RG8Snorm, RG8Uint, RG8Sint,
    RGBA8Unorm, RGBA8UnormSrgb, RGBA8Snorm, RGBA8Uint, RGBA8Sint,
    BGRA8Unorm, BGRA8UnormSrgb,
    RGB10A2Unorm,
    R16Unorm, R16Snorm, R16Uint, R16Sint, R16Float,
    RG16Unorm, RG16Snorm, RG16Uint, RG16Sint, RG16Float,
    RGBA16Unorm, RGBA16Snorm, RGBA16Uint, RGBA16Sint, RGBA16Float,
    R32Uint, R32Sint, R32Float,
    RG32Uint, RG32Sint, RG32Float,
    RGB32Uint, RGB32Sint, RGB32Float,
    RGBA32Uint, RGBA32Sint, RGBA32Float,
    D16Unorm, D32Float, D24UnormS8Uint, D32FloatS8Uint, S8Uint,
    Count,
};

enum class BufferUsage : uint32_t {
    None = 0,
    TransferSrc = 1u << 0,
    TransferDst = 1u << 1,
    Uniform = 1u << 2,
    Storage = 1u << 3,
    Vertex = 1u << 4,
    Index = 1u << 5,
    Indirect = 1u << 6,
    QueryResolve = 1u << 7,
    AccelerationStructureBuildInput = 1u << 8,
    AccelerationStructureStorage = 1u << 9,
    ShaderBindingTable = 1u << 10,
};

enum class MemoryUsage : uint32_t { GpuOnly, CpuToGpu, GpuToCpu };

enum class ImageUsage : uint32_t {
    None = 0,
    TransferSrc = 1u << 0,
    TransferDst = 1u << 1,
    Sampled = 1u << 2,
    Storage = 1u << 3,
    ColorAttachment = 1u << 4,
    DepthStencilAttachment = 1u << 5,
    InputAttachment = 1u << 6,
};

enum class TextureType : uint32_t { Texture1D, Texture2D, Texture3D };
enum class TextureAspect : uint32_t { Color = 1u << 0, Depth = 1u << 1, Stencil = 1u << 2, DepthStencil = Depth | Stencil };
enum class SampleCount : uint32_t { X1 = 1, X2 = 2, X4 = 4, X8 = 8, X16 = 16 };

enum class ImageLayout : uint32_t {
    Undefined, General, ColorAttachment, DepthStencilAttachment,
    ShaderReadOnly, TransferSrc, TransferDst, DepthStencilReadOnly, Present,
};

enum class ShaderStage : uint32_t {
    None = 0,
    Vertex = 1u << 0,
    Fragment = 1u << 1,
    Compute = 1u << 2,
    RayGeneration = 1u << 3,
    Miss = 1u << 4,
    ClosestHit = 1u << 5,
    AnyHit = 1u << 6,
    Intersection = 1u << 7,
    Callable = 1u << 8,
};

enum class PipelineStage : uint32_t {
    None = 0,
    TopOfPipe = 1u << 0,
    Transfer = 1u << 1,
    VertexInput = 1u << 2,
    VertexShader = 1u << 3,
    FragmentShader = 1u << 4,
    EarlyFragmentTests = 1u << 5,
    LateFragmentTests = 1u << 6,
    ColorAttachmentOutput = 1u << 7,
    ComputeShader = 1u << 8,
    BottomOfPipe = 1u << 9,
    Host = 1u << 10,
    RayTracingShader = 1u << 11,
    AccelerationStructureBuild = 1u << 12,
};

enum class Access : uint32_t {
    None = 0,
    IndirectCommandRead = 1u << 0,
    IndexRead = 1u << 1,
    VertexAttributeRead = 1u << 2,
    UniformRead = 1u << 3,
    InputAttachmentRead = 1u << 4,
    ShaderRead = 1u << 5,
    ShaderWrite = 1u << 6,
    ColorAttachmentRead = 1u << 7,
    ColorAttachmentWrite = 1u << 8,
    DepthStencilAttachmentRead = 1u << 9,
    DepthStencilAttachmentWrite = 1u << 10,
    TransferRead = 1u << 11,
    TransferWrite = 1u << 12,
    HostRead = 1u << 13,
    HostWrite = 1u << 14,
    MemoryRead = 1u << 15,
    MemoryWrite = 1u << 16,
    AccelerationStructureRead = 1u << 17,
    AccelerationStructureWrite = 1u << 18,
};

enum class Filter : uint32_t { Nearest, Linear };
enum class AddressMode : uint32_t { Repeat, MirroredRepeat, ClampToEdge, ClampToBorder };
enum class CompareOp : uint32_t {
    Never, Less, Equal, LessEqual, Greater, NotEqual, GreaterEqual, Always
};
enum class SamplerMipmapMode : uint32_t { Nearest, Linear };
enum class BorderColor : uint32_t { FloatTransparentBlack, FloatOpaqueBlack, FloatOpaqueWhite };

enum class DescriptorType : uint32_t {
    UniformBuffer, StorageBuffer, UniformBufferDynamic, StorageBufferDynamic,
    SampledImage, StorageImage, Sampler, CombinedImageSampler, AccelerationStructure,
};

enum class PrimitiveTopology : uint32_t {
    PointList, LineList, LineStrip, TriangleList, TriangleStrip,
    LineListWithAdjacency, LineStripWithAdjacency,
    TriangleListWithAdjacency, TriangleStripWithAdjacency, PatchList,
};
enum class VertexInputRate : uint32_t { Vertex, Instance };
enum class CullMode : uint32_t { None, Front, Back, FrontAndBack };
enum class FrontFace : uint32_t { CounterClockwise, Clockwise };
enum class FillMode : uint32_t { Solid, Wireframe, Points };
enum class BlendFactor : uint32_t {
    Zero, One, SrcColor, OneMinusSrcColor, DstColor, OneMinusDstColor,
    SrcAlpha, OneMinusSrcAlpha, DstAlpha, OneMinusDstAlpha,
    ConstantColor, OneMinusConstantColor,
};
enum class BlendOp : uint32_t { Add, Subtract, ReverseSubtract, Min, Max };
enum class ColorComponent : uint32_t {
    None = 0,
    R = 1u << 0, G = 1u << 1, B = 1u << 2, A = 1u << 3,
    All = R | G | B | A,
};
enum class StencilOp : uint32_t { Keep, Zero, Replace, IncrementSaturate, DecrementSaturate, Invert };
enum class IndexType : uint32_t { Uint16, Uint32 };
enum class DynamicState : uint32_t {
    None = 0,
    Viewport = 1u << 0,
    Scissor = 1u << 1,
    LineWidth = 1u << 2,
    DepthBias = 1u << 3,
    BlendConstants = 1u << 4,
};
enum class AttachmentLoadOp : uint32_t { Load, Clear, DontCare };
enum class AttachmentStoreOp : uint32_t { Store, DontCare };
enum class QueueType : uint32_t { Graphics, Compute, Transfer };
enum class QueryType : uint32_t { Timestamp, Occlusion };
enum class PresentMode : uint32_t { Immediate, Mailbox, Fifo, FifoRelaxed };

// ---------------------------------------------------------------------------
// Format helpers
// ---------------------------------------------------------------------------
RHI_API uint32_t formatBlockSize(Format f) noexcept;
RHI_API uint32_t formatChannelCount(Format f) noexcept;
RHI_API uint32_t formatBitsPerBlock(Format f) noexcept;
RHI_API bool formatIsDepth(Format f) noexcept;
RHI_API bool formatIsStencil(Format f) noexcept;
RHI_API bool formatIsDepthStencil(Format f) noexcept;
RHI_API bool formatIsSRGB(Format f) noexcept;
RHI_API const char* formatToString(Format f) noexcept;

}  // namespace aether_lumina_rhi

