// Copyright (c) 2026 bgzsdzzl
// ALSL semantic checker and constant folder implementation.
#include "Semantic.h"
#include "Lexer.h"

#include <cctype>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace aether_lumina_rhi {
namespace alsl_detail {
namespace {

bool isValidBaseType(const std::string& t,
                     const std::set<std::string>& structs) noexcept {
    static const std::set<std::string> kBase = {
        "void", "bool", "int", "uint", "float", "half", "double",
        "texture2D", "texture3D", "textureCube", "texture2DArray",
        "sampler2D", "sampler3D", "samplerCube", "sampler",
        "SamplerState", "SamplerComparisonState",
        "StructuredBuffer", "RWStructuredBuffer",
        "ByteAddressBuffer", "RWByteAddressBuffer",
        "vec2", "vec3", "vec4", "ivec2", "ivec3", "ivec4",
        "uvec2", "uvec3", "uvec4", "bvec2", "bvec3", "bvec4",
        "mat2x2", "mat3x3", "mat4x4",
    };
    if (kBase.count(t) > 0 || structs.count(t) > 0) return true;
    // HLSL-style vector / matrix types: float2..4, int3, half3x3, ...
    for (const char* prefix : {"float", "half", "int", "uint", "bool"}) {
        const std::string p(prefix);
        if (t.compare(0, p.size(), p) != 0) continue;
        const std::string suffix = t.substr(p.size());
        if (suffix.size() == 1 && suffix[0] >= '2' && suffix[0] <= '4')
            return true;
        if (suffix.size() == 3 && suffix[1] == 'x' &&
            suffix[0] >= '2' && suffix[0] <= '4' &&
            suffix[2] >= '2' && suffix[2] <= '4')
            return true;
    }
    return false;
}

bool isSamplerType(const std::string& t) noexcept {
    return t == "sampler2D" || t == "sampler3D" || t == "samplerCube" ||
           t == "sampler" || t == "SamplerState" ||
           t == "SamplerComparisonState";
}

char registerClass(const std::string& t) noexcept {
    if (isSamplerType(t)) return 's';
    if (t == "RWStructuredBuffer" || t == "RWByteAddressBuffer" ||
        t == "RWTexture2D") return 'u';
    return 't';
}

int intrinsicArity(const std::string& name, int& maxArgs) noexcept {
    maxArgs = -1;
    if (name == "mul" || name == "lerp" || name == "mix" || name == "atan2" ||
        name == "fmod" || name == "texture") {
        if (name == "texture") { maxArgs = 3; return 2; }
        return 2;  // texture accepts 2..3; others accept exactly 2/3
    }
    if (name == "saturate" || name == "frac" || name == "rsqrt" ||
        name == "ddx" || name == "ddy" || name == "asfloat" ||
        name == "asint" || name == "asuint") {
        return 1;
    }
    if (name == "textureLod") return 4;
    if (name == "textureGrad") return 5;
    if (name == "textureLoad") return 3;
    if (name == "tex") { maxArgs = 3; return 2; }
    return -1;  // unknown / user function / constructor
}

bool isAssignOp(const std::string& op) noexcept {
    return op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" ||
           op == "%=" || op == "&=" || op == "|=" || op == "^=" ||
           op == "<<=" || op == ">>=";
}

bool isNumericLiteral(const std::string& s) noexcept {
    if (s.empty()) return false;
    bool digit = false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (isDigit(s[i])) digit = true;
        else if (s[i] == '.' || s[i] == 'e' || s[i] == 'E' ||
                 s[i] == '+' || s[i] == '-' || s[i] == 'x' || s[i] == 'X' ||
                 (std::isalnum(static_cast<unsigned char>(s[i])) != 0)) {
        } else return false;
    }
    return digit;
}

bool tryNumber(const std::string& s, double& out) noexcept {
    try {
        size_t pos = 0;
        out = std::stod(s, &pos);
        return pos == s.size();
    } catch (...) {
        return false;
    }
}

std::string formatNumber(double v) noexcept {
    if (v == static_cast<double>(static_cast<long long>(v))) {
        return std::to_string(static_cast<long long>(v));
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.9g", v);
    return buf;
}

class Checker {
public:
    Checker(ALSLTarget target, ShaderStage stage) noexcept
        : target_(target), stage_(stage) {}

    SemanticResult run(AstTranslationUnit& unit) noexcept {
        for (const auto& d : unit.decls) {
            if (d.kind == AstDecl::Kind::Struct) structs_.insert(d.name);
        }
        for (auto& d : unit.decls) {
            if (failed_) break;
            switch (d.kind) {
                case AstDecl::Kind::Cbuffer:
                    checkCbuffer(d);
                    break;
                case AstDecl::Kind::Struct:
                    checkStruct(d);
                    break;
                case AstDecl::Kind::Variable:
                    checkVariable(d);
                    break;
                case AstDecl::Kind::Function:
                    checkFunction(d);
                    break;
                case AstDecl::Kind::Preproc:
                    break;
            }
            foldStmt(d.body);
        }
        SemanticResult res;
        res.ok = !failed_;
        res.log = error_;
        return res;
    }

private:
    void fail(int line, const std::string& msg) noexcept {
        if (failed_) return;
        failed_ = true;
        error_ = "line " + std::to_string(line) + ": " + msg;
    }

    void checkType(const AstType& t, int line) noexcept {
        if (!isValidBaseType(t.name, structs_)) {
            fail(line, "unknown type '" + t.name + "'");
            return;
        }
        const bool needsTemplate = t.name == "StructuredBuffer" ||
                                   t.name == "RWStructuredBuffer";
        if (needsTemplate && t.templateArgs.size() != 1) {
            fail(line, "'" + t.name + "' requires one template argument");
            return;
        }
        for (const auto& arg : t.templateArgs) checkType(arg, line);
    }

    void applyAttributes(int line, const std::string& type,
                         const std::vector<AstAttribute>& attrs,
                         std::string& semantic, int& location) noexcept {
        bool hasBinding = false;
        int set = 0, slot = 0;
        for (const auto& a : attrs) {
            switch (a.kind) {
                case AstAttribute::Kind::Semantic: semantic = a.text; break;
                case AstAttribute::Kind::Location: location = a.location; break;
                case AstAttribute::Kind::Binding:
                    hasBinding = true; set = a.set; slot = a.slot;
                    break;
                case AstAttribute::Kind::NumThreads:
                    if (stage_ != ShaderStage::Compute &&
                        (a.numThreads[0] != 1 || a.numThreads[1] != 1 ||
                         a.numThreads[2] != 1)) {
                        fail(line, "[[numthreads]] is only valid for compute stage");
                    }
                    break;
                case AstAttribute::Kind::Builtin: break;
            }
        }
        if (!hasBinding) return;
        if (target_ == ALSLTarget::GLSL_ES) return;
        if (target_ == ALSLTarget::GLSL_VULKAN &&
            (type == "cbuffer" || type == "StructuredBuffer" ||
             type == "RWStructuredBuffer")) {
            // Binding required for Vulkan descriptor layout.
        }
        std::string key;
        if (target_ == ALSLTarget::HLSL) {
            key = "space" + std::to_string(set) + ":" +
                  registerClass(type) + std::to_string(slot);
        } else {
            key = "set" + std::to_string(set) + ":binding" +
                  std::to_string(slot);
        }
        if (!bindings_.insert(key).second) {
            fail(line, "duplicate binding " + key);
        }
    }

    void checkCbuffer(const AstDecl& d) noexcept {
        if (!globalNames_.insert(d.name).second) {
            fail(d.line, "duplicate declaration '" + d.name + "'");
            return;
        }
        std::string sem;
        int loc = -1;
        applyAttributes(d.line, "cbuffer", d.attrs, sem, loc);
        std::set<std::string> members;
        for (const auto& m : d.members) {
            checkType(m.type, m.line);
            if (!members.insert(m.name).second)
                fail(m.line, "duplicate cbuffer member '" + m.name + "'");
        }
    }

    void checkStruct(const AstDecl& d) noexcept {
        if (!globalNames_.insert(d.name).second) {
            fail(d.line, "duplicate declaration '" + d.name + "'");
            return;
        }
        std::set<std::string> members;
        for (const auto& m : d.members) {
            checkType(m.type, m.line);
            if (!members.insert(m.name).second)
                fail(m.line, "duplicate struct member '" + m.name + "'");
        }
    }

    void checkVariable(const AstDecl& d) noexcept {
        if (!globalNames_.insert(d.name).second) {
            fail(d.line, "duplicate declaration '" + d.name + "'");
            return;
        }
        checkType(d.type, d.line);
        if (target_ == ALSLTarget::GLSL_ES &&
            (d.type.name == "StructuredBuffer" ||
             d.type.name == "RWStructuredBuffer" ||
             d.type.name == "ByteAddressBuffer" ||
             d.type.name == "RWByteAddressBuffer")) {
            fail(d.line, d.type.name +
                             " requires GLSL ES 3.10+; GLSL_ES uses ES 3.00");
            return;
        }
        std::string sem;
        int loc = -1;
        applyAttributes(d.line, d.type.name, d.attrs, sem, loc);
    }

    void checkFunction(const AstDecl& d) noexcept {
        if (!globalNames_.insert(d.name).second) {
            fail(d.line, "duplicate declaration '" + d.name + "'");
            return;
        }
        checkType(d.type, d.line);
        std::string sem;
        int loc = -1;
        applyAttributes(d.line, d.type.name, d.attrs, sem, loc);
        std::set<std::string> params;
        for (const auto& p : d.params) {
            checkType(p.type, p.line);
            if (!params.insert(p.name).second)
                fail(p.line, "duplicate parameter '" + p.name + "'");
        }
        for (const auto& s : d.body) checkStmt(s.get());
    }

    void checkStmt(const AstStmt* s) noexcept {
        if (!s || failed_) return;
        switch (s->kind) {
            case AstStmt::Kind::VarDecl:
                checkType(s->type, s->line);
                checkExpr(s->expr.get());
                break;
            case AstStmt::Kind::ExprStmt:
            case AstStmt::Kind::Return:
                checkExpr(s->expr.get());
                break;
            case AstStmt::Kind::If:
            case AstStmt::Kind::While:
                checkExpr(s->cond.get());
                for (const auto& c : s->body) checkStmt(c.get());
                for (const auto& c : s->elseBody) checkStmt(c.get());
                break;
            case AstStmt::Kind::For:
                checkStmt(s->init.get());
                checkExpr(s->cond.get());
                checkExpr(s->step.get());
                for (const auto& c : s->body) checkStmt(c.get());
                break;
            case AstStmt::Kind::Block:
                for (const auto& c : s->body) checkStmt(c.get());
                break;
            case AstStmt::Kind::Empty:
                break;
        }
    }

    void checkExpr(const AstExpr* e) noexcept {
        if (!e || failed_) return;
        switch (e->kind) {
            case AstExpr::Kind::Binary:
                if (isAssignOp(e->op) && e->args.size() == 2) {
                    const AstExpr* lhs = e->args[0].get();
                    if (lhs->kind != AstExpr::Kind::Ident &&
                        lhs->kind != AstExpr::Kind::Index &&
                        lhs->kind != AstExpr::Kind::Member) {
                        fail(e->line, "invalid assignment target");
                    }
                }
                break;
            case AstExpr::Kind::Call: {
                if (e->args.empty() || e->args[0]->kind != AstExpr::Kind::Ident)
                    break;
                const std::string& name = e->args[0]->text;
                int minA = intrinsicArity(name, maxArgs_);
                if (minA < 0) break;
                const int count = static_cast<int>(e->args.size()) - 1;
                if (count < minA || (maxArgs_ >= 0 && count > maxArgs_)) {
                    fail(e->line, "'" + name + "' expects " +
                                      (maxArgs_ == minA
                                           ? std::to_string(minA)
                                           : std::to_string(minA) + ".." +
                                                 std::to_string(maxArgs_)) +
                                      " argument(s), got " + std::to_string(count));
                }
                break;
            }
            case AstExpr::Kind::Cast:
                checkType(e->castType, e->line);
                break;
            default:
                break;
        }
        for (const auto& arg : e->args) checkExpr(arg.get());
    }

    // Fold pure numeric constant expressions in place.
    AstExprPtr foldExpr(AstExprPtr e) noexcept {
        if (!e) return e;
        for (auto& arg : e->args) arg = foldExpr(std::move(arg));
        if (e->kind == AstExpr::Kind::Unary && !e->args.empty() &&
            e->args[0]->kind == AstExpr::Kind::Literal) {
            double v = 0.0;
            if (!tryNumber(e->args[0]->text, v)) return e;
            double r = 0.0;
            bool ok = true;
            if (e->op == "-") r = -v;
            else if (e->op == "+") r = v;
            else if (e->op == "!") r = (v == 0.0) ? 1.0 : 0.0;
            else ok = false;
            if (ok) {
                auto lit = std::make_unique<AstExpr>();
                lit->kind = AstExpr::Kind::Literal;
                lit->line = e->line;
                lit->text = formatNumber(r);
                return lit;
            }
        }
        if (e->kind == AstExpr::Kind::Binary && e->args.size() == 2 &&
            e->args[0]->kind == AstExpr::Kind::Literal &&
            e->args[1]->kind == AstExpr::Kind::Literal &&
            isNumericLiteral(e->args[0]->text) &&
            isNumericLiteral(e->args[1]->text)) {
            double a = 0.0, b = 0.0;
            if (!tryNumber(e->args[0]->text, a) ||
                !tryNumber(e->args[1]->text, b)) return e;
            double r = 0.0;
            const std::string& op = e->op;
            bool ok = true;
            if (op == "+") r = a + b;
            else if (op == "-") r = a - b;
            else if (op == "*") r = a * b;
            else if (op == "/" && b != 0.0) r = a / b;
            else if (op == "%" && b != 0.0)
                r = static_cast<double>(static_cast<long long>(a) %
                                        static_cast<long long>(b));
            else if (op == "==") r = (a == b) ? 1.0 : 0.0;
            else if (op == "!=") r = (a != b) ? 1.0 : 0.0;
            else if (op == "<") r = (a < b) ? 1.0 : 0.0;
            else if (op == "<=") r = (a <= b) ? 1.0 : 0.0;
            else if (op == ">") r = (a > b) ? 1.0 : 0.0;
            else if (op == ">=") r = (a >= b) ? 1.0 : 0.0;
            else if (op == "&&") r = (a != 0.0 && b != 0.0) ? 1.0 : 0.0;
            else if (op == "||") r = (a != 0.0 || b != 0.0) ? 1.0 : 0.0;
            else ok = false;
            if (ok) {
                auto lit = std::make_unique<AstExpr>();
                lit->kind = AstExpr::Kind::Literal;
                lit->line = e->line;
                lit->text = formatNumber(r);
                return lit;
            }
        }
        return e;
    }

    void foldStmt(std::vector<AstStmtPtr>& body) noexcept {
        for (auto& s : body) {
            if (!s) continue;
            s->expr = foldExpr(std::move(s->expr));
            s->cond = foldExpr(std::move(s->cond));
            s->step = foldExpr(std::move(s->step));
            if (s->init) {
                std::vector<AstStmtPtr> one;
                one.push_back(std::move(s->init));
                foldStmt(one);
                s->init = std::move(one[0]);
            }
            foldStmt(s->body);
            foldStmt(s->elseBody);
        }
    }

    ALSLTarget target_;
    ShaderStage stage_;
    bool failed_ = false;
    std::string error_;
    int maxArgs_ = -1;
    std::set<std::string> structs_;
    std::set<std::string> globalNames_;
    std::set<std::string> bindings_;
};

}  // namespace

SemanticResult analyzeAst(AstTranslationUnit& unit, ALSLTarget target,
                          ShaderStage stage) noexcept {
    return Checker(target, stage).run(unit);
}

}  // namespace alsl_detail

std::string AstType::toString() const noexcept {
    if (templateArgs.empty()) return name;
    std::string s = name + "<";
    for (size_t i = 0; i < templateArgs.size(); ++i) {
        if (i) s += ", ";
        s += templateArgs[i].toString();
    }
    return s + ">";
}

}  // namespace aether_lumina_rhi
