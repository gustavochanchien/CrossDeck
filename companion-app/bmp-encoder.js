/**
 * Uncompressed Grayscale BMP Encoder for CrossInk Sleep Screens (/sleep/*.bmp)
 *
 * Compatible with lib/GfxRenderer/Bitmap.cpp (supports 1/2/4/8/24/32 bpp BI_RGB,
 * both bottom-up and top-down). We write standard bottom-up 8-bit grayscale
 * paletted BMP (or 2-bit 4-color paletted BMP) so it also opens natively in
 * iOS Photos, macOS Preview, Windows, AND CrossInk with minimal file size.
 */

/**
 * Encode grayscale pixels (0..255 Uint8Array) into an 8-bit paletted BI_RGB BMP.
 * Size for 528x792: ~419 KB (transfers in <0.5s over Wi-Fi!).
 */
export function encodeGrayscaleBmp8(grayOut, width, height) {
  const rowStride = (width + 3) & ~3; // 4-byte aligned rows
  const imageSize = rowStride * height;
  const headerSize = 14 + 40;
  const paletteSize = 256 * 4;
  const pixelOffset = headerSize + paletteSize;
  const fileSize = pixelOffset + imageSize;

  const out = new Uint8Array(fileSize);
  const view = new DataView(out.buffer);

  // BITMAPFILEHEADER (14 bytes)
  out[0] = 0x42; // 'B'
  out[1] = 0x4D; // 'M'
  view.setUint32(2, fileSize, true);
  view.setUint32(6, 0, true);
  view.setUint32(10, pixelOffset, true);

  // BITMAPINFOHEADER (40 bytes)
  view.setUint32(14, 40, true);
  view.setInt32(18, width, true);
  view.setInt32(22, height, true); // positive = standard bottom-up
  view.setUint16(26, 1, true);     // planes
  view.setUint16(28, 8, true);     // 8 bpp
  view.setUint32(30, 0, true);     // BI_RGB (uncompressed)
  view.setUint32(34, imageSize, true);
  view.setInt32(38, 8661, true);   // ~220 DPI (X3/X4 e-ink)
  view.setInt32(42, 8661, true);
  view.setUint32(46, 256, true);   // colors used
  view.setUint32(50, 256, true);   // important colors

  // 256-entry grayscale palette (B, G, R, 0)
  for (let i = 0; i < 256; i++) {
    const p = headerSize + i * 4;
    out[p] = i;
    out[p + 1] = i;
    out[p + 2] = i;
    out[p + 3] = 0;
  }

  // Bottom-up pixel rows
  for (let y = 0; y < height; y++) {
    const srcRow = (height - 1 - y) * width;
    const dstRow = pixelOffset + y * rowStride;
    out.set(grayOut.subarray(srcRow, srcRow + width), dstRow);
  }

  return out;
}
