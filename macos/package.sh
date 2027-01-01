#!/bin/sh
# Copyright (c) 2026 Andrew Christison. GPL version 3 or later, see COPYING.
# usage: macos/package.sh BUILD-DIR [OUT-DIR]
#
# Signs BUILD-DIR/MacMoria.app and packs it into OUT-DIR (default: the
# current directory) as MacMoria-VERSION.dmg, a disk image with the app
# and a link to Applications to drag it onto, and MacMoria-macos.zip.
#
# Signing:
#   MACMORIA_SIGN_ID   a "Developer ID Application: ..." identity in the
#                      keychain. Without it the app is signed ad hoc,
#                      which runs, but Gatekeeper asks on first launch
#                      (right-click > Open, or System Settings > Privacy
#                      & Security > Open Anyway).
#   MACMORIA_NOTARY_PROFILE
#                      a notarytool keychain profile (made once with
#                      `xcrun notarytool store-credentials`). With it and
#                      a Developer ID, the disk image is notarised and
#                      stapled, so it opens with no warning at all.
set -e
build="$1"
out="${2:-$PWD}"
app="$build/MacMoria.app"
test -d "$app" || { echo "no $app: build first" >&2; exit 1; }
mkdir -p "$out"
version=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' \
  "$app/Contents/Info.plist")
dmg="$out/MacMoria-$version.dmg"

if [ -n "$MACMORIA_SIGN_ID" ]; then
  codesign --force --options runtime --timestamp \
    --sign "$MACMORIA_SIGN_ID" "$app"
else
  codesign --force --sign - "$app"
fi
codesign --verify --strict --verbose=2 "$app"

stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
ditto "$app" "$stage/MacMoria.app"
ln -s /Applications "$stage/Applications"
cp "$(dirname "$0")/../README.md" "$stage/Read Me.md"
cp "$(dirname "$0")/../COPYING" "$stage/Licence (GPL-3.0).txt"
rm -f "$dmg"
hdiutil create -volname "MacMoria $version" -srcfolder "$stage" \
  -fs HFS+ -format UDZO -ov "$dmg"

if [ -n "$MACMORIA_SIGN_ID" ]; then
  codesign --force --timestamp --sign "$MACMORIA_SIGN_ID" "$dmg"
  if [ -n "$MACMORIA_NOTARY_PROFILE" ]; then
    xcrun notarytool submit "$dmg" \
      --keychain-profile "$MACMORIA_NOTARY_PROFILE" --wait
    xcrun stapler staple "$dmg"
    xcrun stapler staple "$app"
  fi
fi

rm -f "$out/MacMoria-macos.zip"
ditto -c -k --keepParent "$app" "$out/MacMoria-macos.zip"
echo "made $dmg and $out/MacMoria-macos.zip"
