// Copyright (c) 2026 bgzsdzzl
// ALSL multi-target emitter implementation (AST -> HLSL / GLSL / GLSL ES / Vulkan GLSL).
#include "Emitter.h"
#include "Lexer.h"

#include <cctype>
#include <cstddef>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace aether_lumina_rhi {
namespace alsl_detail {
namespace {

struct AttrView {
    bool hasBinding = false;
    int set = 0;
    int slot = 0;
    bool hasSemantic = false;
    std::string semantic;
    bool hasLocation = false;
    int location = 0;
    bool hasNumThreads = false;
    int numThreads[3] = {1, 1, 1};
    bool hasBuiltin = false;
    std::string builtin;
};

AttrView viewAttrs(const std::vector<AstAttribute>& attrs) noexcept {
    AttrView v;
    for (const auto& a : attrs) {
        switch (a.kind) {
            case AstAttribute::Kind::Binding:
                v.hasBinding = true; v.set = a.set; v.slot = a.slot; break;
            case AstAttribute::Kind::Semantic:
                v.hasSemantic = true; v.semantic = a.text; break;
            case AstAttribute::Kind::Location:
                v.hasLocation = true; v.location = a.location; break;
            case AstAttribute::Kind::NumThreads:
                v.hasNumThreads = true;
                for (int i = 0; i < 3; ++i) v.numThreads[i] = a.numThreads[i];
                break;
            case AstAttribute::Kind::Builtin:
                v.hasBuiltin = true; v.builtin = a.text; break;
        }
    }
    return v;
}

std::string normalizeSemantic(const std::string& s) noexcept {
    std::string r = trim(s);
    for (char& c : r)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

std::string glslBuiltinForSemantic(const std::string& rawSemantic,
                                   ShaderStage stage,
                                   bool& isBuiltIn) noexcept {
    isBuiltIn = false;
    const std::string s = normalizeSemantic(rawSemantic);
    if (s == "sv_vertexid" && stage == ShaderStage::Vertex) {
        isBuiltIn = true; return "gl_VertexID";
    }
    if (s == "sv_instanceid" && stage == ShaderStage::Vertex) {
        isBuiltIn = true; return "gl_InstanceID";
    }
    if (s == "sv_position" && stage == ShaderStage::Fragment) {
        isBuiltIn = true; return "gl_FragCoord";
    }
    if (s == "sv_isfrontface" && stage == ShaderStage::Fragment) {
        isBuiltIn = true; return "gl_FrontFacing";
    }
    if (s == "sv_depth" && stage == ShaderStage::Fragment) {
        isBuiltIn = true; return "gl_FragDepth";
    }
    if (s == "sv_dispatchthreadid" && stage == ShaderStage::Compute) {
        isBuiltIn = true; return "gl_GlobalInvocationID";
    }
    if (s == "sv_groupid" && stage == ShaderStage::Compute) {
        isBuiltIn = true; return "gl_WorkGroupID";
    }
    if (s == "sv_groupthreadid" && stage == ShaderStage::Compute) {
        isBuiltIn = true; return "gl_LocalInvocationID";
    }
    if (s == "sv_groupindex" && stage == ShaderStage::Compute) {
        isBuiltIn = true; return "gl_LocalInvocationIndex";
    }
    return {};
}

std::string glslOutputBuiltin(const std::string& rawSemantic,
                              ShaderStage stage) noexcept {
    const std::string s = normalizeSemantic(rawSemantic);
    if (s == "sv_position" && stage == ShaderStage::Vertex) return "gl_Position";
    if (s == "sv_depth" && stage == ShaderStage::Fragment) return "gl_FragDepth";
    return {};
}

int semanticTargetIndex(const std::string& rawSemantic) noexcept {
    const std::string s = normalizeSemantic(rawSemantic);
    if (s == "sv_target" || s == "sv_position" || s == "sv_depth") return 0;
    if (startsWith(s, "sv_target")) {
        int idx = 0;
        if (parseInt(s.substr(10), idx) && idx >= 0 && idx < 8) return idx;
    }
    return 0;
}

class Emitter {
public:
    Emitter(ALSLTarget target, ShaderStage stage, const char* entryPoint)
        : target_(target), stage_(stage), entryPoint_(entryPoint ? entryPoint : "") {
        beginPreamble();
    }

    bool failed() const noexcept { return failed_; }
    const std::string& error() const noexcept { return error_; }
    const std::string& output() const noexcept { return out_; }
    const std::string& entryName() const noexcept { return entryPoint_; }
    void setHasNamedEntry(bool v) noexcept { hasNamedEntry_ = v; }
    void setEntryIndex(size_t idx) noexcept { entryIndex_ = idx; }
    ShaderStage stage() const noexcept { return stage_; }

    void collectStructuredBuffers(const AstTranslationUnit& unit) noexcept {
        for (const auto& d : unit.decls) {
            if (d.kind != AstDecl::Kind::Variable) continue;
            if (d.type.name != "StructuredBuffer" &&
                d.type.name != "RWStructuredBuffer") continue;
            if (d.type.templateArgs.empty()) continue;
            const std::string elem = mapType(d.type.templateArgs[0].toString());
            const std::string member = "alsl_data_" + d.name;
            structuredBufferMember_[d.name] = member;
            std::string layout = glslLayout(viewAttrs(d.attrs), false, true);
            if (layout.empty() && viewAttrs(d.attrs).hasBinding) {
                layout = "layout(binding = " +
                         std::to_string(viewAttrs(d.attrs).slot) + ") ";
            }
            std::string decl = layout +
                (d.type.name == "RWStructuredBuffer" ? "coherent " : "") +
                "buffer alsl_sb_" + d.name + " {\n    " + elem +
                " " + member + "[];\n};\n";
            structuredBufferDecl_[d.name] = std::move(decl);
        }
    }

    void emitUnit(const AstTranslationUnit& unit) noexcept {
        for (size_t idx = 0; idx < unit.decls.size() && !failed_; ++idx) {
            emitDecl(unit.decls[idx], idx);
        }
    }

private:
    bool isGlsl() const noexcept { return target_ != ALSLTarget::HLSL; }
    bool isVulkan() const noexcept { return target_ == ALSLTarget::GLSL_VULKAN; }
    bool isEs() const noexcept { return target_ == ALSLTarget::GLSL_ES; }

    void fail(int line, const std::string& msg) noexcept {
        if (failed_) return;
        failed_ = true;
        error_ = "line " + std::to_string(line) + ": " + msg;
    }

    void beginPreamble() noexcept {
        if (!isGlsl()) return;
        out_ += "#version ";
        if (isVulkan()) out_ += "450 core\n";
        else if (isEs()) out_ += "300 es\n";
        else out_ += "430 core\n";
        out_ += "precision highp float;\nprecision highp int;\n";
    }

    static std::string baseType(const std::string& t) noexcept {
        const size_t p = t.find('<');
        return p == std::string::npos ? t : t.substr(0, p);
    }

    static std::string templateArg(const std::string& t) noexcept {
        const size_t p = t.find('<');
        if (p == std::string::npos || t.back() != '>') return {};
        return t.substr(p + 1, t.size() - p - 2);
    }

    std::string mapType(const std::string& t) const noexcept {
        if (!t.empty() && t.back() == '>') {
            return mapType(baseType(t)) + "<" + mapType(templateArg(t)) + ">";
        }
        if (!isGlsl()) {
            if (t == "texture2D") return "Texture2D";
            if (t == "texture3D") return "Texture3D";
            if (t == "textureCube") return "TextureCube";
            if (t == "texture2DArray") return "Texture2DArray";
            if (isSamplerType(t)) return "SamplerState";
            if (startsWith(t, "vec") && t.size() == 4 && isDigit(t[3]))
                return "float" + t.substr(3);
            if (startsWith(t, "ivec") && t.size() == 5 && isDigit(t[4]))
                return "int" + t.substr(4);
            if (startsWith(t, "uvec") && t.size() == 5 && isDigit(t[4]))
                return "uint" + t.substr(4);
            if (startsWith(t, "bvec") && t.size() == 5 && isDigit(t[4]))
                return "bool" + t.substr(4);
            if (startsWith(t, "mat") && t.size() == 6 && isDigit(t[3]) &&
                t[4] == 'x' && isDigit(t[5]))
                return "float" + t.substr(3);
            return t;
        }
        if (t == "texture2D") return "sampler2D";
        if (t == "texture3D") return "sampler3D";
        if (t == "textureCube") return "samplerCube";
        if (t == "texture2DArray") return "sampler2DArray";
        if (isSamplerType(t)) return "sampler";
        if ((startsWith(t, "float") || startsWith(t, "half") ||
             startsWith(t, "int") || startsWith(t, "uint") ||
             startsWith(t, "bool")) &&
            t.size() >= 6 && isDigit(t.back())) {
            const size_t prefixLen = startsWith(t, "float") ? 5 :
                                     startsWith(t, "half") ? 4 :
                                     startsWith(t, "uint") ? 4 : 3;
            const std::string suffix = t.substr(prefixLen);
            if (suffix.size() == 1) {
                const char c = startsWith(t, "float") || startsWith(t, "half") ? 'v' :
                               startsWith(t, "int") ? 'i' :
                               startsWith(t, "uint") ? 'u' : 'b';
                return std::string(1, c) + "ec" + suffix;
            }
            if (suffix.size() == 3 && suffix[1] == 'x')
                return "mat" + suffix;
        }
        if (t == "half") return "float";
        return t;
    }

    bool isSamplerType(const std::string& t) const noexcept {
        return t == "sampler" || t == "sampler2D" || t == "sampler3D" ||
               t == "samplerCube" || t == "SamplerState" ||
               t == "SamplerComparisonState";
    }

    bool isStructuredBuffer(const std::string& t) const noexcept {
        const std::string b = baseType(t);
        return b == "StructuredBuffer" || b == "RWStructuredBuffer";
    }

    bool isReadWriteResource(const std::string& t) const noexcept {
        const std::string b = baseType(t);
        return b == "RWStructuredBuffer" || b == "RWByteAddressBuffer" ||
               startsWith(b, "RWTexture") || startsWith(b, "RWBuffer");
    }

    char hlslRegisterClass(const std::string& t) const noexcept {
        if (isSamplerType(baseType(t))) return 's';
        if (isReadWriteResource(t)) return 'u';
        return 't';
    }

    std::string glslLayout(const AttrView& a, bool uniformBlock,
                           bool storageBuffer) const noexcept {
        if (isEs() || !a.hasBinding) return {};
        std::string s = "layout(";
        if (storageBuffer) s += "std430, ";
        else if (uniformBlock && isVulkan()) s += "std140, ";
        if (isVulkan()) {
            s += "set = " + std::to_string(a.set) + ", binding = " +
                 std::to_string(a.slot);
        } else {
            s += "binding = " + std::to_string(a.slot);
        }
        s += ") ";
        return s;
    }

    int locationFor(const std::string& key) noexcept {
        auto it = semanticLocations_.find(key);
        if (it != semanticLocations_.end()) return it->second;
        static const std::pair<const char*, int> kPredefined[] = {
            {"position", 0}, {"texcoord", 1}, {"texcoord0", 1},
            {"normal", 2}, {"color", 3}, {"color0", 3},
            {"tangent", 4}, {"blendindices", 5}, {"blendweight", 6},
        };
        const std::string lower = normalizeSemantic(key);
        for (const auto& kv : kPredefined) {
            if (lower == kv.first) {
                semanticLocations_[key] = kv.second;
                return kv.second;
            }
        }
        const int loc = nextLocation_++;
        semanticLocations_[key] = loc;
        return loc;
    }

    void emitPreproc(const std::string& line) noexcept {
        if (!isGlsl()) {
            out_ += trim(line);
            out_ += '\n';
            return;
        }
        const std::string t = trim(line);
        if (startsWith(t, "#version") ||
            startsWith(t, "#extension GL_ARB_shading_language_420pack")) {
            return;
        }
        out_ += trim(line);
        out_ += '\n';
    }

    void emitDecl(const AstDecl& d, size_t idx) noexcept {
        switch (d.kind) {
            case AstDecl::Kind::Preproc:
                emitPreproc(d.initText);
                break;
            case AstDecl::Kind::Struct:
                emitStruct(d);
                break;
            case AstDecl::Kind::Cbuffer:
                emitCbuffer(d);
                break;
            case AstDecl::Kind::Variable:
                emitGlobalVariable(d);
                break;
            case AstDecl::Kind::Function:
                emitFunction(d, idx);
                break;
        }
    }

    void emitGlobalVariable(const AstDecl& d) noexcept {
        const AttrView a = viewAttrs(d.attrs);
        const std::string& t = d.type.name;
        const std::string bt = baseType(t);
        const std::string mapped = mapType(d.type.toString());

        if (!isGlsl()) {
            if (isStructuredBuffer(d.type.toString()) ||
                bt == "ByteAddressBuffer" || bt == "RWByteAddressBuffer" ||
                isSamplerType(bt) || bt == "texture2D" || bt == "texture3D" ||
                bt == "textureCube" || bt == "texture2DArray") {
                std::string reg;
                if (a.hasBinding) {
                    reg = " : register(" + std::string(1, hlslRegisterClass(d.type.toString())) +
                          std::to_string(a.slot) + ", space" +
                          std::to_string(a.set) + ")";
                }
                out_ += mapped + " " + d.name + d.arraySuffix + reg + ";\n";
            } else {
                std::string sem;
                if (a.hasSemantic) sem = " : " + a.semantic;
                out_ += mapped + " " + d.name + d.arraySuffix + sem;
                if (!d.initText.empty()) out_ += " = " + d.initText;
                out_ += ";\n";
            }
            return;
        }

        // GLSL structured buffers are emitted via their pre-collected block.
        if (isStructuredBuffer(d.type.toString())) {
            auto it = structuredBufferDecl_.find(d.name);
            if (it != structuredBufferDecl_.end()) out_ += it->second;
            return;
        }
        if (isSamplerType(bt) || startsWith(bt, "Sampler")) {
            out_ += "// ALSL sampler state '" + d.name + "' is implicit in GLSL\n";
            return;
        }
        if (bt == "ByteAddressBuffer" || bt == "RWByteAddressBuffer") {
            fail(d.line, "ByteAddressBuffer is not supported on GLSL targets");
            return;
        }
        if (bt == "texture2D" || bt == "texture3D" || bt == "textureCube" ||
            bt == "texture2DArray") {
            std::string layout = glslLayout(a, false, false);
            if (layout.empty() && !isEs() && a.hasBinding) {
                layout = "layout(binding = " + std::to_string(a.slot) + ") ";
            }
            out_ += layout + "uniform " + mapped + " " + d.name +
                    d.arraySuffix + ";\n";
            return;
        }
        out_ += mapped + " " + d.name + d.arraySuffix;
        if (!d.initText.empty()) out_ += " = " + d.initText;
        out_ += ";\n";
    }

    void emitCbuffer(const AstDecl& d) noexcept {
        const AttrView a = viewAttrs(d.attrs);
        if (!isGlsl()) {
            std::string reg;
            if (a.hasBinding) {
                reg = " : register(b" + std::to_string(a.slot) + ", space" +
                      std::to_string(a.set) + ")";
            }
            out_ += "cbuffer " + d.name + reg + " {\n";
            for (const auto& m : d.members) {
                out_ += "    " + mapType(m.type.toString()) + " " + m.name +
                        m.arraySuffix + ";\n";
            }
            out_ += "};\n";
            return;
        }
        if (isVulkan() && !a.hasBinding) {
            fail(d.line, "cbuffer requires [[binding(set, slot)]] on Vulkan");
            return;
        }
        std::string layout = glslLayout(a, true, false);
        if (layout.empty() && !isEs() && a.hasBinding) {
            layout = "layout(binding = " + std::to_string(a.slot) + ") ";
        }
        out_ += layout + "uniform " + d.name + " {\n";
        for (const auto& m : d.members) {
            out_ += "    " + mapType(m.type.toString()) + " " + m.name +
                    m.arraySuffix + ";\n";
        }
        out_ += "};\n";
    }

    void emitStruct(const AstDecl& d) noexcept {
        out_ += "struct " + d.name + " {\n";
        for (const auto& m : d.members) {
            std::string sem;
            if (!isGlsl() && !m.semantic.empty()) sem = " : " + m.semantic;
            out_ += "    " + mapType(m.type.toString()) + " " + m.name +
                    m.arraySuffix + sem + ";\n";
        }
        out_ += "};\n";
    }

    struct RewriteCtx {
        bool inEntry = false;
        std::string entryOutVar;
        std::map<std::string, std::string> identSubst;
    };

    std::string emitExpr(const AstExpr* e, const RewriteCtx& ctx) noexcept {
        if (!e || failed_) return {};
        switch (e->kind) {
            case AstExpr::Kind::Literal:
                return e->text;
            case AstExpr::Kind::Ident: {
                auto sub = ctx.identSubst.find(e->text);
                if (sub != ctx.identSubst.end()) return sub->second;
                auto sb = structuredBufferMember_.find(e->text);
                if (isGlsl() && sb != structuredBufferMember_.end())
                    return sb->second;
                if (isGlsl()) {
                    bool builtin = false;
                    const std::string glb =
                        glslBuiltinForSemantic(e->text, stage_, builtin);
                    if (builtin) return glb;
                }
                return mapType(e->text);
            }
            case AstExpr::Kind::Unary: {
                if (e->args.empty()) return {};
                if (e->op == "++_post" || e->op == "--_post")
                    return emitExpr(e->args[0].get(), ctx) + e->op.substr(0, 2);
                return e->op + emitExpr(e->args[0].get(), ctx);
            }
            case AstExpr::Kind::Binary: {
                if (e->args.size() < 2) return {};
                return emitExpr(e->args[0].get(), ctx) + " " + e->op + " " +
                       emitExpr(e->args[1].get(), ctx);
            }
            case AstExpr::Kind::Ternary: {
                if (e->args.size() < 3) return {};
                return emitExpr(e->args[0].get(), ctx) + " ? " +
                       emitExpr(e->args[1].get(), ctx) + " : " +
                       emitExpr(e->args[2].get(), ctx);
            }
            case AstExpr::Kind::Index: {
                if (e->args.size() < 2) return {};
                return emitExpr(e->args[0].get(), ctx) + "[" +
                       emitExpr(e->args[1].get(), ctx) + "]";
            }
            case AstExpr::Kind::Member: {
                if (e->args.empty()) return {};
                return emitExpr(e->args[0].get(), ctx) + "." + e->text;
            }
            case AstExpr::Kind::Cast: {
                if (e->args.empty()) return {};
                return mapType(e->castType.toString()) + "(" +
                       emitExpr(e->args[0].get(), ctx) + ")";
            }
            case AstExpr::Kind::Call:
                return emitCall(e, ctx);
        }
        return {};
    }

    std::string emitCall(const AstExpr* e, const RewriteCtx& ctx) noexcept {
        if (e->args.empty()) return {};
        std::vector<std::string> args;
        for (size_t i = 1; i < e->args.size(); ++i)
            args.push_back(emitExpr(e->args[i].get(), ctx));
        const std::string callee = emitExpr(e->args[0].get(), ctx);
        if (e->args[0]->kind != AstExpr::Kind::Ident)
            return callee + "(" + join(args) + ")";

        const std::string& n = e->args[0]->text;
        const auto need = [&](size_t count) noexcept {
            if (args.size() != count) {
                fail(e->line, "'" + n + "' expects " + std::to_string(count) +
                                  " argument(s), got " + std::to_string(args.size()));
            }
        };
        if (n == "mul") {
            need(2);
            return failed_ ? std::string()
                           : (isGlsl() ? ("(" + args[0] + " * " + args[1] + ")")
                                       : ("mul(" + join(args) + ")"));
        }
        if (n == "texture" || n == "tex") {
            if (isGlsl()) {
                if (args.size() == 2) return "texture(" + args[0] + ", " + args[1] + ")";
                if (args.size() == 3) return "texture(" + args[0] + ", " + args[2] + ")";
                fail(e->line, "'texture' expects 2 or 3 arguments on GLSL");
                return {};
            }
            need(3);
            return failed_ ? std::string()
                           : (args[0] + ".Sample(" + args[1] + ", " + args[2] + ")");
        }
        if (n == "textureLod") {
            need(4);
            if (failed_) return {};
            return isGlsl()
                       ? ("textureLod(" + args[0] + ", " + args[2] + ", " + args[3] + ")")
                       : (args[0] + ".SampleLevel(" + args[1] + ", " + args[2] +
                          ", " + args[3] + ")");
        }
        if (n == "textureGrad") {
            need(5);
            if (failed_) return {};
            return isGlsl()
                       ? ("textureGrad(" + args[0] + ", " + args[2] + ", " +
                          args[3] + ", " + args[4] + ")")
                       : (args[0] + ".SampleGrad(" + args[1] + ", " + args[2] +
                          ", " + args[3] + ", " + args[4] + ")");
        }
        if (n == "textureLoad") {
            need(3);
            if (failed_) return {};
            return isGlsl()
                       ? ("texelFetch(" + args[0] + ", " + args[1] + ", " + args[2] + ")")
                       : (args[0] + ".Load(int3(" + args[1] + ", " + args[2] + "))");
        }
        if (n == "saturate") {
            need(1);
            return failed_ ? std::string()
                           : (isGlsl() ? ("clamp(" + args[0] + ", 0.0, 1.0)")
                                       : ("saturate(" + args[0] + ")"));
        }
        if (n == "lerp" || n == "mix") {
            need(3);
            return failed_ ? std::string()
                           : (isGlsl() ? ("mix(" + join(args) + ")")
                                       : ("lerp(" + join(args) + ")"));
        }
        if (n == "frac") {
            need(1);
            return failed_ ? std::string()
                           : (isGlsl() ? ("fract(" + args[0] + ")")
                                       : ("frac(" + args[0] + ")"));
        }
        if (n == "atan2") {
            need(2);
            return failed_ ? std::string()
                           : (isGlsl() ? ("atan(" + join(args) + ")")
                                       : ("atan2(" + join(args) + ")"));
        }
        if (n == "rsqrt") {
            need(1);
            return failed_ ? std::string()
                           : (isGlsl() ? ("inversesqrt(" + args[0] + ")")
                                       : ("rsqrt(" + args[0] + ")"));
        }
        if (n == "ddx" || n == "ddy") {
            need(1);
            return failed_ ? std::string()
                           : (isGlsl()
                                  ? (std::string(n == "ddx" ? "dFdx(" : "dFdy(") +
                                     args[0] + ")")
                                  : (n + "(" + args[0] + ")"));
        }
        if (n == "fmod") {
            need(2);
            return failed_ ? std::string()
                           : (isGlsl() ? ("mod(" + join(args) + ")")
                                       : ("fmod(" + join(args) + ")"));
        }
        if (isGlsl()) {
            if (n == "asfloat") { need(1); return failed_ ? "" : "uintBitsToFloat(" + args[0] + ")"; }
            if (n == "asint") { need(1); return failed_ ? "" : "floatBitsToInt(" + args[0] + ")"; }
            if (n == "asuint") { need(1); return failed_ ? "" : "floatBitsToUint(" + args[0] + ")"; }
        }
        return mapType(n) + "(" + join(args) + ")";
    }

    static std::string join(const std::vector<std::string>& args) noexcept {
        std::string s;
        for (size_t i = 0; i < args.size(); ++i) {
            if (i) s += ", ";
            s += args[i];
        }
        return s;
    }

    void emitStmt(const AstStmt* s, const RewriteCtx& ctx) noexcept {
        if (!s || failed_) return;
        switch (s->kind) {
            case AstStmt::Kind::Empty:
                out_ += "    ;\n";
                break;
            case AstStmt::Kind::Block:
                out_ += "    {\n";
                for (const auto& c : s->body) emitStmt(c.get(), ctx);
                out_ += "    }\n";
                break;
            case AstStmt::Kind::VarDecl:
                out_ += "    " + mapType(s->type.toString()) + " " + s->name +
                        s->arraySuffix;
                if (s->expr) out_ += " = " + emitExpr(s->expr.get(), ctx);
                out_ += ";\n";
                break;
            case AstStmt::Kind::ExprStmt:
                out_ += "    " + emitExpr(s->expr.get(), ctx) + ";\n";
                break;
            case AstStmt::Kind::Return:
                if (ctx.inEntry && !ctx.entryOutVar.empty() && s->expr) {
                    out_ += "    " + ctx.entryOutVar + " = " +
                            emitExpr(s->expr.get(), ctx) + "; return;\n";
                } else if (s->expr) {
                    out_ += "    return " + emitExpr(s->expr.get(), ctx) + ";\n";
                } else {
                    out_ += "    return;\n";
                }
                break;
            case AstStmt::Kind::If:
                out_ += "    if (" + emitExpr(s->cond.get(), ctx) + ")\n";
                if (!s->body.empty()) emitStmt(s->body[0].get(), ctx);
                if (!s->elseBody.empty()) {
                    out_ += "    else\n";
                    emitStmt(s->elseBody[0].get(), ctx);
                }
                break;
            case AstStmt::Kind::While:
                out_ += "    while (" + emitExpr(s->cond.get(), ctx) + ")\n";
                if (!s->body.empty()) emitStmt(s->body[0].get(), ctx);
                break;
            case AstStmt::Kind::For:
                out_ += "    for (";
                if (s->init) {
                    if (s->init->kind == AstStmt::Kind::VarDecl) {
                        out_ += mapType(s->init->type.toString()) + " " +
                                s->init->name + s->init->arraySuffix;
                        if (s->init->expr)
                            out_ += " = " + emitExpr(s->init->expr.get(), ctx);
                    } else if (s->init->kind == AstStmt::Kind::ExprStmt) {
                        out_ += emitExpr(s->init->expr.get(), ctx);
                    }
                }
                out_ += "; ";
                if (s->cond) out_ += emitExpr(s->cond.get(), ctx);
                out_ += "; ";
                if (s->step) out_ += emitExpr(s->step.get(), ctx);
                out_ += ")\n";
                if (!s->body.empty()) emitStmt(s->body[0].get(), ctx);
                break;
        }
    }

    bool isEntryFunction(const AstDecl& d, size_t idx) const noexcept {
        if (viewAttrs(d.attrs).hasNumThreads && stage_ == ShaderStage::Compute)
            return true;
        return entryIndex_ != static_cast<size_t>(-1) && idx == entryIndex_;
    }

    void emitFunction(const AstDecl& d, size_t idx) noexcept {
        const AttrView a = viewAttrs(d.attrs);
        const bool entry = isEntryFunction(d, idx);
        const std::string retType = mapType(d.type.toString());

        if (!isGlsl()) {
            if (a.hasNumThreads) {
                out_ += "[numthreads(" + std::to_string(a.numThreads[0]) + ", " +
                        std::to_string(a.numThreads[1]) + ", " +
                        std::to_string(a.numThreads[2]) + ")]\n";
            }
            const std::string fnName =
                (entry && !entryPoint_.empty() && !hasNamedEntry_)
                    ? entryPoint_ : d.name;
            out_ += retType + " " + fnName + "(";
            for (size_t i = 0; i < d.params.size(); ++i) {
                if (i) out_ += ", ";
                const auto& p = d.params[i];
                out_ += mapType(p.type.toString()) + " " + p.name + p.arraySuffix;
                if (!p.semantic.empty()) out_ += " : " + p.semantic;
            }
            out_ += ")";
            if (a.hasSemantic) out_ += " : " + a.semantic;
            out_ += " {\n";
            RewriteCtx ctx;
            for (const auto& s : d.body) emitStmt(s.get(), ctx);
            out_ += "}\n";
            return;
        }

        if (a.hasNumThreads && stage_ == ShaderStage::Compute) {
            out_ += "layout(local_size_x = " + std::to_string(a.numThreads[0]) +
                    ", local_size_y = " + std::to_string(a.numThreads[1]) +
                    ", local_size_z = " + std::to_string(a.numThreads[2]) +
                    ") in;\n";
        }

        RewriteCtx ctx;
        ctx.inEntry = entry;
        if (!entry) {
            out_ += retType + " " + d.name + "(";
            for (size_t i = 0; i < d.params.size(); ++i) {
                if (i) out_ += ", ";
                const auto& p = d.params[i];
                out_ += mapType(p.type.toString()) + " " + p.name +
                        p.arraySuffix;
            }
            out_ += ") {\n";
            for (const auto& s : d.body) emitStmt(s.get(), ctx);
            out_ += "}\n";
            return;
        }

        for (const auto& p : d.params) {
            bool builtin = false;
            const std::string glb =
                glslBuiltinForSemantic(p.semantic, stage_, builtin);
            if (builtin) {
                ctx.identSubst[p.name] = glb;
                continue;
            }
            if (a.hasBuiltin) ctx.identSubst[p.name] = a.builtin;
            const int loc = p.location >= 0 ? p.location
                                            : locationFor(p.semantic);
            if (isEs() && stage_ != ShaderStage::Vertex) {
                out_ += "in " + mapType(p.type.toString()) + " " + p.name +
                        p.arraySuffix + ";\n";
            } else {
                out_ += "layout(location = " + std::to_string(loc) + ") in " +
                        mapType(p.type.toString()) + " " + p.name +
                        p.arraySuffix + ";\n";
            }
        }

        if (d.type.name != "void") {
            const std::string glb = glslOutputBuiltin(a.semantic, stage_);
            if (!glb.empty()) {
                ctx.entryOutVar = glb;
            } else {
                const std::string suffix =
                    a.hasSemantic ? std::to_string(semanticTargetIndex(a.semantic))
                                  : "0";
                ctx.entryOutVar = "alsl_out" + suffix;
                const int loc = a.hasLocation
                    ? a.location
                    : (a.hasSemantic ? semanticTargetIndex(a.semantic) : 0);
                out_ += "layout(location = " + std::to_string(loc) + ") out " +
                        retType + " " + ctx.entryOutVar + ";\n";
            }
        }

        out_ += "void main() {\n";
        for (const auto& s : d.body) emitStmt(s.get(), ctx);
        out_ += "}\n";
    }

    ALSLTarget target_;
    ShaderStage stage_;
    std::string entryPoint_;
    std::string out_;
    std::string error_;
    bool failed_ = false;
    bool hasNamedEntry_ = false;
    size_t entryIndex_ = static_cast<size_t>(-1);
    int nextLocation_ = 7;
    std::map<std::string, int> semanticLocations_;
    std::map<std::string, std::string> structuredBufferMember_;
    std::map<std::string, std::string> structuredBufferDecl_;
};

}  // namespace

EmitResult emitAst(const AstTranslationUnit& unit, ALSLTarget target,
                   ShaderStage stage, const char* entryPoint) noexcept {
    Emitter em(target, stage, entryPoint);
    const std::string requested = em.entryName();
    size_t entryIdx = static_cast<size_t>(-1);
    for (size_t idx = 0; idx < unit.decls.size(); ++idx) {
        const auto& d = unit.decls[idx];
        if (d.kind == AstDecl::Kind::Function && !requested.empty() &&
            d.name == requested) {
            em.setHasNamedEntry(true);
            entryIdx = idx;
            break;
        }
    }
    if (entryIdx == static_cast<size_t>(-1)) {
        const char* defaultName = nullptr;
        switch (stage) {
            case ShaderStage::Vertex: defaultName = "vertex_main"; break;
            case ShaderStage::Fragment: defaultName = "fragment_main"; break;
            case ShaderStage::Compute: defaultName = "compute_main"; break;
            case ShaderStage::RayGeneration: defaultName = "raygen_main"; break;
            case ShaderStage::Miss: defaultName = "miss_main"; break;
            case ShaderStage::ClosestHit: defaultName = "closesthit_main"; break;
            default: break;
        }
        if (defaultName) {
            for (size_t idx = 0; idx < unit.decls.size(); ++idx) {
                const auto& d = unit.decls[idx];
                if (d.kind == AstDecl::Kind::Function && d.name == defaultName) {
                    entryIdx = idx;
                    break;
                }
            }
        }
    }
    if (entryIdx == static_cast<size_t>(-1)) {
        for (size_t idx = unit.decls.size(); idx > 0; --idx) {
            if (unit.decls[idx - 1].kind == AstDecl::Kind::Function) {
                entryIdx = idx - 1;
                break;
            }
        }
    }
    em.setEntryIndex(entryIdx);
    em.collectStructuredBuffers(unit);
    em.emitUnit(unit);
    EmitResult res;
    res.ok = !em.failed();
    res.output = em.output();
    res.log = em.error();
    return res;
}

}  // namespace alsl_detail
}  // namespace aether_lumina_rhi
