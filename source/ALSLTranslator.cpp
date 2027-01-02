// Copyright (c) 2026 bgzsdzzl
// ALSL v2 translator: ALSL source -> HLSL / GLSL / GLSL ES / Vulkan GLSL.
// Dependency-free lexer + declaration parser + target-aware emitter.
#include "aether_lumina_rhi/ALSL.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace aether_lumina_rhi {
namespace {

// ---------------------------------------------------------------------------
// Lexer
// ---------------------------------------------------------------------------

enum class TokKind { Ident, Number, String, Punct, Preproc, End };

struct Token {
    TokKind kind = TokKind::End;
    std::string text;
    int line = 1;
    bool spaceBefore = false;
};

bool isIdentStart(char c) noexcept {
    return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool isIdentPart(char c) noexcept {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool isDigit(char c) noexcept {
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

bool isPunct(const Token& t, const char* s) noexcept {
    return t.kind == TokKind::Punct && t.text == s;
}

bool isIdent(const Token& t, const char* s) noexcept {
    return t.kind == TokKind::Ident && t.text == s;
}

const char* const kMultiPunct[] = {
    "[[", "]]", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||",
    "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "++", "--", "::", "->",
};

std::vector<Token> lex(const std::string& src, bool& ok) {
    std::vector<Token> out;
    size_t i = 0;
    int line = 1;
    bool lineStart = true;
    bool space = false;
    ok = true;
    const auto add = [&](TokKind kind, std::string text, int tokLine) {
        out.push_back({kind, std::move(text), tokLine, space});
        space = false;
    };

    while (i < src.size()) {
        const char c = src[i];
        if (c == '\n') {
            ++line;
            lineStart = true;
            space = true;
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            space = true;
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') {
            space = true;
            i += 2;
            while (i < src.size() && src[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '*') {
            space = true;
            i += 2;
            while (i + 1 < src.size() && !(src[i] == '*' && src[i + 1] == '/')) {
                if (src[i] == '\n') ++line;
                ++i;
            }
            if (i + 1 >= src.size()) {
                ok = false;
                add(TokKind::End, "unterminated block comment", line);
                return out;
            }
            i += 2;
            continue;
        }
        if (c == '#' && lineStart) {
            size_t start = i;
            const int tokLine = line;
            while (i < src.size()) {
                if (src[i] == '\\' && i + 1 < src.size() && src[i + 1] == '\n') {
                    ++line;
                    i += 2;
                    continue;
                }
                if (src[i] == '\n') break;
                ++i;
            }
            add(TokKind::Preproc, src.substr(start, i - start), tokLine);
            lineStart = false;
            continue;
        }
        lineStart = false;

        if (c == '"' || c == '\'') {
            const char quote = c;
            const int tokLine = line;
            size_t start = i++;
            while (i < src.size() && src[i] != quote) {
                if (src[i] == '\\' && i + 1 < src.size()) ++i;
                if (src[i] == '\n') ++line;
                ++i;
            }
            if (i >= src.size()) {
                ok = false;
                add(TokKind::End, "unterminated string literal", tokLine);
                return out;
            }
            ++i;
            add(TokKind::String, src.substr(start, i - start), tokLine);
            continue;
        }
        if (isIdentStart(c)) {
            const int tokLine = line;
            size_t start = i++;
            while (i < src.size() && isIdentPart(src[i])) ++i;
            add(TokKind::Ident, src.substr(start, i - start), tokLine);
            continue;
        }
        if (isDigit(c) || (c == '.' && i + 1 < src.size() && isDigit(src[i + 1]))) {
            const int tokLine = line;
            size_t start = i++;
            while (i < src.size() && (isIdentPart(src[i]) || src[i] == '.')) {
                if ((src[i] == '+' || src[i] == '-') && i > start &&
                    (src[i - 1] == 'e' || src[i - 1] == 'E' ||
                     src[i - 1] == 'p' || src[i - 1] == 'P')) {
                    ++i;
                    continue;
                }
                if (!isIdentPart(src[i]) && src[i] != '.') break;
                ++i;
            }
            add(TokKind::Number, src.substr(start, i - start), tokLine);
            continue;
        }
        bool matched = false;
        for (const char* p : kMultiPunct) {
            const size_t n = std::strlen(p);
            if (i + n <= src.size() && src.compare(i, n, p) == 0) {
                add(TokKind::Punct, p, line);
                i += n;
                matched = true;
                break;
            }
        }
        if (!matched) {
            add(TokKind::Punct, std::string(1, c), line);
            ++i;
        }
    }
    out.push_back({TokKind::End, "", line, space});
    return out;
}

std::string trim(const std::string& s) noexcept {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool parseInt(const std::string& s, int& value) noexcept {
    if (s.empty()) return false;
    size_t pos = 0;
    try {
        long long v = std::stoll(s, &pos, 0);
        if (pos != s.size() || v < 0 || v > 2147483647LL) return false;
        value = static_cast<int>(v);
        return true;
    } catch (...) {
        return false;
    }
}

bool startsWith(const std::string& s, const char* prefix) noexcept {
    return s.compare(0, std::strlen(prefix), prefix) == 0;
}

// ---------------------------------------------------------------------------
// Attributes
// ---------------------------------------------------------------------------

struct Attributes {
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

void appendAttributes(Attributes& dst, const Attributes& src) noexcept {
    if (src.hasBinding) { dst.hasBinding = true; dst.set = src.set; dst.slot = src.slot; }
    if (src.hasSemantic) { dst.hasSemantic = true; dst.semantic = src.semantic; }
    if (src.hasLocation) { dst.hasLocation = true; dst.location = src.location; }
    if (src.hasNumThreads) {
        dst.hasNumThreads = true;
        for (int i = 0; i < 3; ++i) dst.numThreads[i] = src.numThreads[i];
    }
    if (src.hasBuiltin) { dst.hasBuiltin = true; dst.builtin = src.builtin; }
}

// ---------------------------------------------------------------------------
// Semantic / built-in tables
// ---------------------------------------------------------------------------

std::string normalizeSemantic(const std::string& s) noexcept {
    std::string r = trim(s);
    for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

// Returns the GLSL built-in name for a system-value semantic, or empty.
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

// Returns the GLSL built-in output variable for a return semantic, or empty.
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

struct Param {
    std::string type;
    std::string name;
    std::string arraySuffix;
    std::string semantic;
    int location = -1;
};

struct Decl {
    std::string type;
    std::string name;
    std::string arraySuffix;
    std::string init;
    Attributes attrs;
    bool isFunction = false;
    std::vector<Param> params;
    std::vector<Token> body;  // body tokens inside the outermost braces
    int line = 1;
};

// ---------------------------------------------------------------------------
// Emitter
// ---------------------------------------------------------------------------

class Emitter {
public:
    Emitter(ALSLTarget target, ShaderStage stage, const char* entryPoint)
        : target_(target), stage_(stage), entryPoint_(entryPoint ? entryPoint : "") {
        beginPreamble();
    }

    bool failed() const noexcept { return failed_; }
    const std::string& error() const noexcept { return error_; }
    const std::string& output() const noexcept { return out_; }

    void fail(int line, const std::string& msg) noexcept {
        if (failed_) return;
        failed_ = true;
        error_ = "line " + std::to_string(line) + ": " + msg;
    }

    const std::string& entryName() const noexcept { return entryPoint_; }
    bool isGlsl() const noexcept { return target_ != ALSLTarget::HLSL; }
    bool isVulkan() const noexcept { return target_ == ALSLTarget::GLSL_VULKAN; }
    bool isEs() const noexcept { return target_ == ALSLTarget::GLSL_ES; }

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
            const std::string arg = templateArg(t);
            return mapType(baseType(t)) + "<" + mapType(arg) + ">";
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
        // HLSL-style vector / matrix types -> GLSL.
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
            if (suffix.size() == 3 && suffix[1] == 'x') {
                return "mat" + suffix;
            }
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

    // Layout qualifier prefix for GLSL bindings (empty for GLES 3.00).
    std::string glslLayout(const Attributes& a, bool uniformBlock,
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

    void beginPreamble() noexcept {
        if (!isGlsl()) return;
        out_ += "#version ";
        if (isVulkan()) out_ += "450 core\n";
        else if (isEs()) out_ += "300 es\n";
        else out_ += "430 core\n";
        out_ += "precision highp float;\nprecision highp int;\n";
    }

    void setHasNamedEntry(bool v) noexcept { hasNamedEntry_ = v; }
    void setEntryIndex(size_t idx) noexcept { entryIndex_ = idx; }
    ShaderStage stage() const noexcept { return stage_; }

    void emitPunctPreproc(const Token& t) noexcept {
        if (!isGlsl()) {
            out_ += t.text;
            out_ += '\n';
            return;
        }
        // GLSL emits its own #version; drop incoming version directives.
        const std::string line = trim(t.text);
        if (startsWith(line, "#version")) return;
        if (startsWith(line, "#extension GL_ARB_shading_language_420pack")) return;
        out_ += t.text;
        out_ += '\n';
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

    // Emit a single top-level declaration. `declIndex` is used to infer the
    // entry point when no explicit entryPoint was supplied.
    void emitGlobal(const Decl& d, size_t declIndex, size_t totalDecls) noexcept {
        if (failed_) return;
        if (d.isFunction) emitFunction(d, declIndex, totalDecls);
        else emitGlobalVariable(d);
    }

    bool isEntryFunction(const Decl& d, size_t declIndex,
                         size_t /*totalDecls*/) const noexcept {
        if (d.attrs.hasNumThreads && stage_ == ShaderStage::Compute) return true;
        return entryIndex_ != static_cast<size_t>(-1) && declIndex == entryIndex_;
    }

    void emitGlobalVariable(const Decl& d) noexcept {
        const std::string& t = d.type;
        const std::string bt = baseType(t);
        const std::string mapped = mapType(t);

        if (!isGlsl()) {
            if (isStructuredBuffer(t) || bt == "ByteAddressBuffer" ||
                bt == "RWByteAddressBuffer" || isSamplerType(bt) ||
                bt == "texture2D" || bt == "texture3D" || bt == "textureCube" ||
                bt == "texture2DArray") {
                std::string reg;
                if (d.attrs.hasBinding) {
                    reg = " : register(" + std::string(1, hlslRegisterClass(t)) +
                          std::to_string(d.attrs.slot) + ", space" +
                          std::to_string(d.attrs.set) + ")";
                }
                out_ += mapped + " " + d.name + d.arraySuffix + reg + ";\n";
            } else {
                std::string sem;
                if (d.attrs.hasSemantic) sem = " : " + d.attrs.semantic;
                out_ += mapped + " " + d.name + d.arraySuffix + sem;
                if (!d.init.empty()) out_ += " = " + d.init;
                out_ += ";\n";
            }
            return;
        }

        // GLSL: sampler states are implicit in combined texture samplers.
        if (isSamplerType(bt) || startsWith(bt, "Sampler")) {
            out_ += "// ALSL sampler state '" + d.name + "' is implicit in GLSL\n";
            return;
        }
        if (bt == "ByteAddressBuffer" || bt == "RWByteAddressBuffer") {
            fail(d.line, "ByteAddressBuffer is not supported on GLSL targets");
            return;
        }
        if (isStructuredBuffer(t)) {
            if (isEs()) {
                fail(d.line, "StructuredBuffer requires GLSL ES 3.10+; GLSL_ES uses ES 3.00");
                return;
            }
            if (isVulkan() && !d.attrs.hasBinding) {
                fail(d.line, "StructuredBuffer requires [[binding(set, slot)]] on Vulkan");
                return;
            }
            std::string layout = glslLayout(d.attrs, false, true);
            if (layout.empty() && d.attrs.hasBinding) {
                layout = "layout(binding = " + std::to_string(d.attrs.slot) + ") ";
            }
            const std::string member = "alsl_data_" + d.name;
            const std::string elem = mapType(templateArg(t));
            out_ += layout + (bt == "RWStructuredBuffer" ? "coherent " : "") +
                    "buffer alsl_sb_" + d.name + " {\n    " + elem +
                    " " + member + "[];\n};\n";
            structuredBufferMember_[d.name] = member;
            return;
        }
        if (bt == "texture2D" || bt == "texture3D" || bt == "textureCube" ||
            bt == "texture2DArray") {
            const std::string layout = glslLayout(d.attrs, false, false);
            if (layout.empty() && !isEs() && d.attrs.hasBinding) {
                out_ += "layout(binding = " + std::to_string(d.attrs.slot) +
                        ") uniform " + mapped + " " + d.name + d.arraySuffix + ";\n";
            } else {
                out_ += layout + "uniform " + mapped + " " + d.name +
                        d.arraySuffix + ";\n";
            }
            return;
        }
        out_ += mapped + " " + d.name + d.arraySuffix;
        if (!d.init.empty()) out_ += " = " + d.init;
        out_ += ";\n";
    }

    void emitCbuffer(const std::string& name, const Attributes& attrs,
                     const std::vector<std::string>& members, int line) noexcept {
        if (failed_) return;
        if (!isGlsl()) {
            std::string reg;
            if (attrs.hasBinding) {
                reg = " : register(b" + std::to_string(attrs.slot) + ", space" +
                      std::to_string(attrs.set) + ")";
            }
            out_ += "cbuffer " + name + reg + " {\n";
            for (const auto& m : members) out_ += "    " + m + "\n";
            out_ += "};\n";
            return;
        }
        if (isVulkan() && !attrs.hasBinding) {
            fail(line, "cbuffer requires [[binding(set, slot)]] on Vulkan");
            return;
        }
        std::string layout = glslLayout(attrs, true, false);
        if (layout.empty() && !isEs() && attrs.hasBinding) {
            layout = "layout(binding = " + std::to_string(attrs.slot) + ") ";
        }
        out_ += layout + "uniform " + name + " {\n";
        for (const auto& m : members) out_ += "    " + m + "\n";
        out_ += "};\n";
    }

    void emitStruct(const std::string& name,
                    const std::vector<std::string>& members) noexcept {
        out_ += "struct " + name + " {\n";
        for (const auto& m : members) out_ += "    " + m + "\n";
        out_ += "};\n";
    }

    struct RewriteCtx {
        bool inEntry = false;
        std::string entryOutVar;
        std::map<std::string, std::string> identSubst;
    };

    static size_t findMatching(const std::vector<Token>& toks, size_t open,
                               size_t end, const char* l, const char* r) noexcept {
        int depth = 0;
        for (size_t i = open; i < end; ++i) {
            if (isPunct(toks[i], l)) ++depth;
            else if (isPunct(toks[i], r)) {
                --depth;
                if (depth == 0) return i;
            }
        }
        return end;
    }

    std::vector<std::pair<size_t, size_t>> splitArgs(
        const std::vector<Token>& toks, size_t open, size_t close) const noexcept {
        std::vector<std::pair<size_t, size_t>> args;
        size_t start = open + 1;
        int depth = 0;
        for (size_t i = open + 1; i < close; ++i) {
            if (isPunct(toks[i], "(") || isPunct(toks[i], "[") ||
                isPunct(toks[i], "[[") || isPunct(toks[i], "<")) ++depth;
            else if (isPunct(toks[i], ")") || isPunct(toks[i], "]") ||
                     isPunct(toks[i], "]]") || isPunct(toks[i], ">")) --depth;
            else if (depth == 0 && isPunct(toks[i], ",")) {
                args.emplace_back(start, i);
                start = i + 1;
            }
        }
        if (start < close) args.emplace_back(start, close);
        return args;
    }

    std::string emitExpr(const std::vector<Token>& toks, size_t a, size_t b,
                         const RewriteCtx& ctx) noexcept {
        std::string s;
        for (size_t i = a; i < b; ++i) {
            const Token& t = toks[i];
            if (failed_) return {};
            if (t.spaceBefore && !s.empty() && s.back() != ' ' && s.back() != '\n') {
                s += ' ';
            }
            if (t.kind == TokKind::Preproc) {
                s += t.text;
                s += '\n';
                continue;
            }
            if (t.kind == TokKind::Ident) {
                if (i + 1 < b && isPunct(toks[i + 1], "(")) {
                    const size_t close = findMatching(toks, i + 1, b, "(", ")");
                    if (close >= b) {
                        fail(t.line, "unbalanced parentheses in call to '" + t.text + "'");
                        return {};
                    }
                    s += emitIntrinsic(t, toks, i + 1, close, ctx);
                    i = close;
                    continue;
                }
                auto sub = ctx.identSubst.find(t.text);
                if (sub != ctx.identSubst.end()) {
                    s += sub->second;
                    continue;
                }
                auto sb = structuredBufferMember_.find(t.text);
                if (isGlsl() && sb != structuredBufferMember_.end() &&
                    i + 1 < b && isPunct(toks[i + 1], "[")) {
                    s += sb->second;
                    continue;
                }
                if (isGlsl()) {
                    bool builtin = false;
                    const std::string glb = glslBuiltinForSemantic(t.text, stage_, builtin);
                    if (builtin) { s += glb; continue; }
                }
                s += mapType(t.text);
                continue;
            }
            s += t.text;
        }
        return s;
    }

    std::string emitIntrinsic(const Token& nameTok, const std::vector<Token>& toks,
                              size_t open, size_t close,
                              const RewriteCtx& ctx) noexcept {
        const std::string n = nameTok.text;
        auto args = splitArgs(toks, open, close);
        std::vector<std::string> a;
        a.reserve(args.size());
        for (const auto& r : args) a.push_back(emitExpr(toks, r.first, r.second, ctx));
        const auto need = [&](size_t count) noexcept {
            if (a.size() != count) {
                fail(nameTok.line, "'" + n + "' expects " + std::to_string(count) +
                                       " argument(s), got " + std::to_string(a.size()));
            }
        };
        const auto join = [&](size_t from, size_t to, const char* sep) noexcept {
            std::string r;
            for (size_t i = from; i < to && i < a.size(); ++i) {
                if (i > from) r += sep;
                r += a[i];
            }
            return r;
        };

        if (n == "mul") {
            need(2);
            if (failed_) return {};
            return isGlsl() ? ("(" + a[0] + " * " + a[1] + ")")
                            : ("mul(" + join(0, 2, ", ") + ")");
        }
        if (n == "texture" || n == "tex") {
            if (isGlsl()) {
                if (a.size() == 2) return "texture(" + a[0] + ", " + a[1] + ")";
                if (a.size() == 3) return "texture(" + a[0] + ", " + a[2] + ")";
                fail(nameTok.line, "'texture' expects 2 or 3 arguments on GLSL");
                return {};
            }
            need(3);
            if (failed_) return {};
            return a[0] + ".Sample(" + a[1] + ", " + a[2] + ")";
        }
        if (n == "textureLod") {
            need(4);
            if (failed_) return {};
            return isGlsl() ? ("textureLod(" + a[0] + ", " + a[2] + ", " + a[3] + ")")
                            : (a[0] + ".SampleLevel(" + a[1] + ", " + a[2] + ", " + a[3] + ")");
        }
        if (n == "textureGrad") {
            need(5);
            if (failed_) return {};
            return isGlsl()
                       ? ("textureGrad(" + a[0] + ", " + a[2] + ", " + a[3] + ", " + a[4] + ")")
                       : (a[0] + ".SampleGrad(" + a[1] + ", " + a[2] + ", " + a[3] + ", " + a[4] + ")");
        }
        if (n == "textureLoad") {
            need(3);
            if (failed_) return {};
            return isGlsl() ? ("texelFetch(" + a[0] + ", " + a[1] + ", " + a[2] + ")")
                            : (a[0] + ".Load(int3(" + a[1] + ", " + a[2] + "))");
        }
        if (n == "saturate") {
            need(1);
            if (failed_) return {};
            return isGlsl() ? ("clamp(" + a[0] + ", 0.0, 1.0)")
                            : ("saturate(" + a[0] + ")");
        }
        if (n == "lerp" || n == "mix") {
            need(3);
            if (failed_) return {};
            return isGlsl() ? ("mix(" + join(0, 3, ", ") + ")")
                            : ("lerp(" + join(0, 3, ", ") + ")");
        }
        if (n == "frac") {
            need(1);
            if (failed_) return {};
            return isGlsl() ? ("fract(" + a[0] + ")") : ("frac(" + a[0] + ")");
        }
        if (n == "atan2") {
            need(2);
            if (failed_) return {};
            return isGlsl() ? ("atan(" + join(0, 2, ", ") + ")")
                            : ("atan2(" + join(0, 2, ", ") + ")");
        }
        if (n == "rsqrt") {
            need(1);
            if (failed_) return {};
            return isGlsl() ? ("inversesqrt(" + a[0] + ")") : ("rsqrt(" + a[0] + ")");
        }
        if (n == "ddx" || n == "ddy") {
            need(1);
            if (failed_) return {};
            return isGlsl() ? (std::string(n == "ddx" ? "dFdx(" : "dFdy(") +
                               a[0] + ")")
                            : (n + "(" + a[0] + ")");
        }
        if (n == "fmod") {
            need(2);
            if (failed_) return {};
            return isGlsl() ? ("mod(" + join(0, 2, ", ") + ")")
                            : ("fmod(" + join(0, 2, ", ") + ")");
        }
        if (isGlsl()) {
            if (n == "asfloat") { need(1); return failed_ ? "" : "uintBitsToFloat(" + a[0] + ")"; }
            if (n == "asint") { need(1); return failed_ ? "" : "floatBitsToInt(" + a[0] + ")"; }
            if (n == "asuint") { need(1); return failed_ ? "" : "floatBitsToUint(" + a[0] + ")"; }
        }
        return mapType(n) + "(" + join(0, a.size(), ", ") + ")";
    }

    // Emit a token range as GLSL statements (handling return -> output var).
    void emitBody(const std::vector<Token>& toks, size_t a, size_t b,
                  const RewriteCtx& ctx) noexcept {
        size_t i = a;
        while (i < b && !failed_) {
            if (isIdent(toks[i], "return") && ctx.inEntry && !ctx.entryOutVar.empty()) {
                size_t end = i + 1;
                int depth = 0;
                while (end < b) {
                    if (isPunct(toks[end], "(") || isPunct(toks[end], "[") ||
                        isPunct(toks[end], "[["))
                        ++depth;
                    else if (isPunct(toks[end], ")") || isPunct(toks[end], "]") ||
                             isPunct(toks[end], "]]"))
                        --depth;
                    else if (depth == 0 && isPunct(toks[end], ";")) break;
                    ++end;
                }
                if (end >= b) {
                    fail(toks[i].line, "unterminated return statement");
                    return;
                }
                out_ += "    " + ctx.entryOutVar + " = " +
                        emitExpr(toks, i + 1, end, ctx) + "; return;\n";
                i = end + 1;
                continue;
            }
            if (toks[i].kind == TokKind::Preproc) {
                emitPunctPreproc(toks[i]);
                ++i;
                continue;
            }
            // Emit up to the next semicolon or closing brace for readable output.
            size_t end = i;
            int depth = 0;
            while (end < b) {
                const Token& t = toks[end];
                if (isPunct(t, "(") || isPunct(t, "[") || isPunct(t, "[["))
                    ++depth;
                else if (isPunct(t, ")") || isPunct(t, "]") || isPunct(t, "]]"))
                    --depth;
                if (depth == 0 && (isPunct(t, ";") || isPunct(t, "{") ||
                                   isPunct(t, "}"))) {
                    ++end;
                    break;
                }
                ++end;
            }
            int balance = 0;
            for (size_t k = i; k < end; ++k) {
                if (isPunct(toks[k], "(") || isPunct(toks[k], "[") ||
                    isPunct(toks[k], "[["))
                    ++balance;
                else if (isPunct(toks[k], ")") || isPunct(toks[k], "]") ||
                         isPunct(toks[k], "]]"))
                    --balance;
                if (balance < 0) {
                    fail(toks[k].line, "unbalanced parentheses or brackets");
                    return;
                }
            }
            if (balance != 0) {
                fail(toks[i].line, "unbalanced parentheses in expression");
                return;
            }
            const std::string piece = emitExpr(toks, i, end, ctx);
            if (failed_) return;
            if (!trim(piece).empty()) out_ += "    " + piece + "\n";
            i = end;
        }
    }

    void emitFunction(const Decl& d, size_t declIndex,
                      size_t totalDecls) noexcept {
        const bool entry = isEntryFunction(d, declIndex, totalDecls);
        const std::string retType = mapType(d.type);

        if (!isGlsl()) {
            if (d.attrs.hasNumThreads) {
                out_ += "[numthreads(" + std::to_string(d.attrs.numThreads[0]) + ", " +
                        std::to_string(d.attrs.numThreads[1]) + ", " +
                        std::to_string(d.attrs.numThreads[2]) + ")]\n";
            }
            const std::string fnName =
                (entry && !entryPoint_.empty() && !hasNamedEntry_)
                    ? entryPoint_ : d.name;
            out_ += retType + " " + fnName + "(";
            for (size_t i = 0; i < d.params.size(); ++i) {
                if (i) out_ += ", ";
                const Param& p = d.params[i];
                out_ += mapType(p.type) + " " + p.name + p.arraySuffix;
                if (!p.semantic.empty()) out_ += " : " + p.semantic;
            }
            out_ += ")";
            if (d.attrs.hasSemantic) out_ += " : " + d.attrs.semantic;
            out_ += " {\n";
            RewriteCtx ctx;
            emitBody(d.body, 0, d.body.size(), ctx);
            out_ += "}\n";
            return;
        }

        // GLSL target
        if (d.attrs.hasNumThreads && stage_ == ShaderStage::Compute) {
            out_ += "layout(local_size_x = " + std::to_string(d.attrs.numThreads[0]) +
                    ", local_size_y = " + std::to_string(d.attrs.numThreads[1]) +
                    ", local_size_z = " + std::to_string(d.attrs.numThreads[2]) +
                    ") in;\n";
        }

        RewriteCtx ctx;
        ctx.inEntry = entry;

        if (!entry) {
            out_ += retType + " " + d.name + "(";
            for (size_t i = 0; i < d.params.size(); ++i) {
                if (i) out_ += ", ";
                const Param& p = d.params[i];
                out_ += mapType(p.type) + " " + p.name + p.arraySuffix;
            }
            out_ += ") {\n";
            emitBody(d.body, 0, d.body.size(), ctx);
            out_ += "}\n";
            return;
        }

        // Entry parameters become global `in` declarations or built-in aliases.
        for (const Param& p : d.params) {
            bool builtin = false;
            const std::string glb =
                glslBuiltinForSemantic(p.semantic, stage_, builtin);
            if (builtin) {
                ctx.identSubst[p.name] = glb;
                continue;
            }
            if (d.attrs.hasBuiltin) ctx.identSubst[p.name] = d.attrs.builtin;
            int loc = p.location >= 0 ? p.location : locationFor(p.semantic);
            // GLSL ES 3.00 only allows explicit locations on vertex inputs;
            // fragment inputs link by name in that profile.
            if (isEs() && stage_ != ShaderStage::Vertex) {
                out_ += "in " + mapType(p.type) + " " + p.name + p.arraySuffix + ";\n";
            } else {
                out_ += "layout(location = " + std::to_string(loc) + ") in " +
                        mapType(p.type) + " " + p.name + p.arraySuffix + ";\n";
            }
        }

        // Entry return value becomes a global `out` declaration or built-in.
        if (d.type != "void") {
            const std::string glb = glslOutputBuiltin(d.attrs.semantic, stage_);
            if (!glb.empty()) {
                ctx.entryOutVar = glb;
            } else {
                const std::string suffix = d.attrs.hasSemantic
                    ? std::to_string(semanticTargetIndex(d.attrs.semantic)) : "0";
                ctx.entryOutVar = "alsl_out" + suffix;
                const int loc = d.attrs.hasLocation
                    ? d.attrs.location
                    : (d.attrs.hasSemantic ? semanticTargetIndex(d.attrs.semantic) : 0);
                out_ += "layout(location = " + std::to_string(loc) + ") out " +
                        retType + " " + ctx.entryOutVar + ";\n";
            }
        }

        out_ += "void main() {\n";
        emitBody(d.body, 0, d.body.size(), ctx);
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
};

// ---------------------------------------------------------------------------
// Declaration parser
// ---------------------------------------------------------------------------

bool parseAttributeList(const std::vector<Token>& toks, size_t& i,
                        Attributes& a, std::string& err) noexcept {
    if (i + 1 >= toks.size() || !isPunct(toks[i], "[[")) return true;
    const int line = toks[i].line;
    size_t j = i + 1;
    while (j < toks.size() && !isPunct(toks[j], "]]")) {
        if (toks[j].kind != TokKind::Ident) {
            err = "line " + std::to_string(toks[j].line) + ": invalid attribute syntax";
            return false;
        }
        const std::string key = toks[j].text;
        ++j;
        if (j >= toks.size() || !isPunct(toks[j], "(")) {
            err = "line " + std::to_string(toks[j < toks.size() ? j : j - 1].line) +
                  ": expected '(' after attribute '" + key + "'";
            return false;
        }
        const size_t open = j;
        const size_t close = Emitter::findMatching(toks, open, toks.size(), "(", ")");
        if (close >= toks.size()) {
            err = "line " + std::to_string(line) + ": unterminated attribute '" + key + "'";
            return false;
        }
        std::vector<std::string> vals;
        size_t k = open + 1;
        while (k < close) {
            if (toks[k].kind == TokKind::String || toks[k].kind == TokKind::Number ||
                toks[k].kind == TokKind::Ident || isPunct(toks[k], "-")) {
                std::string v = toks[k].text;
                if (toks[k].kind == TokKind::String && v.size() >= 2 &&
                    v.front() == '"' && v.back() == '"') {
                    v = v.substr(1, v.size() - 2);
                }
                vals.push_back(v);
                ++k;
            } else if (isPunct(toks[k], ",")) {
                ++k;
            } else {
                err = "line " + std::to_string(toks[k].line) +
                      ": unexpected token in attribute '" + key + "'";
                return false;
            }
        }
        if (key == "binding") {
            if (vals.size() == 1 && parseInt(vals[0], a.slot)) {
                a.hasBinding = true; a.set = 0;
            } else if (vals.size() == 2 && parseInt(vals[0], a.set) &&
                       parseInt(vals[1], a.slot)) {
                a.hasBinding = true;
            } else {
                err = "line " + std::to_string(line) +
                      ": [[binding]] expects (slot) or (set, slot)";
                return false;
            }
        } else if (key == "semantic" || key == "builtin") {
            if (vals.size() != 1) {
                err = "line " + std::to_string(line) + ": [[" + key +
                      "]] expects one string";
                return false;
            }
            if (key == "semantic") { a.hasSemantic = true; a.semantic = vals[0]; }
            else { a.hasBuiltin = true; a.builtin = vals[0]; }
        } else if (key == "location") {
            if (vals.size() != 1 || !parseInt(vals[0], a.location)) {
                err = "line " + std::to_string(line) + ": [[location]] expects an integer";
                return false;
            }
            a.hasLocation = true;
        } else if (key == "numthreads") {
            if (vals.size() != 3 || !parseInt(vals[0], a.numThreads[0]) ||
                !parseInt(vals[1], a.numThreads[1]) ||
                !parseInt(vals[2], a.numThreads[2])) {
                err = "line " + std::to_string(line) +
                      ": [[numthreads]] expects (x, y, z)";
                return false;
            }
            a.hasNumThreads = true;
        } else {
            err = "line " + std::to_string(line) + ": unknown attribute '[[" + key + "]]'";
            return false;
        }
        j = close + 1;
        if (j < toks.size() && isPunct(toks[j], ",")) ++j;
    }
    if (j >= toks.size() || !isPunct(toks[j], "]]")) {
        err = "line " + std::to_string(line) + ": unterminated attribute list";
        return false;
    }
    i = j + 1;
    return true;
}

// Read a type name, including template arguments such as StructuredBuffer<T>.
bool parseTypeName(const std::vector<Token>& toks, size_t& i,
                   std::string& type, std::string& err) noexcept {
    if (i >= toks.size() || toks[i].kind != TokKind::Ident) {
        err = "line " + std::to_string(i < toks.size() ? toks[i].line : 1) +
              ": expected type name";
        return false;
    }
    type = toks[i++].text;
    if (i < toks.size() && isPunct(toks[i], "<")) {
        const size_t close = Emitter::findMatching(toks, i, toks.size(), "<", ">");
        if (close >= toks.size()) {
            err = "line " + std::to_string(toks[i].line) +
                  ": unterminated template argument list";
            return false;
        }
        for (size_t k = i; k <= close; ++k) type += toks[k].text;
        i = close + 1;
    }
    return true;
}

bool parseArraySuffix(const std::vector<Token>& toks, size_t& i,
                      std::string& suffix) noexcept {
    suffix.clear();
    while (i + 1 < toks.size() && isPunct(toks[i], "[")) {
        size_t j = i + 1;
        while (j < toks.size() && !isPunct(toks[j], "]")) ++j;
        if (j >= toks.size()) return false;
        suffix += "[";
        for (size_t k = i + 1; k < j; ++k) suffix += toks[k].text;
        suffix += "]";
        i = j + 1;
    }
    return true;
}

bool parseParam(const std::vector<Token>& toks, size_t& i,
                Param& p, std::string& err) noexcept {
    if (!parseTypeName(toks, i, p.type, err)) return false;
    if (i >= toks.size() || toks[i].kind != TokKind::Ident) {
        err = "line " + std::to_string(i < toks.size() ? toks[i].line : 1) +
              ": expected parameter name";
        return false;
    }
    p.name = toks[i++].text;
    if (!parseArraySuffix(toks, i, p.arraySuffix)) {
        err = "line " + std::to_string(toks[i].line) + ": unterminated array suffix";
        return false;
    }
    Attributes a;
    while (i < toks.size() && isPunct(toks[i], "[[")) {
        if (!parseAttributeList(toks, i, a, err)) return false;
    }
    if (i < toks.size() && isPunct(toks[i], ":")) {
        ++i;
        if (i >= toks.size() || toks[i].kind != TokKind::Ident) {
            err = "line " + std::to_string(toks[i < toks.size() ? i : i - 1].line) +
                  ": expected semantic after ':'";
            return false;
        }
        p.semantic = toks[i++].text;
    }
    if (a.hasSemantic) p.semantic = a.semantic;
    if (a.hasLocation) p.location = a.location;
    return true;
}

// Parse struct/cbuffer body into target-ready member declaration strings.
bool parseMemberBlock(const std::vector<Token>& toks, size_t& i,
                      Emitter& em, bool isCbuffer,
                      std::vector<std::string>& outMembers,
                      std::string& err) noexcept {
    if (i >= toks.size() || !isPunct(toks[i], "{")) {
        err = "line " + std::to_string(i < toks.size() ? toks[i].line : 1) +
              ": expected '{'";
        return false;
    }
    ++i;
    while (i < toks.size() && !isPunct(toks[i], "}")) {
        Attributes a;
        while (i < toks.size() && isPunct(toks[i], "[[")) {
            if (!parseAttributeList(toks, i, a, err)) return false;
        }
        if (isPunct(toks[i], ";")) { ++i; continue; }
        std::string type;
        if (!parseTypeName(toks, i, type, err)) return false;
        if (i >= toks.size() || toks[i].kind != TokKind::Ident) {
            err = "line " + std::to_string(i < toks.size() ? toks[i].line : 1) +
                  ": expected member name";
            return false;
        }
        std::string name = toks[i++].text;
        Attributes post;
        while (i < toks.size() && isPunct(toks[i], "[[")) {
            if (!parseAttributeList(toks, i, post, err)) return false;
        }
        appendAttributes(a, post);
        std::string semantic;
        if (i < toks.size() && isPunct(toks[i], ":")) {
            ++i;
            if (i >= toks.size() || toks[i].kind != TokKind::Ident) {
                err = "line " + std::to_string(toks[i < toks.size() ? i : i - 1].line) +
                      ": expected semantic after ':'";
                return false;
            }
            semantic = toks[i++].text;
        }
        if (a.hasSemantic) semantic = a.semantic;
        std::string suffix;
        if (!parseArraySuffix(toks, i, suffix)) {
            err = "line " + std::to_string(toks[i].line) + ": unterminated array suffix";
            return false;
        }
        if (i >= toks.size() || !isPunct(toks[i], ";")) {
            err = "line " + std::to_string(i < toks.size() ? toks[i].line : 1) +
                  ": expected ';' after member declaration";
            return false;
        }
        ++i;
        std::string line = em.mapType(type) + " " + name + suffix;
        if (!em.isGlsl() && !isCbuffer && !semantic.empty()) line += " : " + semantic;
        outMembers.push_back(line + ";");
    }
    if (i >= toks.size()) {
        err = "line " + std::to_string(toks.back().line) + ": unterminated block";
        return false;
    }
    ++i;  // '}'
    if (i < toks.size() && isPunct(toks[i], ";")) ++i;
    return true;
}

bool parseTranslationUnit(const std::vector<Token>& toks, Emitter& em,
                          std::string& err) noexcept {
    std::vector<Decl> decls;
    size_t i = 0;
    while (i < toks.size() && toks[i].kind != TokKind::End) {
        if (isPunct(toks[i], ";")) { ++i; continue; }
        if (toks[i].kind == TokKind::Preproc) {
            em.emitPunctPreproc(toks[i]);
            ++i;
            continue;
        }
        Attributes attrs;
        while (i < toks.size() && isPunct(toks[i], "[[")) {
            if (!parseAttributeList(toks, i, attrs, err)) return false;
        }
        if (i >= toks.size() || toks[i].kind == TokKind::End) break;

        if (isIdent(toks[i], "cbuffer")) {
            const int line = toks[i].line;
            ++i;
            if (i >= toks.size() || toks[i].kind != TokKind::Ident) {
                err = "line " + std::to_string(line) + ": expected cbuffer name";
                return false;
            }
            const std::string name = toks[i++].text;
            Attributes post;
            while (i < toks.size() && isPunct(toks[i], "[[")) {
                if (!parseAttributeList(toks, i, post, err)) return false;
            }
            appendAttributes(attrs, post);
            std::vector<std::string> members;
            if (!parseMemberBlock(toks, i, em, true, members, err)) return false;
            em.emitCbuffer(name, attrs, members, line);
            continue;
        }
        if (isIdent(toks[i], "struct")) {
            ++i;
            if (i >= toks.size() || toks[i].kind != TokKind::Ident) {
                err = "line " + std::to_string(toks[i < toks.size() ? i : i - 1].line) +
                      ": expected struct name";
                return false;
            }
            const std::string name = toks[i++].text;
            std::vector<std::string> members;
            if (!parseMemberBlock(toks, i, em, false, members, err)) return false;
            em.emitStruct(name, members);
            continue;
        }

        Decl d;
        d.line = toks[i].line;
        d.attrs = attrs;
        if (!parseTypeName(toks, i, d.type, err)) return false;
        if (i >= toks.size() || toks[i].kind != TokKind::Ident) {
            err = "line " + std::to_string(i < toks.size() ? toks[i].line : 1) +
                  ": expected declaration name";
            return false;
        }
        d.name = toks[i++].text;

        Attributes post;
        while (i < toks.size() && isPunct(toks[i], "[[")) {
            if (!parseAttributeList(toks, i, post, err)) return false;
        }
        appendAttributes(d.attrs, post);
        if (i < toks.size() && isPunct(toks[i], ":")) {
            ++i;
            if (i >= toks.size() || toks[i].kind != TokKind::Ident) {
                err = "line " + std::to_string(toks[i < toks.size() ? i : i - 1].line) +
                      ": expected semantic after ':'";
                return false;
            }
            d.attrs.hasSemantic = true;
            d.attrs.semantic = toks[i++].text;
        }
        if (!parseArraySuffix(toks, i, d.arraySuffix)) {
            err = "line " + std::to_string(toks[i].line) + ": unterminated array suffix";
            return false;
        }
        while (i < toks.size() && isPunct(toks[i], "[[")) {
            if (!parseAttributeList(toks, i, post, err)) return false;
            appendAttributes(d.attrs, post);
        }

        if (i < toks.size() && isPunct(toks[i], "(")) {
            d.isFunction = true;
            ++i;
            while (i < toks.size() && !isPunct(toks[i], ")")) {
                if (isPunct(toks[i], ",")) { ++i; continue; }
                Param p;
                if (!parseParam(toks, i, p, err)) return false;
                d.params.push_back(p);
            }
            if (i >= toks.size() || !isPunct(toks[i], ")")) {
                err = "line " + std::to_string(d.line) + ": unterminated parameter list";
                return false;
            }
            ++i;
            Attributes fnPost;
            while (i < toks.size() && isPunct(toks[i], "[[")) {
                if (!parseAttributeList(toks, i, fnPost, err)) return false;
                appendAttributes(d.attrs, fnPost);
            }
            if (i < toks.size() && isPunct(toks[i], ":")) {
                ++i;
                if (i >= toks.size() || toks[i].kind != TokKind::Ident) {
                    err = "line " + std::to_string(toks[i < toks.size() ? i : i - 1].line) +
                          ": expected return semantic after ':'";
                    return false;
                }
                d.attrs.hasSemantic = true;
                d.attrs.semantic = toks[i++].text;
            }
            if (i < toks.size() && isPunct(toks[i], ";")) { ++i; continue; }
            if (i >= toks.size() || !isPunct(toks[i], "{")) {
                err = "line " + std::to_string(i < toks.size() ? toks[i].line : 1) +
                      ": expected '{' or ';' after function signature";
                return false;
            }
            const size_t open = i++;
            const size_t close = Emitter::findMatching(toks, open, toks.size(), "{", "}");
            if (close >= toks.size()) {
                err = "line " + std::to_string(toks[open].line) +
                      ": unterminated function body";
                return false;
            }
            d.body.assign(toks.begin() + static_cast<std::ptrdiff_t>(open + 1),
                          toks.begin() + static_cast<std::ptrdiff_t>(close));
            i = close + 1;
        } else {
            if (i < toks.size() && isPunct(toks[i], "=")) {
                ++i;
                size_t start = i;
                int depth = 0;
                while (i < toks.size()) {
                    if (isPunct(toks[i], "(") || isPunct(toks[i], "[")) ++depth;
                    else if (isPunct(toks[i], ")") || isPunct(toks[i], "]")) --depth;
                    else if (depth == 0 && isPunct(toks[i], ";")) break;
                    ++i;
                }
                for (size_t k = start; k < i; ++k) {
                    if (k > start) d.init += ' ';
                    d.init += toks[k].text;
                }
            }
            if (i >= toks.size() || !isPunct(toks[i], ";")) {
                err = "line " + std::to_string(i < toks.size() ? toks[i].line : 1) +
                      ": expected ';' after declaration";
                return false;
            }
            ++i;
        }
        decls.push_back(std::move(d));
    }

    const std::string requestedEntry = em.entryName();
    size_t entryIdx = static_cast<size_t>(-1);
    for (size_t idx = 0; idx < decls.size(); ++idx) {
        if (decls[idx].isFunction && !requestedEntry.empty() &&
            decls[idx].name == requestedEntry) {
            em.setHasNamedEntry(true);
            entryIdx = idx;
            break;
        }
    }
    if (entryIdx == static_cast<size_t>(-1)) {
        const char* defaultName = nullptr;
        switch (em.stage()) {
            case ShaderStage::Vertex: defaultName = "vertex_main"; break;
            case ShaderStage::Fragment: defaultName = "fragment_main"; break;
            case ShaderStage::Compute: defaultName = "compute_main"; break;
            case ShaderStage::RayGeneration: defaultName = "raygen_main"; break;
            case ShaderStage::Miss: defaultName = "miss_main"; break;
            case ShaderStage::ClosestHit: defaultName = "closesthit_main"; break;
            default: break;
        }
        if (defaultName) {
            for (size_t idx = 0; idx < decls.size(); ++idx) {
                if (decls[idx].isFunction && decls[idx].name == defaultName) {
                    entryIdx = idx;
                    break;
                }
            }
        }
    }
    if (entryIdx == static_cast<size_t>(-1)) {
        for (size_t idx = decls.size(); idx > 0; --idx) {
            if (decls[idx - 1].isFunction) { entryIdx = idx - 1; break; }
        }
    }
    em.setEntryIndex(entryIdx);
    for (size_t idx = 0; idx < decls.size() && !em.failed(); ++idx) {
        em.emitGlobal(decls[idx], idx, decls.size());
    }
    return !em.failed();
}

// ---------------------------------------------------------------------------
// Built-in ALSL examples (v2 syntax)
// ---------------------------------------------------------------------------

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

}  // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

const char* alslTargetName(ALSLTarget target) noexcept {
    switch (target) {
        case ALSLTarget::HLSL: return "HLSL";
        case ALSLTarget::GLSL: return "GLSL";
        case ALSLTarget::GLSL_ES: return "GLSL_ES";
        case ALSLTarget::GLSL_VULKAN: return "GLSL_VULKAN";
    }
    return "UNKNOWN";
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
    bool lexOk = false;
    const std::vector<Token> toks = lex(std::string(source, sourceSize), lexOk);
    if (!lexOk) {
        outLog = toks.empty() ? "lexer failure" : toks.back().text;
        return {};
    }
    Emitter em(target, stage, entryPoint);
    std::string err;
    if (!parseTranslationUnit(toks, em, err)) {
        outLog = err.empty() ? em.error() : err;
        return {};
    }
    return em.output();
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
