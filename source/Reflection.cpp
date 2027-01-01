// Copyright (c) 2026 bgzsdzzl
// Shader reflection: SPIR-V parser plus optional DXIL reflection through dxcompiler.
#include "aether_lumina_rhi/Reflection.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <wrl/client.h>
#define INITGUID
#include <dxc/dxcapi.h>
#include <d3d12shader.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#endif

#if defined(_WIN32)
using Microsoft::WRL::ComPtr;
#endif

namespace aether_lumina_rhi {
namespace {

// ---------------------------------------------------------------------------
// SPIR-V reflection
// ---------------------------------------------------------------------------
enum class SpirvType { Unknown, Scalar, Vector, Image, Sampler, SampledImage, Struct, Pointer };

struct SpirvTypeInfo {
    SpirvType kind = SpirvType::Unknown;
    uint32_t componentType = 0;
    uint32_t count = 0;
    uint32_t sampled = 0;
    uint32_t variableStorageClass = 0;
    bool isVariable = false;
    bool floatComponent = true;
};

struct SpirvModule {
    std::unordered_map<uint32_t, SpirvTypeInfo> types;
    std::unordered_map<uint32_t, uint32_t> bindings;
    std::unordered_map<uint32_t, uint32_t> sets;
    std::unordered_map<uint32_t, uint32_t> locations;
    std::unordered_map<uint32_t, std::string> names;
    std::unordered_map<uint32_t, bool> bufferBlocks;

    const SpirvTypeInfo& type(uint32_t id) const {
        static const SpirvTypeInfo empty{};
        auto it = types.find(id);
        return it == types.end() ? empty : it->second;
    }
    uint32_t decoration(const std::unordered_map<uint32_t, uint32_t>& map, uint32_t id) const {
        auto it = map.find(id);
        return it == map.end() ? 0 : it->second;
    }
};

bool parseSpirv(const uint8_t* data, size_t size, SpirvModule& module) {
    if (size < 20 || (data[0] != 0x03 && data[0] != 0x07)) return false;  // little-endian SPIR-V magic
    const auto* words = reinterpret_cast<const uint32_t*>(data);
    const size_t wordCount = size / 4;
    size_t offset = 5;  // skip header
    while (offset < wordCount) {
        const uint32_t first = words[offset];
        const uint32_t opcode = first & 0xFFFFu;
        const uint32_t count = first >> 16;
        if (count == 0 || offset + count > wordCount) return false;
        const uint32_t* operands = words + offset + 1;
        const uint32_t operandCount = count - 1;

        switch (opcode) {
            case 5: {  // OpName
                if (operandCount < 2) break;
                const uint32_t id = operands[0];
                const char* text = reinterpret_cast<const char*>(operands + 1);
                const size_t maxChars = (operandCount - 1) * 4;
                size_t length = 0;
                while (length < maxChars && text[length] != '\0') ++length;
                module.names[id] = std::string(text, length);
                break;
            }
            case 71: {  // OpDecorate
                if (operandCount < 2) break;
                const uint32_t id = operands[0];
                const uint32_t decoration = operands[1];
                if (decoration == 3 || decoration == 2) {  // BufferBlock / Block
                    module.bufferBlocks[id] = true;
                    break;
                }
                if (operandCount < 3) break;
                if (decoration == 30) module.locations[id] = operands[2];
                else if (decoration == 33) module.bindings[id] = operands[2];
                else if (decoration == 34) module.sets[id] = operands[2];
                break;
            }
            case 21:  // OpTypeInt
            case 22: {  // OpTypeFloat
                if (operandCount < 2) break;
                SpirvTypeInfo info{};
                info.kind = SpirvType::Scalar;
                info.floatComponent = opcode == 22;
                module.types[operands[0]] = info;  // result id is the first operand
                break;
            }
            case 23: {  // OpTypeVector
                if (operandCount < 3) break;
                SpirvTypeInfo info{};
                info.kind = SpirvType::Vector;
                info.componentType = operands[1];
                info.count = operands[2];
                info.floatComponent = module.type(operands[1]).floatComponent;
                module.types[operands[0]] = info;
                break;
            }
            case 25: {  // OpTypeImage
                if (operandCount < 8) break;
                SpirvTypeInfo info{};
                info.kind = SpirvType::Image;
                info.sampled = operands[6];
                module.types[operands[0]] = info;
                break;
            }
            case 26: {  // OpTypeSampler
                if (operandCount < 1) break;
                SpirvTypeInfo info{};
                info.kind = SpirvType::Sampler;
                module.types[operands[0]] = info;
                break;
            }
            case 27: {  // OpTypeSampledImage
                if (operandCount < 2) break;
                SpirvTypeInfo info{};
                info.kind = SpirvType::SampledImage;
                info.componentType = operands[1];
                module.types[operands[0]] = info;
                break;
            }
            case 30: {  // OpTypeStruct
                if (operandCount < 1) break;
                SpirvTypeInfo info{};
                info.kind = SpirvType::Struct;
                info.count = operandCount - 1;
                module.types[operands[0]] = info;
                break;
            }
            case 32: {  // OpTypePointer
                if (operandCount < 3) break;
                SpirvTypeInfo info{};
                info.kind = SpirvType::Pointer;
                info.componentType = operands[2];
                module.types[operands[0]] = info;
                break;
            }
            case 59: {  // OpVariable
                if (operandCount < 3) break;
                const uint32_t pointerType = operands[0];
                const uint32_t resultId = operands[1];
                const uint32_t storageClass = operands[2];
                // Store variable metadata under its result id as a synthetic pointer type.
                SpirvTypeInfo info = module.type(pointerType);
                info.isVariable = true;
                info.variableStorageClass = storageClass;
                module.types[resultId] = info;
                break;
            }
            default: break;
        }
        offset += count;
    }
    return true;
}

Format formatFromSpirv(const SpirvModule& module, uint32_t variableId, uint32_t componentType) {
    const SpirvTypeInfo& info = module.type(componentType);
    uint32_t components = 1;
    uint32_t elementType = componentType;
    if (info.kind == SpirvType::Vector) {
        components = info.count;
        elementType = info.componentType;
    }
    const bool floating = module.type(elementType).floatComponent;
    if (components == 1) return floating ? Format::R32Float : Format::R32Uint;
    if (components == 2) return floating ? Format::RG32Float : Format::RG32Uint;
    if (components == 3) return floating ? Format::RGB32Float : Format::RGB32Uint;
    (void)variableId;
    return floating ? Format::RGBA32Float : Format::RGBA32Uint;
}

DescriptorType descriptorFromSpirv(const SpirvModule& module, uint32_t pointee, uint32_t storageClass) {
    SpirvTypeInfo info = module.type(pointee);
    if (info.kind == SpirvType::SampledImage) info = module.type(info.componentType);
    if (info.kind == SpirvType::Image)
        return info.sampled == 2 ? DescriptorType::StorageImage : DescriptorType::CombinedImageSampler;
    if (info.kind == SpirvType::Sampler) return DescriptorType::Sampler;
    if (info.kind == SpirvType::Struct && module.bufferBlocks.count(pointee))
        return DescriptorType::StorageBuffer;
    return storageClass == 12 ? DescriptorType::StorageBuffer : DescriptorType::UniformBuffer;
}

bool reflectSpirv(const void* code, size_t size, ShaderStage stage, ShaderReflection& out) {
    SpirvModule module{};
    if (!parseSpirv(static_cast<const uint8_t*>(code), size, module)) return false;

    // OpVariable result ids are stored as synthetic pointer types with count = storage class.
    for (const auto& [id, info] : module.types) {
        if (!info.isVariable) continue;
        const uint32_t storageClass = info.variableStorageClass;
        const uint32_t pointee = info.componentType;
        if (storageClass != 0 && storageClass != 2 && storageClass != 12 && storageClass != 1) continue;
        if (storageClass == 1) {  // Input
            if (stage != ShaderStage::Vertex || module.locations.count(id) == 0) continue;
            VertexInputReflection input{};
            input.location = module.decoration(module.locations, id);
            input.format = formatFromSpirv(module, id, pointee);
            input.semanticName = "TEXCOORD";
            input.semanticIndex = input.location;
            auto nameIt = module.names.find(id);
            if (nameIt != module.names.end()) input.semanticName = "TEXCOORD";
            out.vertexInputs.push_back(std::move(input));
        } else {
            ShaderBindingReflection binding{};
            binding.binding = module.decoration(module.bindings, id);
            binding.set = module.decoration(module.sets, id);
            binding.type = descriptorFromSpirv(module, pointee, storageClass);
            binding.stages = stage;
            auto nameIt = module.names.find(id);
            if (nameIt != module.names.end()) binding.name = nameIt->second;
            out.bindings.push_back(std::move(binding));
        }
    }
    std::sort(out.bindings.begin(), out.bindings.end(), [](const auto& a, const auto& b) {
        return a.set != b.set ? a.set < b.set : a.binding < b.binding;
    });
    std::sort(out.vertexInputs.begin(), out.vertexInputs.end(), [](const auto& a, const auto& b) {
        return a.location < b.location;
    });
    return !out.bindings.empty() || !out.vertexInputs.empty();
}

#if defined(_WIN32)
// ---------------------------------------------------------------------------
// DXIL reflection through dxcompiler.dll (loaded dynamically)
// ---------------------------------------------------------------------------
bool reflectDxil(const void* code, size_t size, ShaderStage stage, ShaderReflection& out) {
    wchar_t sdkPath[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"VULKAN_SDK", sdkPath, MAX_PATH);
    const std::wstring libraryPath = (length && length < MAX_PATH - 20)
        ? std::wstring(sdkPath) + L"\\Bin\\dxcompiler.dll"
        : std::wstring(L"dxcompiler.dll");
    HMODULE library = LoadLibraryW(libraryPath.c_str());
    if (!library) library = LoadLibraryW(L"dxcompiler.dll");
    if (!library) return false;
    auto createInstance = reinterpret_cast<DxcCreateInstanceProc>(
        GetProcAddress(library, "DxcCreateInstance"));
    if (!createInstance) { return false; }

    // MinGW's dxcapi.h does not emit __uuidof(IDxcUtils); use the documented IID directly.
    static const GUID iidDxcUtils = {0x4605c4cb, 0x2019, 0x492a,
                                     {0xad, 0xa4, 0x65, 0xf2, 0x0b, 0xb7, 0xd6, 0x7f}};
    ComPtr<IDxcUtils> utils;
    if (FAILED(createInstance(CLSID_DxcUtils, iidDxcUtils,
                              reinterpret_cast<void**>(utils.GetAddressOf())))) {
        return false;
    }
    DxcBuffer buffer{code, size, 0};
    ComPtr<ID3D12ShaderReflection> reflection;
    const HRESULT result = utils->CreateReflection(&buffer, IID_PPV_ARGS(&reflection));
    if (FAILED(result)) {
        DxcBuffer legacy{};
        (void)legacy;
        return false;
    }

    D3D12_SHADER_DESC shaderDesc{};
    if (FAILED(reflection->GetDesc(&shaderDesc))) { return false; }
    const UINT bindingCount = shaderDesc.BoundResources;
    for (UINT i = 0; i < bindingCount; ++i) {
        D3D12_SHADER_INPUT_BIND_DESC desc{};
        if (FAILED(reflection->GetResourceBindingDesc(i, &desc))) continue;
        ShaderBindingReflection binding{};
        binding.name = desc.Name ? desc.Name : "";
        binding.binding = desc.BindPoint;
        binding.set = desc.Space;
        binding.count = desc.BindCount;
        binding.stages = stage;
        switch (desc.Type) {
            case D3D_SIT_CBUFFER: binding.type = DescriptorType::UniformBuffer; break;
            case D3D_SIT_STRUCTURED:
            case D3D_SIT_BYTEADDRESS:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS: binding.type = DescriptorType::StorageBuffer; break;
            case D3D_SIT_TEXTURE: binding.type = DescriptorType::SampledImage; break;
            case D3D_SIT_UAV_RWTYPED: binding.type = DescriptorType::StorageImage; break;
            case D3D_SIT_SAMPLER: binding.type = DescriptorType::Sampler; break;
            case D3D_SIT_RTACCELERATIONSTRUCTURE:
                binding.type = DescriptorType::AccelerationStructure;
                break;
            default: continue;
        }
        out.bindings.push_back(std::move(binding));
    }

    const UINT inputCount = shaderDesc.InputParameters;
    for (UINT i = 0; i < inputCount; ++i) {
        D3D12_SIGNATURE_PARAMETER_DESC desc{};
        if (FAILED(reflection->GetInputParameterDesc(i, &desc))) continue;
        VertexInputReflection input{};
        input.semanticName = desc.SemanticName ? desc.SemanticName : "TEXCOORD";
        input.semanticIndex = desc.SemanticIndex;
        input.location = desc.Register;
        const uint32_t components = desc.Mask == 0xf ? 4 : desc.Mask == 0x7 ? 3
                                  : desc.Mask == 0x3 ? 2 : 1;
        const bool floating = desc.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32;
        input.format = components == 1 ? (floating ? Format::R32Float : Format::R32Uint)
                     : components == 2 ? (floating ? Format::RG32Float : Format::RG32Uint)
                     : components == 3 ? (floating ? Format::RGB32Float : Format::RGB32Uint)
                                       : (floating ? Format::RGBA32Float : Format::RGBA32Uint);
        out.vertexInputs.push_back(std::move(input));
    }
    // The library stays loaded: the COM objects above release their vtables on destruction.
    return !out.bindings.empty() || !out.vertexInputs.empty();
}

// ---------------------------------------------------------------------------
// DXBC reflection through d3dcompiler_47.dll (classic HLSL shaders, D3D11)
// ---------------------------------------------------------------------------
bool reflectDxbc(const void* code, size_t size, ShaderStage stage, ShaderReflection& out) {
    using PD3DReflectFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, REFIID, void**);
    HMODULE library = GetModuleHandleW(L"d3dcompiler_47.dll");
    if (!library) library = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!library) return false;
    auto reflect = reinterpret_cast<PD3DReflectFn>(GetProcAddress(library, "D3DReflect"));
    if (!reflect) return false;
    ComPtr<ID3D11ShaderReflection> reflection;
    if (FAILED(reflect(code, size, IID_ID3D11ShaderReflection,
                       reinterpret_cast<void**>(reflection.GetAddressOf())))) {
        return false;
    }
    D3D11_SHADER_DESC shaderDesc{};
    if (FAILED(reflection->GetDesc(&shaderDesc))) return false;

    const UINT bindingCount = shaderDesc.BoundResources;
    for (UINT i = 0; i < bindingCount; ++i) {
        D3D11_SHADER_INPUT_BIND_DESC desc{};
        if (FAILED(reflection->GetResourceBindingDesc(i, &desc))) continue;
        ShaderBindingReflection binding{};
        binding.name = desc.Name ? desc.Name : "";
        binding.binding = desc.BindPoint;
        binding.set = 0;  // classic SM5.0 has no register spaces
        binding.count = desc.BindCount;
        binding.stages = stage;
        switch (desc.Type) {
            case D3D_SIT_CBUFFER: binding.type = DescriptorType::UniformBuffer; break;
            case D3D_SIT_STRUCTURED:
            case D3D_SIT_BYTEADDRESS:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS: binding.type = DescriptorType::StorageBuffer; break;
            case D3D_SIT_TEXTURE: binding.type = DescriptorType::SampledImage; break;
            case D3D_SIT_UAV_RWTYPED: binding.type = DescriptorType::StorageImage; break;
            case D3D_SIT_SAMPLER: binding.type = DescriptorType::Sampler; break;
            case D3D_SIT_RTACCELERATIONSTRUCTURE:
                binding.type = DescriptorType::AccelerationStructure;
                break;
            default: continue;
        }
        out.bindings.push_back(std::move(binding));
    }

    const UINT inputCount = shaderDesc.InputParameters;
    for (UINT i = 0; i < inputCount; ++i) {
        D3D11_SIGNATURE_PARAMETER_DESC desc{};
        if (FAILED(reflection->GetInputParameterDesc(i, &desc))) continue;
        if (desc.SystemValueType != D3D_NAME_UNDEFINED) continue;  // skip SV_* system values
        VertexInputReflection input{};
        input.semanticName = desc.SemanticName ? desc.SemanticName : "TEXCOORD";
        input.semanticIndex = desc.SemanticIndex;
        input.location = desc.Register;
        const uint32_t components = desc.Mask == 0xf ? 4 : desc.Mask == 0x7 ? 3
                                  : desc.Mask == 0x3 ? 2 : 1;
        input.format = components == 1
            ? (desc.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32 ? Format::R32Float
               : desc.ComponentType == D3D_REGISTER_COMPONENT_SINT32 ? Format::R32Sint
                                                                     : Format::R32Uint)
            : components == 2
            ? (desc.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32 ? Format::RG32Float
               : desc.ComponentType == D3D_REGISTER_COMPONENT_SINT32 ? Format::RG32Sint
                                                                     : Format::RG32Uint)
            : components == 3
            ? (desc.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32 ? Format::RGB32Float
               : desc.ComponentType == D3D_REGISTER_COMPONENT_SINT32 ? Format::RGB32Sint
                                                                     : Format::RGB32Uint)
            : (desc.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32 ? Format::RGBA32Float
               : desc.ComponentType == D3D_REGISTER_COMPONENT_SINT32 ? Format::RGBA32Sint
                                                                     : Format::RGBA32Uint);
        out.vertexInputs.push_back(std::move(input));
    }
    return !out.bindings.empty() || !out.vertexInputs.empty();
}
#endif

}  // namespace

Expected<ShaderReflection> reflectShader(IShader* shader) {
    if (!shader || !shader->code() || shader->codeSize() < 20)
        return unexpected(Error::InvalidArgument);
    ShaderReflection result{};
    const uint32_t magic = *static_cast<const uint32_t*>(shader->code());
    bool reflected = false;
    if (magic == 0x07230203)
        reflected = reflectSpirv(shader->code(), shader->codeSize(), shader->stage(), result);
#if defined(_WIN32)
    else if (magic == 0x43425844) {  // 'DXBC' container (classic DXBC + DXIL)
        // DXIL-based shaders (dxc, D3D12) reflect through dxcompiler; classic
        // DXBC (D3DCompile, D3D11) falls back to d3dcompiler's D3DReflect.
        reflected = reflectDxil(shader->code(), shader->codeSize(), shader->stage(), result) ||
                    reflectDxbc(shader->code(), shader->codeSize(), shader->stage(), result);
    }
#endif
    if (!reflected) return unexpected(Error::NotSupported);
    return result;
}

std::vector<BindGroupLayoutPtr> createLayoutsFromReflection(
    IDevice* device, const ShaderReflection& reflection, ShaderStage stage) {
    std::vector<BindGroupLayoutPtr> layouts;
    if (!device) return layouts;
    uint32_t maxSet = 0;
    for (const auto& binding : reflection.bindings) maxSet = std::max(maxSet, binding.set);
    layouts.resize(static_cast<size_t>(maxSet) + 1);
    std::vector<std::vector<BindGroupLayoutEntry>> sets(layouts.size());
    for (const auto& binding : reflection.bindings) {
        BindGroupLayoutEntry entry{};
        entry.binding = binding.binding;
        entry.stages = stage;
        entry.type = binding.type;
        entry.descriptorCount = binding.count;
        sets[binding.set].push_back(entry);
    }
    for (size_t i = 0; i < sets.size(); ++i) {
        BindGroupLayoutDesc desc{};
        desc.entries = std::move(sets[i]);
        layouts[i] = device->createBindGroupLayout(desc).valueOr(nullptr);
    }
    return layouts;
}

ReflectedVertexLayout createVertexLayoutFromReflection(const ShaderReflection& reflection) {
    ReflectedVertexLayout layout{};
    if (reflection.vertexInputs.empty()) return layout;
    uint32_t maxLocation = 0;
    for (const auto& input : reflection.vertexInputs) maxLocation = std::max(maxLocation, input.location);
    VertexBufferDesc buffer{};
    buffer.binding = 0;
    buffer.stride = 0;
    buffer.inputRate = VertexInputRate::Vertex;
    layout.buffers.push_back(buffer);
    for (const auto& input : reflection.vertexInputs) {
        VertexAttributeDesc attribute{};
        attribute.location = input.location;
        attribute.binding = 0;
        attribute.offset = input.offset;
        attribute.format = input.format;
        attribute.semanticName = input.semanticName.c_str();  // caller must keep reflection alive
        attribute.semanticIndex = input.semanticIndex;
        layout.attributes.push_back(attribute);
        buffer.stride += formatBlockSize(input.format);
    }
    layout.buffers[0].stride = buffer.stride;
    // semanticName pointers point into the ShaderReflection strings; callers must
    // keep the reflection object alive while the pipeline is created.
    return layout;
}

}  // namespace aether_lumina_rhi

