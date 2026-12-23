#!/bin/sh
# Stage the standalone Windows x64 executable, the command-line runner as its own bare file
# (D20: never inside an installer or archive), the manuals and SHA256SUMS into dist/.
# Usage: sh scripts/dist.sh [version]
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
ver=${1:-$(tr -d ' \t\r\n' < "$root/VERSION")}
exe_name="rubraspice-$ver-win-x64.exe"
cli_linux_name="rubraspice-cli-$ver-linux-x86_64"
cli_win_name="rubraspice-cli-$ver-win-x64.exe"
dist="$root/dist"

cd "$root"
if [ ! -x "$root/nob" ]; then
  cc nob.c -o nob
fi
# The UsbDk download link names a version: a release should carry the newest one (D16).
if [ -f "$root/ops/scripts/usbdk-link.py" ]; then
  rc=0
  python3 "$root/ops/scripts/usbdk-link.py" --latest || rc=$?
  case $rc in
    0) ;;
    3) echo "dist: UsbDk link not checked (GitHub unreachable); continuing" >&2 ;;
    *) echo "dist: fix the UsbDk link first (see above)" >&2; exit 1 ;;
  esac
fi
./nob build -target windows
./nob build -target linux

[ -f "$root/build/windows/rubraspice.exe" ] || {
  echo "dist: missing build/windows/rubraspice.exe" >&2
  exit 1
}

mkdir -p "$dist"
rm -f "$dist"/rubraspice-*-win-x64.* "$dist"/rubraspice-cli-*-linux-x86_64 "$dist"/rubraspice-cli-*-win-x64.exe "$dist"/rubraspice-manual-*.pdf "$dist/SHA256SUMS"
cp "$root/build/windows/rubraspice.exe" "$dist/$exe_name"
if command -v x86_64-w64-mingw32-strip >/dev/null 2>&1; then
  x86_64-w64-mingw32-strip --strip-unneeded "$dist/$exe_name"
fi

[ -x "$root/build/linux/rubraspice-cli" ] || {
  echo "dist: missing build/linux/rubraspice-cli" >&2
  exit 1
}
cp "$root/build/linux/rubraspice-cli" "$dist/$cli_linux_name"
strip --strip-unneeded "$dist/$cli_linux_name"
chmod 0755 "$dist/$cli_linux_name"

[ -f "$root/build/windows/rubraspice-cli.exe" ] || {
  echo "dist: missing build/windows/rubraspice-cli.exe" >&2
  exit 1
}
cp "$root/build/windows/rubraspice-cli.exe" "$dist/$cli_win_name"
if command -v x86_64-w64-mingw32-strip >/dev/null 2>&1; then
  x86_64-w64-mingw32-strip --strip-unneeded "$dist/$cli_win_name"
fi

for lang in en ko; do
  pdf_src="$root/build/pages/download/rubraspice-manual-$ver-$lang.pdf"
  if [ -s "$pdf_src" ]; then
    cp "$pdf_src" "$dist/"
  fi
done

(
  cd "$dist"
  files="$exe_name $cli_win_name $cli_linux_name"
  for lang in en ko; do
    pdf="rubraspice-manual-$ver-$lang.pdf"
    if [ -s "$pdf" ]; then
      files="$files $pdf"
    fi
  done
  # shellcheck disable=SC2086
  sha256sum $files > SHA256SUMS
)

echo "dist: staged $dist/$exe_name ($(wc -c < "$dist/$exe_name") bytes)"
ls -lh "$dist"
