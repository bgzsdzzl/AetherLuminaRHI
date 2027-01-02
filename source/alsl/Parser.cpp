// Copyright (c) 2026 bgzsdzzl
// ALSL recursive-descent parser implementation.
#include "Parser.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>
#include <utility>

namespace aether_lumina_rhi {
namespace alsl_detail {
namespace {

const std::set<std::string>& knownTypes() noexcept {
    static const std::set<std::string> types = {
        "void", "bool", "int", "uint", "float", "half", "double",
        "float2", "float3", "float4", "int2", "int3", "int4",
        "uint2", "uint3", "uint4", "bool2", "bool3", "bool4",
        "half2", "half3", "half4",
        "float2x2", "float2x3", "float2x4", "float3x2", "float3x3", "float3x4",
        "float4x2", "float4x3", "float4x4",
        "half2x2", "half3x3", "half4x4",
        "vec2", "vec3", "vec4", "ivec2", "ivec3", "ivec4",
        "uvec2", "uvec3", "uvec4", "bvec2", "bvec3", "bvec4",
        "mat2x2", "mat3x3", "mat4x4",
        "texture2D", "texture3D", "textureCube", "texture2DArray",
        "sampler2D", "sampler3D", "samplerCube", "sampler",
        "SamplerState", "SamplerComparisonState",
        "StructuredBuffer", "RWStructuredBuffer",
        "ByteAddressBuffer", "RWByteAddressBuffer",
    };
    return types;
}

int binaryPrecedence(const std::string& op) noexcept {
    if (op == "||") return 1;
    if (op == "&&") return 2;
    if (op == "|") return 3;
    if (op == "^") return 4;
    if (op == "&") return 5;
    if (op == "==" || op == "!=") return 6;
    if (op == "<" || op == ">" || op == "<=" || op == ">=") return 7;
    if (op == "<<" || op == ">>") return 8;
    if (op == "+" || op == "-") return 9;
    if (op == "*" || op == "/" || op == "%") return 10;
    return 0;
}

bool isAssignOp(const std::string& op) noexcept {
    return op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" ||
           op == "%=" || op == "&=" || op == "|=" || op == "^=" ||
           op == "<<=" || op == ">>=";
}

class Parser {
public:
    explicit Parser(const std::vector<Token>& toks) : toks_(toks) {}

    ParseOutput run() noexcept {
        parseTranslationUnit();
        ParseOutput out;
        out.ok = !failed_;
        out.unit = std::move(unit_);
        out.log = error_;
        return out;
    }

private:
    const Token& peek(size_t offset = 0) const noexcept {
        const size_t i = std::min(pos_ + offset, toks_.size() - 1);
        return toks_[i];
    }
    bool atEnd() const noexcept { return peek().kind == TokKind::End; }
    const Token& advance() noexcept {
        const Token& t = peek();
        if (!atEnd()) ++pos_;
        return t;
    }
    void fail(int line, const std::string& msg) noexcept {
        if (failed_) return;
        failed_ = true;
        error_ = "line " + std::to_string(line) + ": " + msg;
    }
    bool expectPunct(const char* p) noexcept {
        if (isPunct(peek(), p)) { advance(); return true; }
        fail(peek().line, std::string("expected '") + p + "'");
        return false;
    }
    bool isKnownType(const Token& t) const noexcept {
        return t.kind == TokKind::Ident && knownTypes().count(t.text) > 0;
    }

    // -----------------------------------------------------------------------
    // Attributes
    // -----------------------------------------------------------------------

    bool parseAttributes(std::vector<AstAttribute>& out) noexcept {
        while (!failed_ && isPunct(peek(), "[[")) {
            const int line = peek().line;
            advance();
            while (!failed_ && !isPunct(peek(), "]]") && !atEnd()) {
                if (peek().kind != TokKind::Ident) {
                    fail(peek().line, "invalid attribute syntax");
                    return false;
                }
                const std::string key = advance().text;
                if (!expectPunct("(")) return false;
                std::vector<std::string> vals;
                while (!failed_ && !isPunct(peek(), ")") && !atEnd()) {
                    const Token& t = peek();
                    if (t.kind == TokKind::String || t.kind == TokKind::Number ||
                        t.kind == TokKind::Ident || isPunct(t, "-")) {
                        std::string v = t.text;
                        if (t.kind == TokKind::String && v.size() >= 2 &&
                            v.front() == '"' && v.back() == '"') {
                            v = v.substr(1, v.size() - 2);
                        }
                        vals.push_back(v);
                        advance();
                    } else if (isPunct(t, ",")) {
                        advance();
                    } else {
                        fail(t.line, "unexpected token in attribute '" + key + "'");
                        return false;
                    }
                }
                if (!expectPunct(")")) return false;
                AstAttribute attr;
                attr.line = line;
                if (key == "binding") {
                    attr.kind = AstAttribute::Kind::Binding;
                    if (vals.size() == 1 && parseInt(vals[0], attr.slot)) {
                        attr.set = 0;
                    } else if (vals.size() == 2 && parseInt(vals[0], attr.set) &&
                               parseInt(vals[1], attr.slot)) {
                    } else {
                        fail(line, "[[binding]] expects (slot) or (set, slot)");
                        return false;
                    }
                } else if (key == "semantic" || key == "builtin") {
                    if (vals.size() != 1) {
                        fail(line, "[[" + key + "]] expects one string");
                        return false;
                    }
                    attr.kind = key == "semantic" ? AstAttribute::Kind::Semantic
                                                  : AstAttribute::Kind::Builtin;
                    attr.text = vals[0];
                } else if (key == "location") {
                    if (vals.size() != 1 || !parseInt(vals[0], attr.location)) {
                        fail(line, "[[location]] expects an integer");
                        return false;
                    }
                    attr.kind = AstAttribute::Kind::Location;
                } else if (key == "numthreads") {
                    if (vals.size() != 3 || !parseInt(vals[0], attr.numThreads[0]) ||
                        !parseInt(vals[1], attr.numThreads[1]) ||
                        !parseInt(vals[2], attr.numThreads[2])) {
                        fail(line, "[[numthreads]] expects (x, y, z)");
                        return false;
                    }
                    attr.kind = AstAttribute::Kind::NumThreads;
                } else {
                    fail(line, "unknown attribute '[[" + key + "]]'");
                    return false;
                }
                out.push_back(attr);
                if (isPunct(peek(), ",")) advance();
            }
            if (!expectPunct("]]")) return false;
        }
        return !failed_;
    }

    bool parseType(AstType& out) noexcept {
        if (peek().kind != TokKind::Ident) {
            fail(peek().line, "expected type name");
            return false;
        }
        out.line = peek().line;
        out.name = advance().text;
        if (isPunct(peek(), "<")) {
            advance();
            while (!failed_ && !isPunct(peek(), ">") && !atEnd()) {
                AstType arg;
                if (!parseType(arg)) return false;
                out.templateArgs.push_back(std::move(arg));
                if (isPunct(peek(), ",")) advance();
            }
            if (!expectPunct(">")) return false;
        }
        return !failed_;
    }

    std::string parseArraySuffix() noexcept {
        std::string suffix;
        while (isPunct(peek(), "[")) {
            size_t j = pos_ + 1;
            while (j < toks_.size() && !isPunct(toks_[j], "]")) ++j;
            if (j >= toks_.size()) {
                fail(peek().line, "unterminated array suffix");
                return {};
            }
            suffix += "[";
            for (size_t k = pos_ + 1; k < j; ++k) suffix += toks_[k].text;
            suffix += "]";
            pos_ = j + 1;
        }
        return suffix;
    }

    // -----------------------------------------------------------------------
    // Expressions (precedence climbing)
    // -----------------------------------------------------------------------

    AstExprPtr makeExpr(AstExpr::Kind kind, int line) const noexcept {
        auto e = std::make_unique<AstExpr>();
        e->kind = kind;
        e->line = line;
        return e;
    }

    AstExprPtr parseExpr() noexcept { return parseAssignment(); }

    AstExprPtr parseAssignment() noexcept {
        AstExprPtr lhs = parseTernary();
        if (failed_ || !lhs) return lhs;
        if (peek().kind == TokKind::Punct && isAssignOp(peek().text)) {
            const int line = peek().line;
            const std::string op = advance().text;
            AstExprPtr rhs = parseAssignment();
            auto e = makeExpr(AstExpr::Kind::Binary, line);
            e->op = op;
            e->args.push_back(std::move(lhs));
            e->args.push_back(std::move(rhs));
            return e;
        }
        return lhs;
    }

    AstExprPtr parseTernary() noexcept {
        AstExprPtr cond = parseBinary(1);
        if (failed_ || !cond) return cond;
        if (isPunct(peek(), "?")) {
            const int line = advance().line;
            AstExprPtr thenE = parseAssignment();
            if (!expectPunct(":")) return {};
            AstExprPtr elseE = parseAssignment();
            auto e = makeExpr(AstExpr::Kind::Ternary, line);
            e->op = "?:";
            e->args.push_back(std::move(cond));
            e->args.push_back(std::move(thenE));
            e->args.push_back(std::move(elseE));
            return e;
        }
        return cond;
    }

    AstExprPtr parseBinary(int minPrec) noexcept {
        AstExprPtr lhs = parseUnary();
        if (failed_ || !lhs) return lhs;
        while (!failed_) {
            const Token& t = peek();
            if (t.kind != TokKind::Punct) break;
            const int prec = binaryPrecedence(t.text);
            if (prec < minPrec) break;
            const int line = t.line;
            const std::string op = advance().text;
            AstExprPtr rhs = parseBinary(prec + 1);
            auto e = makeExpr(AstExpr::Kind::Binary, line);
            e->op = op;
            e->args.push_back(std::move(lhs));
            e->args.push_back(std::move(rhs));
            lhs = std::move(e);
        }
        return lhs;
    }

    AstExprPtr parseUnary() noexcept {
        const Token& t = peek();
        if (t.kind == TokKind::Punct) {
            static const char* const kUnary[] = {
                "+", "-", "!", "~", "*", "&", "++", "--",
            };
            for (const char* u : kUnary) {
                if (isPunct(t, u)) {
                    const int line = advance().line;
                    auto e = makeExpr(AstExpr::Kind::Unary, line);
                    e->op = u;
                    e->args.push_back(parseUnary());
                    return e;
                }
            }
            // C-style cast: (float)x
            if (isPunct(t, "(") && isKnownType(peek(1)) &&
                isPunct(peek(2), ")")) {
                const int line = advance().line;
                advance();  // type name
                auto e = makeExpr(AstExpr::Kind::Cast, line);
                parseType(e->castType);
                expectPunct(")");
                e->args.push_back(parseUnary());
                return e;
            }
        }
        return parsePostfix();
    }

    AstExprPtr parsePostfix() noexcept {
        AstExprPtr expr = parsePrimary();
        while (!failed_ && expr) {
            if (isPunct(peek(), "(")) {
                const int line = advance().line;
                auto call = makeExpr(AstExpr::Kind::Call, line);
                call->args.push_back(std::move(expr));
                while (!failed_ && !isPunct(peek(), ")") && !atEnd()) {
                    call->args.push_back(parseExpr());
                    if (isPunct(peek(), ",")) advance();
                }
                if (!expectPunct(")")) return {};
                expr = std::move(call);
            } else if (isPunct(peek(), "[")) {
                const int line = advance().line;
                AstExprPtr idx = parseExpr();
                if (!expectPunct("]")) return {};
                auto e = makeExpr(AstExpr::Kind::Index, line);
                e->args.push_back(std::move(expr));
                e->args.push_back(std::move(idx));
                expr = std::move(e);
            } else if (isPunct(peek(), ".")) {
                const int line = advance().line;
                if (peek().kind != TokKind::Ident) {
                    fail(peek().line, "expected member name after '.'");
                    return {};
                }
                auto e = makeExpr(AstExpr::Kind::Member, line);
                e->text = advance().text;
                e->args.push_back(std::move(expr));
                expr = std::move(e);
            } else if (isPunct(peek(), "++") || isPunct(peek(), "--")) {
                const int line = peek().line;
                const std::string op = advance().text;
                auto e = makeExpr(AstExpr::Kind::Unary, line);
                e->op = op + "_post";
                e->args.push_back(std::move(expr));
                expr = std::move(e);
            } else {
                break;
            }
        }
        return expr;
    }

    AstExprPtr parsePrimary() noexcept {
        const Token& t = peek();
        if (t.kind == TokKind::Number || t.kind == TokKind::String) {
            auto e = makeExpr(AstExpr::Kind::Literal, t.line);
            e->text = advance().text;
            return e;
        }
        if (t.kind == TokKind::Ident) {
            auto e = makeExpr(AstExpr::Kind::Ident, t.line);
            e->text = advance().text;
            return e;
        }
        if (isPunct(t, "(")) {
            advance();
            AstExprPtr inner = parseExpr();
            if (!isPunct(peek(), ")")) {
                fail(peek().line, "unbalanced parentheses in expression");
                return {};
            }
            advance();
            return inner;  // Parentheses are structural, not a separate node.
        }
        fail(t.line, "unexpected token '" + t.text + "' in expression");
        return {};
    }

    // -----------------------------------------------------------------------
    // Statements
    // -----------------------------------------------------------------------

    bool looksLikeVarDecl() const noexcept {
        if (!isKnownType(peek(0))) {
            // Struct-typed local: `TypeName name;` or `TypeName name = ...;`
            if (peek(0).kind != TokKind::Ident ||
                peek(1).kind != TokKind::Ident) {
                return false;
            }
            if (isPunct(peek(2), "(")) return false;
        }
        size_t offset = 1;
        if (isPunct(peek(offset), "<")) {
            int depth = 0;
            while (!atEnd()) {
                if (isPunct(peek(offset), "<")) ++depth;
                else if (isPunct(peek(offset), ">")) {
                    --depth;
                    if (depth == 0) { ++offset; break; }
                }
                ++offset;
            }
        }
        return peek(offset).kind == TokKind::Ident;
    }

    AstStmtPtr makeStmt(AstStmt::Kind kind, int line) const noexcept {
        auto s = std::make_unique<AstStmt>();
        s->kind = kind;
        s->line = line;
        return s;
    }

    AstStmtPtr parseVarDecl(bool consumeSemicolon) noexcept {
        const int line = peek().line;
        AstStmtPtr s = makeStmt(AstStmt::Kind::VarDecl, line);
        if (!parseType(s->type)) return {};
        if (peek().kind != TokKind::Ident) {
            fail(peek().line, "expected variable name");
            return {};
        }
        s->name = advance().text;
        s->arraySuffix = parseArraySuffix();
        std::vector<AstAttribute> unused;
        if (!parseAttributes(unused)) return {};
        if (isPunct(peek(), "=")) {
            advance();
            s->expr = parseExpr();
        }
        if (consumeSemicolon && !expectPunct(";")) return {};
        return s;
    }

    AstStmtPtr parseStmt() noexcept {
        if (failed_) return {};
        const Token& t = peek();
        if (isPunct(t, ";")) {
            advance();
            return makeStmt(AstStmt::Kind::Empty, t.line);
        }
        if (isPunct(t, "{")) {
            auto s = makeStmt(AstStmt::Kind::Block, t.line);
            s->body = parseBlock();
            return s;
        }
        if (isIdent(t, "if")) {
            advance();
            auto s = makeStmt(AstStmt::Kind::If, t.line);
            if (!expectPunct("(")) return {};
            s->cond = parseExpr();
            if (!expectPunct(")")) return {};
            s->body.push_back(parseStmt());
            if (isIdent(peek(), "else")) {
                advance();
                s->elseBody.push_back(parseStmt());
            }
            return s;
        }
        if (isIdent(t, "while")) {
            advance();
            auto s = makeStmt(AstStmt::Kind::While, t.line);
            if (!expectPunct("(")) return {};
            s->cond = parseExpr();
            if (!expectPunct(")")) return {};
            s->body.push_back(parseStmt());
            return s;
        }
        if (isIdent(t, "for")) {
            advance();
            auto s = makeStmt(AstStmt::Kind::For, t.line);
            if (!expectPunct("(")) return {};
            if (!isPunct(peek(), ";")) {
                if (looksLikeVarDecl()) {
                    s->init = parseVarDecl(false);
                } else {
                    auto init = makeStmt(AstStmt::Kind::ExprStmt, peek().line);
                    init->expr = parseExpr();
                    s->init = std::move(init);
                }
            }
            if (!expectPunct(";")) return {};
            if (!isPunct(peek(), ";")) s->cond = parseExpr();
            if (!expectPunct(";")) return {};
            if (!isPunct(peek(), ")")) s->step = parseExpr();
            if (!expectPunct(")")) return {};
            s->body.push_back(parseStmt());
            return s;
        }
        if (isIdent(t, "return")) {
            advance();
            auto s = makeStmt(AstStmt::Kind::Return, t.line);
            if (!isPunct(peek(), ";")) s->expr = parseExpr();
            if (!expectPunct(";")) return {};
            return s;
        }
        if (looksLikeVarDecl()) return parseVarDecl(true);
        auto s = makeStmt(AstStmt::Kind::ExprStmt, t.line);
        s->expr = parseExpr();
        if (!expectPunct(";")) return {};
        return s;
    }

    std::vector<AstStmtPtr> parseBlock() noexcept {
        std::vector<AstStmtPtr> stmts;
        if (!expectPunct("{")) return stmts;
        while (!failed_ && !isPunct(peek(), "}") && !atEnd()) {
            stmts.push_back(parseStmt());
        }
        expectPunct("}");
        return stmts;
    }

    // -----------------------------------------------------------------------
    // Declarations
    // -----------------------------------------------------------------------

    bool parseMemberBlock(std::vector<AstParam>& out) noexcept {
        if (!expectPunct("{")) return false;
        while (!failed_ && !isPunct(peek(), "}") && !atEnd()) {
            std::vector<AstAttribute> attr;
            if (!parseAttributes(attr)) return false;
            if (isPunct(peek(), ";")) { advance(); continue; }
            AstParam p;
            p.line = peek().line;
            p.attrs = std::move(attr);
            if (!parseType(p.type)) return false;
            if (peek().kind != TokKind::Ident) {
                fail(peek().line, "expected member name");
                return false;
            }
            p.name = advance().text;
            std::vector<AstAttribute> post;
            if (!parseAttributes(post)) return false;
            p.attrs.insert(p.attrs.end(), post.begin(), post.end());
            if (isPunct(peek(), ":")) {
                advance();
                if (peek().kind != TokKind::Ident) {
                    fail(peek().line, "expected semantic after ':'");
                    return false;
                }
                p.semantic = advance().text;
            }
            p.arraySuffix = parseArraySuffix();
            if (!expectPunct(";")) return false;
            out.push_back(std::move(p));
        }
        if (!expectPunct("}")) return false;
        if (isPunct(peek(), ";")) advance();
        return !failed_;
    }

    void parseTranslationUnit() noexcept {
        while (!failed_ && !atEnd()) {
            const Token& t = peek();
            if (isPunct(t, ";")) { advance(); continue; }
            if (t.kind == TokKind::Preproc) {
                AstDecl d;
                d.kind = AstDecl::Kind::Preproc;
                d.line = t.line;
                d.initText = advance().text;
                unit_.decls.push_back(std::move(d));
                continue;
            }
            std::vector<AstAttribute> attrs;
            if (!parseAttributes(attrs)) return;
            if (atEnd()) break;

            if (isIdent(peek(), "cbuffer")) {
                const int line = advance().line;
                if (peek().kind != TokKind::Ident) {
                    fail(line, "expected cbuffer name");
                    return;
                }
                AstDecl d;
                d.kind = AstDecl::Kind::Cbuffer;
                d.line = line;
                d.name = advance().text;
                if (!parseAttributes(attrs)) return;
                d.attrs = std::move(attrs);
                if (!parseMemberBlock(d.members)) return;
                unit_.decls.push_back(std::move(d));
                continue;
            }
            if (isIdent(peek(), "struct")) {
                advance();
                if (peek().kind != TokKind::Ident) {
                    fail(peek().line, "expected struct name");
                    return;
                }
                AstDecl d;
                d.kind = AstDecl::Kind::Struct;
                d.line = peek().line;
                d.name = advance().text;
                if (!parseMemberBlock(d.members)) return;
                unit_.decls.push_back(std::move(d));
                continue;
            }

            AstDecl d;
            d.line = peek().line;
            d.attrs = std::move(attrs);
            if (!parseType(d.type)) return;
            if (peek().kind != TokKind::Ident) {
                fail(peek().line, "expected declaration name");
                return;
            }
            d.name = advance().text;
            std::vector<AstAttribute> post;
            if (!parseAttributes(post)) return;
            d.attrs.insert(d.attrs.end(), post.begin(), post.end());
            if (isPunct(peek(), ":")) {
                advance();
                if (peek().kind != TokKind::Ident) {
                    fail(peek().line, "expected semantic after ':'");
                    return;
                }
                AstAttribute sem;
                sem.kind = AstAttribute::Kind::Semantic;
                sem.line = peek().line;
                sem.text = advance().text;
                d.attrs.push_back(sem);
            }
            d.arraySuffix = parseArraySuffix();
            if (!parseAttributes(post)) return;
            d.attrs.insert(d.attrs.end(), post.begin(), post.end());

            if (isPunct(peek(), "(")) {
                d.kind = AstDecl::Kind::Function;
                advance();
                while (!failed_ && !isPunct(peek(), ")") && !atEnd()) {
                    if (isPunct(peek(), ",")) { advance(); continue; }
                    AstParam p;
                    p.line = peek().line;
                    if (!parseType(p.type)) return;
                    if (peek().kind != TokKind::Ident) {
                        fail(peek().line, "expected parameter name");
                        return;
                    }
                    p.name = advance().text;
                    p.arraySuffix = parseArraySuffix();
                    if (!parseAttributes(p.attrs)) return;
                    if (isPunct(peek(), ":")) {
                        advance();
                        if (peek().kind != TokKind::Ident) {
                            fail(peek().line, "expected semantic after ':'");
                            return;
                        }
                        p.semantic = advance().text;
                    }
                    for (const auto& a : p.attrs) {
                        if (a.kind == AstAttribute::Kind::Semantic) p.semantic = a.text;
                        if (a.kind == AstAttribute::Kind::Location) p.location = a.location;
                    }
                    d.params.push_back(std::move(p));
                }
                if (!expectPunct(")")) return;
                if (!parseAttributes(post)) return;
                d.attrs.insert(d.attrs.end(), post.begin(), post.end());
                if (isPunct(peek(), ":")) {
                    advance();
                    if (peek().kind != TokKind::Ident) {
                        fail(peek().line, "expected return semantic after ':'");
                        return;
                    }
                    AstAttribute sem;
                    sem.kind = AstAttribute::Kind::Semantic;
                    sem.line = peek().line;
                    sem.text = advance().text;
                    d.attrs.push_back(sem);
                }
                if (isPunct(peek(), ";")) { advance(); continue; }
                d.body = parseBlock();
            } else {
                d.kind = AstDecl::Kind::Variable;
                if (isPunct(peek(), "=")) {
                    advance();
                    size_t start = pos_;
                    int depth = 0;
                    while (!atEnd()) {
                        if (isPunct(peek(), "(") || isPunct(peek(), "[")) ++depth;
                        else if (isPunct(peek(), ")") || isPunct(peek(), "]")) --depth;
                        else if (depth == 0 && isPunct(peek(), ";")) break;
                        advance();
                    }
                    for (size_t k = start; k < pos_; ++k) {
                        if (k > start) d.initText += ' ';
                        d.initText += toks_[k].text;
                    }
                }
                if (!expectPunct(";")) return;
            }
            unit_.decls.push_back(std::move(d));
        }
    }

    const std::vector<Token>& toks_;
    size_t pos_ = 0;
    bool failed_ = false;
    std::string error_;
    AstTranslationUnit unit_;
};

}  // namespace

ParseOutput parseAst(const std::vector<Token>& toks) {
    return Parser(toks).run();
}

ParseOutput parseSource(const char* source, size_t sourceSize) {
    bool lexOk = false;
    const std::vector<Token> toks = lex(std::string(source, sourceSize), lexOk);
    if (!lexOk) {
        ParseOutput out;
        out.ok = false;
        out.log = toks.empty() ? "lexer failure" : toks.back().text;
        return out;
    }
    return parseAst(toks);
}

}  // namespace alsl_detail
}  // namespace aether_lumina_rhi
