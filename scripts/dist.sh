#!/bin/sh
# Package a Windows x64 release archive + manuals + SHA256SUMS into dist/.
# Usage: sh scripts/dist.sh [version]
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
ver=${1:-$(tr -d ' \t\r\n' < "$root/VERSION")}
name="rubraspice-$ver-win-x64"
stage="$root/build/dist/$name"
dist="$root/dist"

cd "$root"
if [ ! -x "$root/nob" ]; then
  cc nob.c -o nob
fi
./nob build -target windows

[ -f "$root/build/windows/rubraspice.exe" ] || {
  echo "dist: missing build/windows/rubraspice.exe" >&2
  exit 1
}

rm -rf "$stage"
mkdir -p "$stage" "$dist"

cp "$root/build/windows/rubraspice.exe" "$stage/"
cp "$root/LICENSE" "$stage/"
cp "$root/vendor/proven/THIRD_PARTY_NOTICES.md" "$stage/PROVEN_THIRD_PARTY_NOTICES.md"
cp "$root/vendor/slit/LICENSE" "$stage/SLIT_LICENSE.txt"

cat > "$stage/README.txt" <<EOF
RubraSpice $ver (Windows x64)

Native SPICE client written in ISO C23 using proven_c_lib, slit_gui_lib, and direct Win32/WinAPI.

Quick Start:
  1. Launch rubraspice.exe.
  2. Add or pick a SPICE host in the Connections panel (profiles save without passwords
     to %APPDATA%\\RubraSpice\\profiles.ini).
  3. Uncheck "Verify TLS" only for trusted plaintext LAN endpoints; leave checked with a CA
     PEM path for verified TLS.
  4. Enter the SPICE ticket password when prompted (leave blank if no password is set).
  5. Shortcuts & Toolbar:
     - Ctrl+Alt+F12 : Toggle mouse/keyboard capture inside the viewer
     - Pin Bar      : Keep the top SlitGUI toolbar pinned or let it auto-hide at top edge
     - Ctrl+Alt+Del : Send Ctrl+Alt+Del to the guest
     - Fit          : Toggle aspect-preserving scaling vs 1:1 pixels

Repository: https://github.com/rubidus-api/rubraspice
Manual:     https://rubidus-api.github.io/rubraspice/
EOF

rm -f "$dist/$name.zip"
(cd "$root/build/dist" && zip -qr "$dist/$name.zip" "$name")

for lang in en ko; do
  pdf_src="$root/build/pages/download/rubraspice-manual-$ver-$lang.pdf"
  if [ -s "$pdf_src" ]; then
    cp "$pdf_src" "$dist/"
  fi
done

(
  cd "$dist"
  files="$name.zip"
  for lang in en ko; do
    pdf="rubraspice-manual-$ver-$lang.pdf"
    if [ -s "$pdf" ]; then
      files="$files $pdf"
    fi
  done
  # shellcheck disable=SC2086
  sha256sum $files > SHA256SUMS
)

echo "dist: packaged $dist/$name.zip ($(wc -c < "$dist/$name.zip") bytes)"
ls -lh "$dist"
