// Copyright (c) 2026 bgzsdzzl
// ALSL v3 abstract syntax tree and public parser entry point.
// The AST is consumed by the semantic checker, the multi-target emitters,
// and external tooling (validation, reflection, formatting).
#pragma once

#include <aether_lumina_rhi/Core.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace aether_lumina_rhi {

// Resolved type name, optionally carrying template arguments (e.g.
// StructuredBuffer<float4>).
struct AstType {
    std::string name;
    std::vector<AstType> templateArgs;
    int line = 0;

    std::string toString() const noexcept;
};

// Declaration attribute: [[binding(set, slot)]], [[semantic("NAME")]],
// [[location(n)]], [[numthreads(x,y,z)]], [[builtin("NAME")]].
struct AstAttribute {
    enum class Kind : uint32_t { Binding, Semantic, Location, NumThreads, Builtin };

    Kind kind = Kind::Binding;
    int line = 0;
    int set = 0;
    int slot = 0;
    int location = 0;
    int numThreads[3] = {1, 1, 1};
    std::string text;
};

struct AstExpr;
using AstExprPtr = std::unique_ptr<AstExpr>;

// Expression node. Child layout by kind:
//   Unary  : args[0] = operand
//   Binary : args[0] = lhs, args[1] = rhs
//   Ternary: args[0] = cond, args[1] = then, args[2] = else
//   Call   : args[0] = callee, args[1..] = arguments
//   Index  : args[0] = object, args[1] = index
//   Member : args[0] = object, text = member name
//   Cast   : castType, args[0] = operand
struct AstExpr {
    enum class Kind : uint32_t {
        Literal,
        Ident,
        Unary,
        Binary,
        Ternary,
        Call,
        Index,
        Member,
        Cast,
    };

    Kind kind = Kind::Literal;
    int line = 0;
    std::string text;  // literal spelling, identifier, operator, or member name
    std::string op;    // operator for Unary / Binary / Ternary
    AstType castType;
    std::vector<AstExprPtr> args;
};

struct AstStmt;
using AstStmtPtr = std::unique_ptr<AstStmt>;

// Statement node. `body` is used by Block / If / While / For, `elseBody` by If,
// `init` / `cond` / `step` by For, `expr` by ExprStmt / Return / If / While.
struct AstStmt {
    enum class Kind : uint32_t {
        Block,
        VarDecl,
        ExprStmt,
        If,
        While,
        For,
        Return,
        Empty,
    };

    Kind kind = Kind::Empty;
    int line = 0;
    std::string name;
    AstType type;
    std::string arraySuffix;
    AstExprPtr expr;
    AstExprPtr cond;
    AstExprPtr step;
    AstStmtPtr init;
    std::vector<AstStmtPtr> body;
    std::vector<AstStmtPtr> elseBody;
};

// Function parameter, struct/cbuffer member, or local variable declaration.
struct AstParam {
    AstType type;
    std::string name;
    std::string arraySuffix;
    std::string semantic;
    int location = -1;
    std::vector<AstAttribute> attrs;
    int line = 0;
};

struct AstDecl {
    enum class Kind : uint32_t { Function, Variable, Cbuffer, Struct, Preproc };

    Kind kind = Kind::Variable;
    int line = 0;
    AstType type;
    std::string name;
    std::string arraySuffix;
    std::string initText;
    std::vector<AstAttribute> attrs;
    std::vector<AstParam> params;
    std::vector<AstStmtPtr> body;
    std::vector<AstParam> members;
};

struct AstTranslationUnit {
    std::vector<AstDecl> decls;
};

struct AstParseResult {
    bool ok = false;
    AstTranslationUnit unit;
    std::string log;
};

// Parse ALSL source into an AST. Syntax errors set ok=false and a line-numbered
// diagnostic in log. `stage` / `entryPoint` are recorded for downstream tools.
RHI_API AstParseResult alslParse(const char* source, size_t sourceSize,
                                 ShaderStage stage,
                                 const char* entryPoint) noexcept;

// Produce an indented human-readable AST dump (for diagnostics and testing).
RHI_API std::string alslDumpAst(const AstTranslationUnit& unit) noexcept;

}  // namespace aether_lumina_rhi
