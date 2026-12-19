#!/usr/bin/env bash
set -euo pipefail
prefix=$(cd "$1" && pwd)
if [ -n "${APPLE_API_KEY:-}" ]; then
  needed=(APPLE_API_KEY_ID APPLE_API_ISSUER)
else
  needed=(APPLE_ID APPLE_APP_PASSWORD APPLE_TEAM_ID)
fi
for name in APPLE_DEVELOPER_ID_CERTIFICATE APPLE_DEVELOPER_ID_CERTIFICATE_PASSWORD "${needed[@]}"; do
  if [ -z "${!name:-}" ]; then
    echo "$name isn't set" >&2
    exit 2
  fi
done
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

keychain=$work/release.keychain-db
keychain_password=$(uuidgen)
security create-keychain -p "$keychain_password" "$keychain"
security set-keychain-settings -lut 3600 "$keychain"
security unlock-keychain -p "$keychain_password" "$keychain"
printf '%s' "$APPLE_DEVELOPER_ID_CERTIFICATE" | base64 --decode > "$work/developer-id.p12"
security import "$work/developer-id.p12" -k "$keychain" \
  -P "$APPLE_DEVELOPER_ID_CERTIFICATE_PASSWORD" -T /usr/bin/codesign
security set-key-partition-list -S apple-tool:,apple: -s -k "$keychain_password" "$keychain" \
  > /dev/null
# shellcheck disable=SC2046 # the keychains listed are separate words
security list-keychains -d user -s "$keychain" $(security list-keychains -d user | tr -d '"')
identity=$(security find-identity -v -p codesigning "$keychain" \
  | sed -n 's/.*"\(Developer ID Application: [^"]*\)".*/\1/p' | head -n 1)
if [ -z "$identity" ]; then
  echo "the certificate holds no Developer ID Application identity" >&2
  exit 1
fi

cat > "$work/tools.entitlements" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>com.apple.security.cs.disable-library-validation</key>
  <true/>
</dict>
</plist>
EOF
signed=()
while IFS= read -r -d '' file; do
  if file -b "$file" | grep -q 'Mach-O'; then
    codesign --force --options runtime --timestamp --keychain "$keychain" \
      --entitlements "$work/tools.entitlements" --sign "$identity" "$file"
    codesign --verify --strict --verbose=2 "$file"
    signed+=("$file")
  fi
done < <(find "$prefix/bin" -type f -print0)
if [ "${#signed[@]}" -eq 0 ]; then
  echo "nothing to sign under $prefix/bin" >&2
  exit 1
fi

ditto -c -k --keepParent "$prefix/bin" "$work/tools.zip"
if [ -n "${APPLE_API_KEY:-}" ]; then
  printf '%s' "$APPLE_API_KEY" | base64 --decode > "$work/AuthKey.p8"
  credentials=(--key "$work/AuthKey.p8" --key-id "$APPLE_API_KEY_ID" --issuer "$APPLE_API_ISSUER")
else
  credentials=(--apple-id "$APPLE_ID" --password "$APPLE_APP_PASSWORD" --team-id "$APPLE_TEAM_ID")
fi
xcrun notarytool submit "$work/tools.zip" "${credentials[@]}" --wait --timeout 1h \
  --output-format json | tee "$work/result.json"
status=$(plutil -extract status raw -o - "$work/result.json")
if [ "$status" != "Accepted" ]; then
  id=$(plutil -extract id raw -o - "$work/result.json")
  xcrun notarytool log "$id" "${credentials[@]}" || true
  echo "notarization ended $status" >&2
  exit 1
fi
security delete-keychain "$keychain"
echo "signed and notarized: ${signed[*]}"
