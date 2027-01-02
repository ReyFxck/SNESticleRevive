#!/usr/bin/env bash
# Runs only for successful main pushes, except the lightweight expiry/plan
# step which may remove an expired rolling nightly even if a build fails.
set -euo pipefail
preview_tag=1.1.2-pre1
stable_tag=${preview_tag%-pre*}
nightly_tag=nightly
marker='<!-- snesticle-auto-nightly-v1 -->'
notes=docs/releases/1.1.2-pre1.md
head=${GITHUB_SHA:?}
[[ "${GITHUB_REF:-}" == refs/heads/main ]] || exit 1
[[ "$(git rev-parse HEAD)" == "$head" ]] || exit 1

current_main() {
    local remote
    remote=$(git ls-remote origin refs/heads/main)
    [[ "${remote%%$'\t'*}" == "$head" ]]
}
tag_exists() { git show-ref --verify --quiet "refs/tags/$1"; }
age() { python3 .github/ci/release_policy.py "$1" "$head"; }
emit() { printf 'publish=%s\n' "$1" >> "${GITHUB_OUTPUT:?}"; }

case "${1:-}" in
plan)
    # The stable tag closes this preview cycle, even if old preview tags remain.
    if tag_exists "$stable_tag" || ! current_main; then emit none; exit 0; fi
    # Do not overwrite or delete any fixed preview or stable release.
    if ! tag_exists "$preview_tag"; then
        [[ -s "$notes" ]] && emit preview || emit none
        exit 0
    fi
    if tag_exists "$nightly_tag"; then
        # A tag alone may belong to a manual release. Only remove our own
        # marked pre-release, never a manually created tag or stable release.
        release=$(gh release view "$nightly_tag" --json body,isPrerelease,tagName)
        if ! jq -e --arg marker "$marker" '.isPrerelease and .tagName == "nightly" and (.body | contains($marker))' <<<"$release" >/dev/null; then
            echo "Refusing to replace a nightly tag not managed by this workflow." >&2
            exit 1
        fi
        elapsed=$(age "$nightly_tag")
        if ((elapsed < 5)); then emit none; exit 0; fi
        if ! current_main; then emit none; exit 0; fi
        gh release delete "$nightly_tag" --cleanup-tag --yes
        emit nightly
    else
        elapsed=$(age "$preview_tag")
        if ((elapsed >= 5)); then emit nightly; else emit none; fi
    fi
    ;;
publish)
    mode=${2:?}
    if tag_exists "$stable_tag"; then
        echo "The stable tag $stable_tag closes this preview cycle."
        exit 0
    fi
    # A slow workflow must never publish an ELF for a stale main head.
    if ! current_main; then echo "Superseded main build; skipping publication."; exit 0; fi
    mkdir -p dist/publish
    cp dist/release/SNESticle.elf dist/diag1/SNESticle-diag1.elf dist/publish/
    for file in dist/publish/*.elf; do
        test -s "$file"
        file "$file" | grep -i ELF
    done
    (
        cd dist/publish
        sha256sum SNESticle.elf SNESticle-diag1.elf > SHA256SUMS.txt
    )
    printf 'commit=%s\nworkflow=https://github.com/%s/actions/runs/%s\n' \
        "$head" "$GITHUB_REPOSITORY" "$GITHUB_RUN_ID" > dist/publish/BUILD-INFO.txt
    case "$mode" in
    preview)
        tag=$preview_tag
        title='SNESticle Revive 1.1.2 - Preview 1'
        cp "$notes" dist/notes.md
        baseline=1.1.1
        ;;
    nightly)
        tag=$nightly_tag
        title="SNESticle Revive Nightly - ${head:0:12}"
        baseline=$preview_tag
        cat > dist/notes.md <<EOF
$marker

**PT-BR:** Build automática de testes; expira após mais 5 commits na main. Não é uma versão estável.

**EN:** Automated test build; expires after 5 further commits on main. Not a stable release.

**ES:** Compilación automática de pruebas; caduca tras 5 commits más en main. No es una versión estable.

[Instruções / Diagnostic instructions / Instrucciones](https://github.com/$GITHUB_REPOSITORY/releases/tag/$preview_tag)
EOF
        ;;
    *) exit 1;;
    esac
    git merge-base --is-ancestor "${baseline}^{commit}" "$head"
    # Include all commits, including merged changes, not just the five
    # first-parent commits that determine the nightly lifetime.
    git log --reverse --format='%h %s' "$baseline..$head" > dist/publish/COMMITS.txt
    count=$(git rev-list --count "$baseline..$head")
    printf '\n---\n\nCommit: `%s`  \nAll commits / Todos os commits / Todos los commits: %s ([compare](https://github.com/%s/compare/%s...%s), also in COMMITS.txt).\n' \
        "$head" "$count" "$GITHUB_REPOSITORY" "$baseline" "$head" >> dist/notes.md
    # Do not overwrite existing tags. Both jobs run in Main Builds' same
    # branch concurrency group, and create fails if the tag races us.
    if ! current_main; then exit 0; fi
    if [[ -n "$(git ls-remote --tags origin "refs/tags/$tag")" ]]; then
        echo "Tag $tag already exists; refusing to overwrite." >&2
        exit 1
    fi
    gh release create "$tag" --target "$head" --prerelease --latest=false \
        --title "$title" --notes-file dist/notes.md dist/publish/*
    ;;
*) echo "Usage: release-channel.sh plan|publish preview|nightly" >&2; exit 1;;
esac
