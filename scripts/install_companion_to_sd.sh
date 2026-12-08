#!/usr/bin/env bash
set -euo pipefail

# Installs CrossInk/companion-app into <target>/.crossink/app/
# Large vendor bundles (pdf.js, jszip) are gzip-compressed (.gz) so ESP32-C3
# serves them ~4x faster over Hotspot Wi-Fi with Content-Encoding: gzip.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC_DIR="${SCRIPT_DIR}/../companion-app"

if [ $# -lt 1 ]; then
  echo "Usage: $0 <sd-card-root-directory>"
  echo "Example (macOS SD card): $0 /Volumes/XTEINK"
  echo "Example (simulator SD):  $0 ./CrossInk/fs_"
  exit 1
fi

SD_ROOT="$1"
if [ ! -d "$SD_ROOT" ]; then
  echo "Error: Target directory does not exist: $SD_ROOT" >&2
  exit 1
fi

DEST_DIR="${SD_ROOT}/.crossink/app"
mkdir -p "${DEST_DIR}/vendor"

# Copy core app assets (small, uncompressed for quick updates/editing)
for f in index.html app.css app.js dither.js xtc-encoder.js bmp-encoder.js epub-tools.js pdf-cbz.js uploader.js manifest.json icon.svg apple-touch-icon.png; do
  if [ -f "${SRC_DIR}/${f}" ]; then
    cp -f "${SRC_DIR}/${f}" "${DEST_DIR}/${f}"
  fi
done

# Copy vendor bundles as gzipped files (CrossPointWebServer automatically serves .gz with Content-Encoding: gzip)
rm -f "${DEST_DIR}/vendor/"*
for vf in "${SRC_DIR}/vendor/"*; do
  [ -f "$vf" ] || continue
  base="$(basename "$vf")"
  gzip -9 -c "$vf" > "${DEST_DIR}/vendor/${base}.gz"
done

echo "Installed CrossInk Companion App to: ${DEST_DIR}"
du -sh "${DEST_DIR}"
ls -lh "${DEST_DIR}" "${DEST_DIR}/vendor"
