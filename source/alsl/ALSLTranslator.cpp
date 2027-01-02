// Copyright (c) 2026 bgzsdzzl
// ALSL public API: parse, dump, semantically validate and emit.
#include "aether_lumina_rhi/alsl/ALSL.h"
#include "Emitter.h"
#include "Parser.h"
#include "Semantic.h"

#include <cstring>
#include <string>

namespace aether_lumina_rhi {
namespace {

const char* kDefaultVertexALSL = R"alsl(
[[binding(0, 0)]] cbuffer PerFrame {
    float4x4 modelViewProjection;
};

[[semantic("SV_POSITION")]] float4 vertex_main(float4 pos : POSITION,
                                               float2 uv : TEXCOORD) {
    return mul(modelViewProjection, pos);
}
)alsl";

const char* kDefaultFragmentALSL = R"alsl(
[[binding(0, 0)]] texture2D diffuseTex;
[[binding(0, 1)]] sampler2D diffuseSampler;

[[semantic("SV_TARGET0")]] float4 fragment_main(float2 uv : TEXCOORD) {
    return texture(diffuseTex, diffuseSampler, uv);
}
)alsl";

const char* kDefaultComputeALSL = R"alsl(
[[binding(0, 0)]] RWStructuredBuffer<float4> outputBuffer;
[[numthreads(8, 8, 1)]]
void compute_main(uint3 dt : SV_DispatchThreadID) {
    outputBuffer[dt.x] = float4(saturate(float(dt.x) / 64.0), 0.0, 0.0, 1.0);
}
)alsl";

ShaderStage inferStage(const char* entryPoint) noexcept {
    if (!entryPoint || !*entryPoint) return ShaderStage::Vertex;
    const std::string e = entryPoint;
    if (e.find("frag") != std::string::npos || e.find("ps_") != std::string::npos)
        return ShaderStage::Fragment;
    if (e.find("comp") != std::string::npos || e.find("cs_") != std::string::npos)
        return ShaderStage::Compute;
    if (e.find("vert") != std::string::npos || e.find("vs_") != std::string::npos)
        return ShaderStage::Vertex;
    if (e.find("raygen") != std::string::npos) return ShaderStage::RayGeneration;
    if (e.find("miss") != std::string::npos) return ShaderStage::Miss;
    if (e.find("closesthit") != std::string::npos) return ShaderStage::ClosestHit;
    return ShaderStage::Vertex;
}

void dumpExpr(const AstExpr* e, int indent, std::string& out) noexcept {
    if (!e) return;
    out.append(static_cast<size_t>(indent) * 2, ' ');
    switch (e->kind) {
        case AstExpr::Kind::Literal: out += "Literal " + e->text; break;
        case AstExpr::Kind::Ident: out += "Ident " + e->text; break;
        case AstExpr::Kind::Unary: out += "Unary " + e->op; break;
        case AstExpr::Kind::Binary: out += "Binary " + e->op; break;
        case AstExpr::Kind::Ternary: out += "Ternary " + e->op; break;
        case AstExpr::Kind::Call:
            out += "Call " + (!e->args.empty() && e->args[0]->kind == AstExpr::Kind::Ident
                                  ? e->args[0]->text : std::string("<expr>"));
            break;
        case AstExpr::Kind::Index: out += "Index"; break;
        case AstExpr::Kind::Member: out += "Member ." + e->text; break;
        case AstExpr::Kind::Cast: out += "Cast " + e->castType.toString(); break;
    }
    out += '\n';
    for (const auto& arg : e->args) dumpExpr(arg.get(), indent + 1, out);
}

void dumpStmt(const AstStmt* s, int indent, std::string& out) noexcept {
    if (!s) return;
    out.append(static_cast<size_t>(indent) * 2, ' ');
    switch (s->kind) {
        case AstStmt::Kind::Block: out += "Block\n"; break;
        case AstStmt::Kind::VarDecl:
            out += "VarDecl " + s->type.toString() + " " + s->name + "\n";
            break;
        case AstStmt::Kind::ExprStmt: out += "ExprStmt\n"; break;
        case AstStmt::Kind::If: out += "If\n"; break;
        case AstStmt::Kind::While: out += "While\n"; break;
        case AstStmt::Kind::For: out += "For\n"; break;
        case AstStmt::Kind::Return: out += "Return\n"; break;
        case AstStmt::Kind::Empty: out += "Empty\n"; break;
    }
    dumpExpr(s->expr.get(), indent + 1, out);
    dumpExpr(s->cond.get(), indent + 1, out);
    dumpExpr(s->step.get(), indent + 1, out);
    dumpStmt(s->init.get(), indent + 1, out);
    for (const auto& c : s->body) dumpStmt(c.get(), indent + 1, out);
    for (const auto& c : s->elseBody) dumpStmt(c.get(), indent + 1, out);
}

}  // namespace

const char* alslTargetName(ALSLTarget target) noexcept {
    switch (target) {
        case ALSLTarget::HLSL: return "HLSL";
        case ALSLTarget::GLSL: return "GLSL";
        case ALSLTarget::GLSL_ES: return "GLSL_ES";
        case ALSLTarget::GLSL_VULKAN: return "GLSL_VULKAN";
    }
    return "UNKNOWN";
}

AstParseResult alslParse(const char* source, size_t sourceSize,
                         ShaderStage stage,
                         const char* entryPoint) noexcept {
    (void)stage;
    (void)entryPoint;
    if (!source || sourceSize == 0) {
        AstParseResult res;
        res.ok = false;
        res.log = "empty ALSL source";
        return res;
    }
    auto parsed = alsl_detail::parseSource(source, sourceSize);
    AstParseResult res;
    res.ok = parsed.ok;
    res.unit = std::move(parsed.unit);
    res.log = std::move(parsed.log);
    return res;
}

std::string alslDumpAst(const AstTranslationUnit& unit) noexcept {
    std::string out = "TranslationUnit\n";
    for (const auto& d : unit.decls) {
        out += "  Decl ";
        switch (d.kind) {
            case AstDecl::Kind::Function: out += "Function " + d.name; break;
            case AstDecl::Kind::Variable:
                out += "Variable " + d.type.toString() + " " + d.name;
                break;
            case AstDecl::Kind::Cbuffer: out += "Cbuffer " + d.name; break;
            case AstDecl::Kind::Struct: out += "Struct " + d.name; break;
            case AstDecl::Kind::Preproc:
                out += "Preproc " + alsl_detail::trim(d.initText);
                break;
        }
        out += '\n';
        for (const auto& p : d.params)
            out += "    Param " + p.type.toString() + " " + p.name + "\n";
        for (const auto& m : d.members)
            out += "    Member " + m.type.toString() + " " + m.name + "\n";
        for (const auto& s : d.body) dumpStmt(s.get(), 2, out);
    }
    return out;
}

std::string alslTranslate(const char* source, size_t sourceSize,
                          ALSLTarget target,
                          ShaderStage stage,
                          const char* entryPoint,
                          std::string& outLog) noexcept {
    outLog.clear();
    if (!source || sourceSize == 0) {
        outLog = "empty ALSL source";
        return {};
    }
    auto parsed = alsl_detail::parseSource(source, sourceSize);
    if (!parsed.ok) {
        outLog = parsed.log;
        return {};
    }
    auto sem = alsl_detail::analyzeAst(parsed.unit, target, stage);
    if (!sem.ok) {
        outLog = sem.log;
        return {};
    }
    auto emitted = alsl_detail::emitAst(parsed.unit, target, stage, entryPoint);
    if (!emitted.ok) {
        outLog = emitted.log;
        return {};
    }
    return emitted.output;
}

std::string alslTranslate(const char* source, size_t sourceSize,
                          ALSLTarget target,
                          const char* entryPoint,
                          std::string& outLog) noexcept {
    return alslTranslate(source, sourceSize, target, inferStage(entryPoint),
                         entryPoint, outLog);
}

const char* alslDefaultVertexSource() noexcept { return kDefaultVertexALSL; }
const char* alslDefaultFragmentSource() noexcept { return kDefaultFragmentALSL; }
const char* alslDefaultComputeSource() noexcept { return kDefaultComputeALSL; }

}  // namespace aether_lumina_rhi
