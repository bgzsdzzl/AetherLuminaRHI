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

if [ "$GITHUB_EVENT_NAME" = "pull_request" ]; then
    base="${BASE_SHA:-}"
    head="${HEAD_SHA:-}"
    [ -n "$base" ] && [ -n "$head" ] || fail "missing PR base/head SHA"
    commits="$(git rev-list "${base}..${head}")"
elif [ "$GITHUB_EVENT_NAME" = "push" ]; then
    before="${BEFORE_SHA:-}"
    zero="0000000000000000000000000000000000000000000000000000000000000000"
    if [ "$before" != "$zero" ] && git cat-file -e "$before^{commit}" 2>/dev/null; then
        commits="$(git rev-list "${before}..${GITHUB_SHA}")"
    else
        commits="$GITHUB_SHA"
    fi
else
    commits="$GITHUB_SHA"
fi

count=0
while IFS= read -r sha; do
    [ -n "$sha" ] || continue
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

if [[ "$GITHUB_REF" == refs/tags/v* ]]; then
    git verify-tag "$GITHUB_REF_NAME" || fail "unsigned or invalid tag $GITHUB_REF_NAME"
    echo "GPG verified tag $GITHUB_REF_NAME"
fi
