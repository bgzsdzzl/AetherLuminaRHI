#!/usr/bin/env bash
# Verify SHA-256 object format, GPG signatures on every new commit, and release tags.
set -euo pipefail

repo_root="${GITHUB_WORKSPACE:-$(git rev-parse --show-toplevel)}"
cd "$repo_root"
fail() { echo "SIGNATURE VERIFICATION FAILED: $*" >&2; exit 1; }

GITHUB_EVENT_NAME="${GITHUB_EVENT_NAME:-local}"
BASE_SHA="${BASE_SHA:-}"
HEAD_SHA="${HEAD_SHA:-}"
BEFORE_SHA="${BEFORE_SHA:-}"
GITHUB_SHA="${GITHUB_SHA:-$(git rev-parse HEAD 2>/dev/null)}"
GITHUB_REF="${GITHUB_REF:-}"

echo "== Repository object format =="
fmt="$(git rev-parse --show-object-format)"
echo "object format: $fmt"
test "$fmt" = "sha256" || fail "expected sha256, got $fmt"

echo "== GPG keys =="
gpg --batch --import .github/gpg/bgzsdzzl.asc
gpg --batch --import .github/gpg/github-web-flow.asc
expected_email="300779389+bgzsdzzl@users.noreply.github.com"
expected_fpr="32EF872A6D9EF4FAB79ED82C26C925F9F345F179"
github_fpr="B5690EEEBB952194"

resolve_commit() {
    local ref="$1"
    git rev-parse --verify "${ref}^{commit}" 2>/dev/null
}

if [ "$GITHUB_EVENT_NAME" = "pull_request" ]; then
    head="${HEAD_SHA:-}"
    [ -n "$head" ] || fail "missing PR head SHA"
    head="$(resolve_commit "$head")" || fail "cannot resolve PR head SHA $head"
    # PR-head commit 需被签名；分支上的早期提交由贡献者自行签名，维护者 squash merge 后由 GitHub web-flow 签名，CI 再验证 squash commit。
    commits="$head"
elif [ "$GITHUB_EVENT_NAME" = "push" ]; then
    before="${BEFORE_SHA:-}"
    zero="0000000000000000000000000000000000000000000000000000000000000000"
    if [ "$before" != "$zero" ] && git cat-file -e "$before^{commit}" 2>/dev/null; then
        before="$(resolve_commit "$before")" || fail "cannot resolve push before SHA $before"
        commits="$(git rev-list "${before}..${GITHUB_SHA}")"
    else
        commits="$GITHUB_SHA"
    fi
else
    # 本地运行（非 CI）：检查当前提交相对于本地 main 的所有提交，
    # 避免只校验 HEAD 而漏掉分支上早期未签名的提交。
    local_base=""
    if git rev-parse --verify origin/main >/dev/null 2>&1; then
        local_base="$(git rev-parse --verify origin/main^{commit})"
    elif git rev-parse --verify main >/dev/null 2>&1; then
        local_base="$(git rev-parse --verify main^{commit})"
    fi
    if [ -n "$local_base" ]; then
        if git merge-base --is-ancestor "$local_base" "$GITHUB_SHA" 2>/dev/null; then
            commits="$(git rev-list "${local_base}..${GITHUB_SHA}")"
        else
            # 分叉分支：以合并基点为范围起点，验证分支上所有待检查提交。
            mb="$(git merge-base "$local_base" "$GITHUB_SHA" 2>/dev/null || true)"
            if [ -n "$mb" ]; then
                commits="$(git rev-list "${mb}..${GITHUB_SHA}")"
            else
                commits="$GITHUB_SHA"
            fi
        fi
    else
        # 无本地 main/ref：枚举当前分支上所有可达提交，避免只校验 HEAD。
        commits="$(git rev-list HEAD 2>/dev/null || echo "$GITHUB_SHA")"
    fi
fi

# 范围为空时（例如 workflow_dispatch 在目标分支顶端），仍验证 GITHUB_SHA 本身。
[ -z "$commits" ] && commits="$GITHUB_SHA"

count=0
while IFS= read -r sha; do
    [ -n "$sha" ] || continue
    # PR 事件与 push 事件均对所有提交执行签名验证与 signer 允许列表检查；
    # 只有 squash merge 后的 web-flow 提交在 push 到 main 时会以 GitHub 密钥签名。
    git verify-commit "$sha" || fail "unsigned or invalid commit $sha"
    author="$(git log -1 --format=%ae "$sha")"
    fpr="$(git log -1 --format=%GF "$sha")"
    case "$fpr" in
        *"$expected_fpr"*)
            test "$author" = "$expected_email" || fail "unexpected author $author on $sha"
            ;;
        *"$github_fpr")
            # GitHub's web-flow signing key for UI merge / squash commits.
            case "$author" in
                "$expected_email"|"noreply@github.com") ;;
                *) fail "unexpected web-flow author $author on $sha" ;;
            esac
            ;;
        *) fail "unexpected signing key $fpr on $sha" ;;
    esac
    count=$((count + 1))
done <<< "$commits"
echo "GPG verified $count commit(s)"

tag_signer_fpr() {
    local tag="$1"
    local tag_type
    tag_type="$(git cat-file -t "$tag" 2>/dev/null || true)"
    local fpr=""
    if [ "$tag_type" = "tag" ]; then
        # Annotated tag: parse signer fingerprint from git verify-tag -v output.
        local out
        out="$(git verify-tag -v "$tag" 2>&1 || true)"
        fpr="$(printf '%s' "$out" | grep -oE 'using [A-Z0-9]+ key [0-9A-F]{16,40}' | tail -1 | sed 's/.*key //' || true)"
    else
        # Lightweight tag: check the commit it points to.
        fpr="$(git log -1 --format=%GF "${tag}^{commit}" 2>/dev/null || true)"
    fi
    printf '%s' "$fpr"
}

if [ -n "${GITHUB_REF:-}" ] && [[ "$GITHUB_REF" == refs/tags/v* ]]; then
    tag="$(basename "${GITHUB_REF}")"
    tag_fpr="$(tag_signer_fpr "$tag")"
    case "$tag_fpr" in
        *"$expected_fpr"*|*"$github_fpr"*) ;;
        *) fail "tag $tag signed by untrusted key $tag_fpr" ;;
    esac
    git verify-tag "$tag" || fail "unsigned or invalid tag $tag"
    echo "GPG verified tag $tag"
elif [ -z "${GITHUB_REF:-}" ]; then
    while IFS= read -r tag; do
        [ -n "$tag" ] || continue
        tag_fpr="$(tag_signer_fpr "$tag")"
        case "$tag_fpr" in
            *"$expected_fpr"*|*"$github_fpr"*) ;;
            *) fail "tag $tag signed by untrusted key $tag_fpr" ;;
        esac
        git verify-tag "$tag" || fail "unsigned or invalid tag $tag"
        echo "GPG verified tag $tag"
    done < <(git tag --points-at "$GITHUB_SHA" 2>/dev/null | grep '^v' || true)
fi
