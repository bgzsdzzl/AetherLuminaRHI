#!/usr/bin/env bash
# Strict repository integrity checks. Runs on Linux and Windows (Git Bash).
set -euo pipefail

repo_root="${GITHUB_WORKSPACE:-$(git rev-parse --show-toplevel)}"
cd "$repo_root"
fail() { echo "STRICT CHECK FAILED: $*" >&2; exit 1; }

echo "== 1. Object format =="
test "$(git rev-parse --show-object-format)" = "sha256" || fail "repository must use sha256 objects"

echo "== 2. Pure C/C++ core language policy =="
while IFS= read -r -d '' f; do
    case "$f" in
        *.cpp|*.h|*.hpp|*.c) ;;
        *) fail "non C/C++ file in core tree: $f" ;;
    esac
done < <(git ls-files -z source include)

echo "== 3. Text hygiene (LF, no trailing whitespace, EOF newline, no BOM) =="
grep -qx '\* text=auto eol=lf' .gitattributes || fail ".gitattributes must enforce LF"
tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT
while IFS= read -r -d '' f; do
    case "$f" in
        third_party/*|*.spv|*.dxil|*.bin|*.png|*.jpg|*.jpeg|*.asc) continue ;;
    esac
    # 拒绝符号链接：避免读取指向无界数据源的链接耗尽 runner 磁盘。
    if [ -L "$f" ]; then
        fail "symlink tracked in repository: $f"
    fi
    # 优先读暂存区（即将被 git commit 存储的内容）；新文件未暂存时回退工作区。
    # `git show :$f` 不会因工作区删除而失败，因此未暂存的删除不会中止检查。
    if ! git show ":$f" > "$tmp" 2>/dev/null; then
        cat "$f" > "$tmp" || continue
    fi
    grep -Iq . "$tmp" || continue
    LC_ALL=C grep -q $'\r' "$tmp" && fail "CRLF line ending: $f"
    LC_ALL=C grep -nE '[[:blank:]]+$' "$tmp" && fail "trailing whitespace: $f"
    [ -n "$(tail -c 1 "$tmp")" ] && fail "missing final newline: $f"
    [ "$(head -c 3 "$tmp" | od -An -tx1 | tr -d ' \n')" = "efbbbf" ] && fail "UTF-8 BOM: $f"
done < <(git ls-files -z)

echo "== 4. Forbidden defensive wording =="
# UTF-8 byte sequences for the two prohibited Chinese terms, written as hex
# escapes so this check script itself never contains them literally.
w1=$'\xe8\xbe\xb9\xe7\x95\x8c'
w2=$'\xe8\xaf\xda\xe5\xae\x9e'
while IFS= read -r -d '' f; do
    case "$f" in
        .github/gpg/*|third_party/*|*.spv|*.dxil|*.bin) continue ;;
    esac
    # 检查暂存区（即将被提交的内容）与工作区，避免未暂存的违规措辞被遗漏。
    if git show ":$f" > "$tmp" 2>/dev/null; then
        if LC_ALL=C grep -nE "$w1|$w2" "$tmp"; then
            fail "prohibited wording in $f (staged)"
        fi
    fi
    if [ -f "$f" ] && ! [ -L "$f" ]; then
        if LC_ALL=C grep -nE "$w1|$w2" "$f"; then
            fail "prohibited wording in $f (working tree)"
        fi
    fi
done < <(git ls-files -z)

echo "== 5. Workflow strictness =="
for wf in .github/workflows/*.yml; do
    LC_ALL=C grep -nE '\|\| true|continue-on-error|if: *always\(\)' "$wf" && fail "weak error handling in $wf"
    while IFS= read -r line; do
        case "$line" in
            *"uses: "*"@"*)
                ref="${line##*@}"
                if ! [[ "$ref" =~ ^[0-9a-f]{40}$ ]]; then
                    fail "action is not pinned to a 40-char SHA in $wf: $line"
                fi
                ;;
        esac
    done < "$wf"
done

echo "== 6. Shader assets =="
for s in triangle.vert triangle.frag copy.comp raygen.rgen miss.rmiss closesthit.rchit; do
    test -s "shaders/$s" || fail "missing GLSL source shaders/$s"
    test -s "shaders/$s.spv" || fail "missing committed SPIR-V shaders/$s.spv"
done
for s in d3d12_triangle_vs.dxil d3d12_triangle_ps.dxil d3d12_copy_cs.dxil d3d12_raytracing.dxil; do
    test -s "shaders/$s" || fail "missing committed DXIL shaders/$s"
done
for s in triangle.hlsl copy.hlsl raytracing.hlsl; do
    test -s "shaders/$s" || fail "missing HLSL source shaders/$s"
done

echo "== 7. CMake strict defaults =="
grep -q 'set(CMAKE_CXX_STANDARD 20)' CMakeLists.txt || fail "C++20 required"
grep -q 'set(CMAKE_CXX_STANDARD_REQUIRED ON)' CMakeLists.txt || fail "C++20 must be required"
grep -q 'set(CMAKE_CXX_EXTENSIONS OFF)' CMakeLists.txt || fail "compiler extensions must be off"
grep -q 'option(RHI_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)' CMakeLists.txt || fail "warnings-as-errors must default to ON"

echo "ALL STRICT CHECKS PASSED"
