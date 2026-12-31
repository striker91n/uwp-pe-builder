#!/bin/bash
# Replace/add verified i386 PE files in the pinned official EmuPC 2.1.4 IPA,
# re-sign ad-hoc with upstream's entitlement/codesign sequence, verify and zip.
# No signing certificate, provisioning profile or secret is used.
# usage: finalize-ipa.sh BASE_IPA PE_DIR ENT_DIR OUT_IPA VERSION BUILD_NUMBER
#   PE_DIR must contain i386-windows/<dll> (plus optional notices/).
#   Public logs: prints relative names, counts and hashes only.
set -euo pipefail

BASE_IPA="${1:-}"
PE_DIR="${2:-}"
ENT_DIR="${3:-}"
OUT_IPA="${4:-}"
VERSION="${5:-2.1.4}"
BUILD_NUMBER="${6:-}"

die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

[ -n "$BASE_IPA" ] && [ -n "$PE_DIR" ] && [ -n "$ENT_DIR" ] && [ -n "$OUT_IPA" ] && [ -n "$BUILD_NUMBER" ] \
  || die "usage: finalize-ipa.sh BASE_IPA PE_DIR ENT_DIR OUT_IPA VERSION BUILD_NUMBER"
[ "$(uname -s)" = "Darwin" ] || die "must run on macOS (ditto/codesign/plutil)"
for t in ditto zip unzip codesign plutil shasum; do command -v "$t" >/dev/null 2>&1 || die "missing tool: $t"; done
[ -f "$BASE_IPA" ] || die "missing base IPA"
[ -d "$PE_DIR/i386-windows" ] || die "missing $PE_DIR/i386-windows"
case "$BUILD_NUMBER" in ''|*[!0-9]*) die "BUILD_NUMBER must be digits";; esac
[ "$BUILD_NUMBER" -gt 50 ] || die "BUILD_NUMBER must be greater than upstream 50"
case "$VERSION" in *[!0-9.]*|'') die "VERSION must be dotted digits";; esac

if [ -n "${EXPECTED_BASE_SHA256:-}" ]; then
  base_sha="$(shasum -a 256 "$BASE_IPA" | awk '{print $1}')"
  [ "$base_sha" = "$EXPECTED_BASE_SHA256" ] || die "base IPA SHA-256 mismatch"
fi

# Reject symlinks or unexpected entries in the staged farm directory.
shopt -s nullglob
staged_files=("$PE_DIR/i386-windows"/*)
[ ${#staged_files[@]} -gt 0 ] || die "staged i386-windows directory is empty"
for f in "${staged_files[@]}"; do
  [ -L "$f" ] && die "symlink in staged i386-windows"
  [ -f "$f" ] || die "non-regular entry in staged i386-windows"
done
if [ -d "$PE_DIR/notices" ]; then
  for f in "$PE_DIR/notices"/*; do
    [ -L "$f" ] && die "symlink in staged notices"
    [ -f "$f" ] || die "non-regular entry in staged notices"
  done
fi

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/unpack" "$WORK/ent" "$(dirname "$OUT_IPA")"

ditto -x -k "$BASE_IPA" "$WORK/unpack" || die "cannot extract base IPA"
APP="$WORK/unpack/Payload/EmuPC.app"
[ -d "$APP" ] && [ -f "$APP/Info.plist" ] || die "unexpected base IPA layout"
APP_ID="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$APP/Info.plist" 2>/dev/null || true)"
[ "$APP_ID" = "io.github.emupc.EmuPC" ] || die "unexpected bundle identifier"
[ -d "$APP/i386-windows" ] && [ ! -L "$APP/i386-windows" ] || die "base IPA has no regular i386-windows dir"

replaced=0
added=0
staged_list="$WORK/staged.txt"
: > "$staged_list"
for f in "${staged_files[@]}"; do
  name="$(basename "$f")"
  case "$name" in
    .*|*[!A-Za-z0-9._+-]*) die "unsafe staged filename: $name" ;;
  esac
  target="$APP/i386-windows/$name"
  if [ -L "$target" ]; then die "target is a symlink: i386-windows/$name"; fi
  if [ -e "$target" ] && [ ! -f "$target" ]; then die "target is not a regular file: i386-windows/$name"; fi
  if [ -f "$target" ]; then replaced=$((replaced + 1)); else added=$((added + 1)); fi
  install -m 0644 "$f" "$target"
  printf '%s\n' "$name" >> "$staged_list"
done
[ $((replaced + added)) -gt 0 ] || die "no i386 PE files to install"
echo "Installing $replaced replacement(s) and $added added i386 file(s)"

# Optional notices: copy regular files into the bundle licenses directory so
# the re-signature seals them as resources.
if [ -d "$PE_DIR/notices" ]; then
  mkdir -p "$APP/licenses"
  for f in "$PE_DIR/notices"/*; do
    [ -f "$f" ] || continue
    name="$(basename "$f")"
    case "$name" in .*|*[!A-Za-z0-9._+-]*) die "unsafe notice filename: $name" ;; esac
    install -m 0644 "$f" "$APP/licenses/$name"
  done
fi

# Version/build (app + extensions must agree).
/usr/libexec/PlistBuddy \
  -c "Set :CFBundleShortVersionString $VERSION" \
  -c "Set :CFBundleVersion $BUILD_NUMBER" "$APP/Info.plist"
for plist in "$APP"/PlugIns/*.appex/Info.plist; do
  [ -f "$plist" ] || continue
  /usr/libexec/PlistBuddy \
    -c "Set :CFBundleShortVersionString $VERSION" \
    -c "Set :CFBundleVersion $BUILD_NUMBER" "$plist"
done

# Entitlements: same source/expansion as upstream tools/build/package-ipa.sh.
for req in Madeira.entitlements MadeiraJITHelper.entitlements MemoryHost.entitlements; do
  [ -f "$ENT_DIR/$req" ] || die "missing entitlement source: $req"
done
expand_ent() { sed "s/\$(MADEIRA_BUNDLE_IDENTIFIER)/$APP_ID/g" "$1" > "$2"; }
expand_ent "$ENT_DIR/Madeira.entitlements" "$WORK/ent/app.plist"
expand_ent "$ENT_DIR/MadeiraJITHelper.entitlements" "$WORK/ent/jit-helper.plist"
cp "$ENT_DIR/MemoryHost.entitlements" "$WORK/ent/memory-host.plist"
/usr/libexec/PlistBuddy \
  -c 'Add :com.apple.developer.kernel.extended-virtual-addressing bool true' \
  -c 'Add :com.apple.developer.kernel.increased-memory-limit bool true' \
  "$WORK/ent/memory-host.plist" 2>/dev/null || true

# Ad-hoc signing: upstream order (deep app, helpers with entitlements, app).
codesign --force --deep --sign - "$APP"
if [ -d "$APP/PlugIns/MadeiraJITHelper.appex" ]; then
  codesign --force --sign - --entitlements "$WORK/ent/jit-helper.plist" "$APP/PlugIns/MadeiraJITHelper.appex"
fi
if [ -d "$APP/PlugIns/MadeiraMemoryHost.appex" ]; then
  codesign --force --sign - --entitlements "$WORK/ent/memory-host.plist" "$APP/PlugIns/MadeiraMemoryHost.appex"
fi
codesign --force --sign - --entitlements "$WORK/ent/app.plist" "$APP"
codesign --verify --deep --strict "$APP" || die "codesign verification failed"

# Entitlement and bundle assertions.
codesign -d --entitlements :- "$APP" 2>/dev/null | grep -q 'com.apple.security.cs.allow-jit' \
  || die "app missing allow-jit entitlement"
for ent in com.apple.developer.kernel.extended-virtual-addressing \
           com.apple.developer.kernel.increased-memory-limit \
           com.apple.developer.kernel.increased-debugging-memory-limit; do
  codesign -d --entitlements :- "$APP" 2>/dev/null | grep -q "$ent" || die "app missing $ent"
done
if [ -d "$APP/PlugIns/MadeiraJITHelper.appex" ]; then
  codesign -d --entitlements :- "$APP/PlugIns/MadeiraJITHelper.appex" 2>/dev/null | grep -q "group.$APP_ID" \
    || die "MadeiraJITHelper missing application-group entitlement"
fi
if [ -d "$APP/PlugIns/MadeiraMemoryHost.appex" ]; then
  mem_ent="$(codesign -d --entitlements :- "$APP/PlugIns/MadeiraMemoryHost.appex" 2>/dev/null || true)"
  printf '%s' "$mem_ent" | grep -q 'com.apple.developer.kernel.extended-virtual-addressing' \
    || die "MadeiraMemoryHost missing extended-virtual-addressing entitlement"
  printf '%s' "$mem_ent" | grep -q 'com.apple.developer.kernel.increased-memory-limit' \
    || die "MadeiraMemoryHost missing increased-memory-limit entitlement"
fi
plutil -lint "$APP/Info.plist" >/dev/null || die "Info.plist lint failed"
for plist in "$APP"/PlugIns/*.appex/Info.plist; do
  [ -f "$plist" ] || continue
  plutil -lint "$plist" >/dev/null || die "extension Info.plist lint failed"
done
file "$APP/Madeira" | grep -q 'arm64' || die "main binary is not arm64 Mach-O"
[ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' "$APP/Info.plist")" = "$BUILD_NUMBER" ] \
  || die "build number not set"
[ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$APP/Info.plist")" = "$VERSION" ] \
  || die "version not set"

# Clean and zip with symlink support; no macOS metadata entries.
xattr -cr "$WORK/unpack/Payload" 2>/dev/null || true
find "$WORK/unpack/Payload" -name .DS_Store -delete 2>/dev/null || true
rm -rf "$WORK/unpack/__MACOSX"
OUT_DIR="$(cd "$(dirname "$OUT_IPA")" && pwd)"
OUT_ABS="$OUT_DIR/$(basename "$OUT_IPA")"
rm -f "$OUT_ABS"
( cd "$WORK/unpack" && COPYFILE_DISABLE=1 /usr/bin/zip -qry "$OUT_ABS" Payload ) \
  || die "zip failed"
unzip -tq "$OUT_ABS" >/dev/null || die "unzip -t failed"
unzip -Z1 "$OUT_ABS" > "$WORK/ziplist.txt" || die "cannot list output IPA"
if grep -qE '(^|/)(__MACOSX|\.DS_Store)(/|$)' "$WORK/ziplist.txt"; then
  die "IPA contains macOS metadata entries"
fi

# Re-extract final IPA and verify signature + exact staged hashes.
mkdir -p "$WORK/check"
ditto -x -k "$OUT_ABS" "$WORK/check" || die "cannot re-extract output IPA"
CHECK_APP="$WORK/check/Payload/EmuPC.app"
codesign --verify --deep --strict "$CHECK_APP" || die "final IPA signature verification failed"
while IFS= read -r name; do
  [ -n "$name" ] || continue
  a="$(shasum -a 256 "$PE_DIR/i386-windows/$name" | awk '{print $1}')"
  b="$(shasum -a 256 "$CHECK_APP/i386-windows/$name" | awk '{print $1}')"
  [ "$a" = "$b" ] || die "final IPA content mismatch for i386-windows/$name"
done < "$staged_list"

BASE_NAME="$(basename "$OUT_ABS")"
( cd "$OUT_DIR" && shasum -a 256 "$BASE_NAME" > "$BASE_NAME.sha256" )
final_sha="$(awk '{print $1}' "$OUT_DIR/$BASE_NAME.sha256")"
printf 'OK %s sha256=%s size=%s\n' "$BASE_NAME" "$final_sha" "$(wc -c < "$OUT_ABS" | tr -d ' ')"
