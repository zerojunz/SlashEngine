#!/usr/bin/env bash
set -uo pipefail

first="D""an"; full="D""aniel"; user="d""aniellee"; mail="d""anlee"; host="d""aniels-macbook"
PAT="${first}|${full} ?Lee|${full}Lee|${user}"
PAT_ANY="${mail}|${host}"

exempt=(':(exclude)**/licenses/**' ':(exclude)**/AUTHORS' ':(exclude)**/AUTHORS.*' ':(exclude)**/COPYING*'
        ':(exclude)**/Copyright' ':(exclude)**/LICENSE' ':(exclude)**/LICENSE.*' ':(exclude)**/THIRD_PARTY*'
        ':(exclude)**/third_party/**' ':(exclude)**/vendor/**')
root=$(git rev-parse --show-toplevel 2>/dev/null) || { echo "check-owner-name: not in a git repo" >&2; exit 2; }
if [ -f "$root/.owner-name-exempt" ]; then
  while IFS= read -r p; do [ -n "$p" ] && [ "${p#\#}" = "$p" ] && exempt+=(":(exclude)$p"); done < "$root/.owner-name-exempt"
fi

fail=0
scan_text() {
  local hits
  local t; t=$(cat)
  hits=$( { printf '%s\n' "$t" | grep -n -w -E "$PAT"; printf '%s\n' "$t" | grep -n -i -E "$PAT_ANY"; } | sort -t: -k1,1n -u || true)
  if [ -n "$hits" ]; then
    echo "check-owner-name: the owner's name appears in $1:"; echo "$hits" | sed 's/^/  /' | head -20
    fail=1
  fi
}

if [ "${1:-}" = "--text" ]; then
  [ -f "${2:-}" ] || { echo "usage: $0 --text FILE" >&2; exit 2; }
  scan_text "$2" < "$2"
else
  hits=$(cd "$root" && { git grep -I -n -w -E "$PAT" -- . "${exempt[@]}"; git grep -I -n -i -E "$PAT_ANY" -- . "${exempt[@]}"; } | sort -u || true)
  if [ -n "$hits" ]; then
    echo "check-owner-name: the owner's name appears in tracked files (write \"the owner\" instead):"
    echo "$hits" | sed 's/^/  /' | head -50
    [ "$(echo "$hits" | wc -l)" -gt 50 ] && echo "  ... $(echo "$hits" | wc -l) lines in all"
    fail=1
  fi
  if [ "${1:-}" = "--pr" ]; then
    printf '%s\n' "${PR_TITLE:-}" | scan_text "the PR title"
    printf '%s\n' "${PR_BODY:-}" | scan_text "the PR body"
    if [ -n "${BASE_SHA:-}" ] && [ -n "${HEAD_SHA:-}" ]; then
      git -C "$root" log --format='%H %B' "$BASE_SHA..$HEAD_SHA" 2>/dev/null | scan_text "commit messages ($BASE_SHA..$HEAD_SHA)"
      authors=$(git -C "$root" log --format='%h %an <%ae> %cn <%ce>' "$BASE_SHA..$HEAD_SHA" 2>/dev/null \
        | { grep -w -E "$PAT"; git -C "$root" log --format='%h %an <%ae> %cn <%ce>' "$BASE_SHA..$HEAD_SHA" \
            | grep -i -E "$PAT_ANY"; } | cut -d' ' -f1 | sort -u || true)
      if [ -n "$authors" ]; then
        echo "check-owner-name: the owner's name is these commits' author or committer: $(echo "$authors" | tr '\n' ' ')"
        echo "  commit with a noreply identity (git config user.name, user.email) and recommit them"
        fail=1
      fi
    fi
  fi
fi

if [ $fail -eq 0 ]; then echo "check-owner-name: OK"; fi
exit $fail
