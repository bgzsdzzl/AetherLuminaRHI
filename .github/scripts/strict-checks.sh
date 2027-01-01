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
done < <(git ls-files -z source include; git ls-files --others --exclude-standard -z source include)

echo "== 3. Text hygiene (LF, no trailing whitespace, EOF newline, no BOM) =="
grep -qx '\* text=auto eol=lf' .gitattributes || fail ".gitattributes must enforce LF"
tmp_work="$(mktemp)"
tmp_staged="$(mktemp)"
# 捕获固定的索引快照（NUL 化，路径不转义），避免并发暂存与引号转义绕过。
declare -A staged_sha_map
# bash re-evaluates associative-array subscripts, so a staged path containing
# command-substitution syntax would execute inside this CI shell (which holds
# GH_TOKEN). Reject such paths outright: they are never legitimate.
unsafe_path() {
    case "$1" in
        *'$('*|*'`'*) return 0 ;;
        *) return 1 ;;
    esac
}
while IFS= read -r -d '' rec; do
    rest="${rec#* }"
    sha="${rest%% *}"
    path="${rest#*$'\t'}"
    if unsafe_path "$path"; then fail "unsafe staged path: $path"; fi
    staged_sha_map["$path"]="$sha"
done < <(git ls-files --stage -z)
staged_sha_for() {
    local p="$1"
    if unsafe_path "$p"; then fail "unsafe staged path: $p"; fi
    printf '%s' "${staged_sha_map[$p]:-}"
}

# 捕获固定的索引快照，避免并发暂存导致检查绕过。

check_file_content() {
    local content_file="$1" label="$2"
    grep -Iq . "$content_file" || return 0
    if LC_ALL=C grep -q $'\r' "$content_file" 2>/dev/null; then
        fail "CRLF line ending: $label"
    fi
    if LC_ALL=C grep -nE '[[:blank:]]+$' "$content_file" 2>/dev/null; then
        fail "trailing whitespace: $label"
    fi
    if [ -n "$(tail -c 1 "$content_file")" ]; then
        fail "missing final newline: $label"
    fi
    if [ "$(head -c 3 "$content_file" | od -An -tx1 | tr -d ' \n')" = "efbbbf" ]; then
        fail "UTF-8 BOM: $label"
    fi
}
while IFS= read -r -d '' f; do
    # 检查索引中的符号链接模式，避免工作树已替换为普通文件但索引仍是 symlink 的绕过。
    if git ls-files --stage "$f" 2>/dev/null | grep -q '^120000 '; then
        fail "symlink tracked in repository: $f"
    fi
    # 在应用 skip pattern 前先检查 symlink，避免符合 skip pattern 的 tracked symlink 绕过拒绝。
    if [ -L "$f" ]; then
        fail "symlink tracked in repository: $f"
    fi
    case "$f" in
        third_party/*|*.spv|*.dxil|*.bin|*.png|*.jpg|*.jpeg|*.asc) continue ;;
    esac
    # 暂存区检查：使用固定索引快照中的 blob，read failure 作为失败（不静默跳过）。
    staged_sha="$(staged_sha_for "$f")"
    if [ -n "$staged_sha" ]; then
        git cat-file -p "$staged_sha" > "$tmp_staged" 2>/dev/null || fail "cannot read staged blob for $f"
        check_file_content "$tmp_staged" "$f (staged)" || exit 1
    fi
    # 工作区检查：覆盖未暂存修改与未跟踪文件。
    if [ -f "$f" ] && ! [ -L "$f" ]; then
        cat "$f" > "$tmp_work" 2>/dev/null || fail "cannot read worktree file $f"
        check_file_content "$tmp_work" "$f (worktree)" || exit 1
    fi
done < <(git ls-files -z; git ls-files --others --exclude-standard -z)

echo "== 4. Forbidden defensive wording =="
# UTF-8 byte sequences for the two prohibited Chinese terms, written as hex
# escapes so this check script itself never contains them literally.
w1=$'\xe8\xbf\x9e\xe7\x95\x8c'
w2=$'\xe8\xba\xbe\xe5\xae\x9e'
while IFS= read -r -d '' f; do
    # 检查索引中的符号链接模式，避免符合 skip pattern 的 staged symlink 绕过拒绝。
    if git ls-files --stage "$f" 2>/dev/null | grep -q '^120000 '; then
        fail "symlink tracked in repository: $f"
    fi
    # 在应用 skip pattern 前先检查 symlink，避免符合 skip pattern 的 tracked symlink 绕过拒绝。
    if [ -L "$f" ]; then
        fail "symlink tracked in repository: $f"
    fi
    case "$f" in
        .github/gpg/*|third_party/*|*.spv|*.dxil|*.bin) continue ;;
    esac
    # 检查暂存区：使用固定索引快照中的 blob，read failure 作为失败。
    staged_sha="$(staged_sha_for "$f")"
    if [ -n "$staged_sha" ]; then
        git cat-file -p "$staged_sha" > "$tmp_staged" 2>/dev/null || fail "cannot read staged blob for $f"
        if LC_ALL=C grep -nE "$w1|$w2" "$tmp_staged"; then
            fail "prohibited wording in $f (staged)"
        fi
    fi
    if [ -f "$f" ] && ! [ -L "$f" ]; then
        if LC_ALL=C grep -nE "$w1|$w2" "$f"; then
            fail "prohibited wording in $f (working tree)"
        fi
    fi
done < <(git ls-files -z; git ls-files --others --exclude-standard -z)

echo "== 5. Workflow strictness =="
for wf in .github/workflows/*.yml; do
    if LC_ALL=C grep -nE '\|\| true|continue-on-error|if: *always\(\)' "$wf" 2>/dev/null; then
        fail "weak error handling in $wf"
    fi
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
