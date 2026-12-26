#include "QrUtils.h"

#include <Memory.h>
#include <qrcode.h>

#include <algorithm>
#include <cstdint>

#include "Logging.h"
#include "QrCapacity.h"

bool QrUtils::drawQrCode(const GfxRenderer& renderer, const Rect& bounds, const std::string& textPayload) {
  if (bounds.width <= 0 || bounds.height <= 0) {
    LOG_ERR("QR", "Invalid QR draw bounds (%dx%d)", bounds.width, bounds.height);
    return false;
  }

  const size_t len = textPayload.size();
  const uint8_t version = selectVersionForBytes(len);
  if (version == 0) {
    LOG_ERR("QR", "Payload length %u outside QR byte-mode capacity (1..%u)", static_cast<unsigned>(len),
            static_cast<unsigned>(MAX_QR_BYTE_CAPACITY));
    return false;
  }

  const uint32_t bufferSize = qrcode_getBufferSize(version);
  auto qrcodeBytes = makeUniqueNoThrow<uint8_t[]>(bufferSize);
  if (!qrcodeBytes) {
    LOG_ERR("QR", "OOM allocating %u bytes for QR v%u", static_cast<unsigned>(bufferSize),
            static_cast<unsigned>(version));
    return false;
  }

  QRCode qrcode;
  const int8_t res = qrcode_initBytes(&qrcode, qrcodeBytes.get(), version, ECC_LOW,
                                      const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(textPayload.data())),
                                      static_cast<uint16_t>(len));
  if (res != 0) {
    LOG_ERR("QR", "Failed to encode QR v%u (%u bytes)", static_cast<unsigned>(version), static_cast<unsigned>(len));
    return false;
  }

  const int maxDim = std::min(bounds.width, bounds.height);
  int px = maxDim / qrcode.size;
  if (px < 1) px = 1;

  const int qrDisplaySize = qrcode.size * px;
  const int xOff = bounds.x + (bounds.width - qrDisplaySize) / 2;
  const int yOff = bounds.y + (bounds.height - qrDisplaySize) / 2;

  for (uint8_t cy = 0; cy < qrcode.size; cy++) {
    for (uint8_t cx = 0; cx < qrcode.size; cx++) {
      if (qrcode_getModule(&qrcode, cx, cy)) {
        renderer.fillRect(xOff + px * cx, yOff + px * cy, px, px, true);
      }
    }
  }
  return true;
}
