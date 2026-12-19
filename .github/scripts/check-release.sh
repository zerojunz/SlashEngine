#!/usr/bin/env bash
set -euo pipefail
archive=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
checkout=$(cd "$2" && pwd)
checkout_mixed=$(command -v cygpath > /dev/null && cygpath -m "$checkout" || true)
work=$(mktemp -d)
(cd "$work" && cmake -E tar xf "$archive")
root=$work/slashengine
cli=$root/bin/slash-cli

case "$(uname -s)" in
  Darwin)
    platform=macos
    libraries() { otool -L "$1" | tail -n +2 | grep -v -E '^[[:space:]]*(/usr/lib/|/System/)' || true; }
    ;;
  Linux)
    platform=linux
    libraries() {
      ldd "$1" | grep -v -E '^[[:space:]]*(linux-vdso|/lib(64)?/ld-linux)|(libc|libm|libdl|libpthread|librt|libutil|libstdc\+\+|libgcc_s)\.so' || true
    }
    ;;
  MINGW*|MSYS*)
    platform=windows
    system32=$(cygpath -u "$SYSTEMROOT")/System32
    libraries() {
      dumpbin -nologo -dependents "$1.exe" | tr -d '\r' | sed -n 's/^    \([^ ]*\.[dD][lL][lL]\)$/\1/p' \
        | while read -r dll; do
            case "$dll" in api-ms-win-*) continue ;; esac
            [ -f "$system32/$dll" ] || echo "$dll"
          done
    }
    ;;
  *) echo "no release for $(uname -s)" >&2; exit 1 ;;
esac
for tool in slash-cli slash-mcp slash-game; do
  if [ -n "$(libraries "$root/bin/$tool")" ]; then
    libraries "$root/bin/$tool"
    echo "$tool links a library outside the system" >&2
    exit 1
  fi
done
"$cli" version

sdk=$root/share/slashengine/gameplay-sdk.cmake
cat "$sdk"
if grep -q -F -e "$checkout" ${checkout_mixed:+-e "$checkout_mixed"} "$sdk"; then
  echo "the installed gameplay SDK names the checkout" >&2
  exit 1
fi

if [ "$platform" = windows ]; then
  taskkill //F //IM mspdbsrv.exe > /dev/null 2>&1 || true
  taskkill //F //IM vctip.exe > /dev/null 2>&1 || true
fi
for try in 1 2 3 4 5; do
  mv "$checkout" "$checkout.moved" && break
  if [ "$try" = 5 ]; then
    if [ "$platform" = windows ]; then
      powershell -NoProfile -Command 'Get-CimInstance Win32_Process |
        Format-Table -AutoSize -Wrap ProcessId, ParentProcessId, Name, CommandLine | Out-String -Width 300'
    fi
    exit 1
  fi
  sleep 2
done
trap 'mv "$checkout.moved" "$checkout"' EXIT

game=$work/game
"$cli" init "$game" > /dev/null
"$cli" build --project "$game" | tee "$work/build.json"
jq -e '.components == ["Spin"]' "$work/build.json"
if [ "$platform" = windows ]; then
  grep -q -E 'share[/\\]slashengine[/\\]gameplay-sdk\.cmake' "$game/.slash/gameplay/build.log"
else
  grep -q "$sdk" "$game/.slash/gameplay/build.log"
fi
"$cli" call engine.describe --project "$game" | jq -e '.components | map(.name) | index("Spin")'

if [ "$platform" = linux ] && [ "$(uname -m)" = aarch64 ]; then
  echo '{"format": 1, "presets": {"linux": {"platform": "linux", "linux": {"arch": "arm64"}}}}' \
    > "$game/export_presets.json"
fi
env -u CPM_SOURCE_CACHE "$cli" export "$platform" --debug --project "$game" --test \
  > "$work/export.json" \
  || { cat "$work/export.json"; tail -n 50 "$game/.slash/export/$platform/export.log"; exit 1; }
cat "$work/export.json"
jq -e '.test.passed' "$work/export.json"
test -d "$HOME/.slash/cpm-cache"
