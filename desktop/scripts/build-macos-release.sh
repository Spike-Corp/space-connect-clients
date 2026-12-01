#!/usr/bin/env bash
# DMG assinado (Developer ID) e notarizado pela Apple, pronto para baixar do site.
# Uma vez só, antes: Xcode > Settings > Accounts > Manage Certificates > + Developer ID Application
#   xcrun notarytool store-credentials spaceconnect
set -euo pipefail
fail() { printf '%s\n' "$*" >&2; exit 1; }
[[ "$(uname -s)" == Darwin ]] || fail "Rode no Mac com Xcode."
profile="${NOTARY_KEYCHAIN_PROFILE:-spaceconnect}"
identities=$(security find-identity -v -p codesigning | sed -nE 's/.*"(Developer ID Application: [^"]+)".*/\1/p' | sort -u)
if [[ -z "${SIGNING_IDENTITY:-}" ]]; then
  [[ -n "$identities" ]] || fail "Falta o certificado Developer ID Application: Xcode > Settings > Accounts > Manage Certificates > +"
  [[ "$(printf '%s\n' "$identities" | wc -l | tr -d ' ')" == 1 ]] || fail "Mais de um certificado; defina SIGNING_IDENTITY com um destes:
$identities"
  SIGNING_IDENTITY=$identities
fi
xcrun notarytool history --keychain-profile "$profile" >/dev/null || fail "Rode antes: xcrun notarytool store-credentials $profile"
export SIGNING_IDENTITY NOTARY_KEYCHAIN_PROFILE="$profile" MACOS_SIGNED_RELEASE=1
exec bash "$(dirname "$0")/build-macos-preview.sh" "${1:-SpaceConnect}"
