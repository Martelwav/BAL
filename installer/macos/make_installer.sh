#!/bin/bash
# Crée l'installeur macOS (.pkg) et l'image disque (.dmg) de BAL.
#   ./installer/macos/make_installer.sh <dossier_build> <version>
# Signature / notarisation optionnelles via variables d'environnement :
#   MACOS_SIGN_APP="Developer ID Application: Nom (TEAMID)"
#   MACOS_SIGN_PKG="Developer ID Installer: Nom (TEAMID)"
#   APPLE_ID, APPLE_TEAM_ID, APPLE_APP_PASSWORD   (notarisation)
set -euo pipefail
BUILD_DIR="${1:-build}"
VERSION="${2:-1.0.0}"
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
APP="$BUILD_DIR/BAL_artefacts/Release/La Boite A Live.app"
DIST="$ROOT/dist"
mkdir -p "$DIST"

[ -d "$APP" ] || { echo "Application introuvable : $APP"; exit 1; }

echo "== Signature"
if [ -n "${MACOS_SIGN_APP:-}" ]; then
  codesign --force --deep --options runtime --timestamp \
           --entitlements "$HERE/BAL.entitlements" -s "$MACOS_SIGN_APP" "$APP"
else
  # signature ad hoc : l'app se lance après un clic droit > Ouvrir (Gatekeeper)
  codesign --force --deep --entitlements "$HERE/BAL.entitlements" -s - "$APP"
fi
codesign --verify --verbose=2 "$APP"

echo "== Paquet d'installation (.pkg)"
STAGE="$(mktemp -d)"
cp -R "$APP" "$STAGE/"
pkgbuild --root "$STAGE" --install-location /Applications \
         --identifier com.balaudio.bal --version "$VERSION" \
         "$DIST/BAL-component.pkg"
PKG="$DIST/BAL-$VERSION-macOS-Installer.pkg"
if [ -n "${MACOS_SIGN_PKG:-}" ]; then
  productbuild --package "$DIST/BAL-component.pkg" --sign "$MACOS_SIGN_PKG" "$PKG"
else
  productbuild --package "$DIST/BAL-component.pkg" "$PKG"
fi
rm -f "$DIST/BAL-component.pkg"

echo "== Image disque (.dmg)"
DMGROOT="$(mktemp -d)"
cp -R "$APP" "$DMGROOT/"
ln -s /Applications "$DMGROOT/Applications"
[ -f "$ROOT/Examples/Demo_Concert.bal" ] && cp "$ROOT/Examples/Demo_Concert.bal" "$DMGROOT/"
DMG="$DIST/BAL-$VERSION-macOS.dmg"
rm -f "$DMG"
hdiutil create -volname "La Boite A Live $VERSION" -srcfolder "$DMGROOT" -ov -format UDZO "$DMG"

if [ -n "${APPLE_ID:-}" ] && [ -n "${APPLE_TEAM_ID:-}" ] && [ -n "${APPLE_APP_PASSWORD:-}" ] && [ -n "${MACOS_SIGN_APP:-}" ]; then
  echo "== Notarisation"
  for f in "$PKG" "$DMG"; do
    xcrun notarytool submit "$f" --apple-id "$APPLE_ID" --team-id "$APPLE_TEAM_ID" --password "$APPLE_APP_PASSWORD" --wait
    xcrun stapler staple "$f"
  done
fi

rm -rf "$STAGE" "$DMGROOT"
echo "Installeurs créés dans $DIST :"
ls -la "$DIST"
