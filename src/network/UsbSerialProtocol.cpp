#include "UsbSerialProtocol.h"

#if !defined(ARDUINO_ARCH_ESP32) || !FREEINK_CAP_USB_MSC

#include <cstring>

namespace usbserial {

namespace {
// 16-entry nibble table (64 bytes in flash) keeps binary footprint tiny on ESP32-C3
// while processing ~20+ MB/s — well above the 12 Mbps Full-Speed USB link ceiling.
static constexpr uint32_t CRC32_NIBBLE_TABLE[16] = {
    0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
    0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
};
}  // namespace

uint32_t crc32Init() { return 0xFFFFFFFFu; }

uint32_t crc32Update(uint32_t state, const uint8_t* data, const size_t len) {
  if (!data || len == 0) return state;
  for (size_t i = 0; i < len; ++i) {
    state ^= data[i];
    state = (state >> 4) ^ CRC32_NIBBLE_TABLE[state & 0x0Fu];
    state = (state >> 4) ^ CRC32_NIBBLE_TABLE[state & 0x0Fu];
  }
  return state;
}

uint32_t crc32Final(const uint32_t state) { return state ^ 0xFFFFFFFFu; }

uint32_t crc32(const uint8_t* data, const size_t len) { return crc32Final(crc32Update(crc32Init(), data, len)); }

size_t cobsEncode(const uint8_t* in, const size_t inLen, uint8_t* out, const size_t outCap) {
  if (!out || outCap == 0) return 0;
  if (inLen > 0 && !in) return 0;

  size_t readIdx = 0;
  size_t writeIdx = 1;
  size_t codeIdx = 0;
  uint8_t code = 1;

  while (readIdx < inLen) {
    if (in[readIdx] == 0u) {
      out[codeIdx] = code;
      code = 1;
      if (writeIdx >= outCap) return 0;
      codeIdx = writeIdx++;
      ++readIdx;
    } else {
      if (writeIdx >= outCap) return 0;
      out[writeIdx++] = in[readIdx++];
      ++code;
      if (code == 0xFFu) {
        out[codeIdx] = code;
        code = 1;
        if (writeIdx >= outCap) return 0;
        codeIdx = writeIdx++;
      }
    }
  }

  out[codeIdx] = code;
  return writeIdx;
}

size_t cobsDecode(const uint8_t* in, const size_t inLen, uint8_t* out, const size_t outCap) {
  if (!in || inLen == 0 || !out) return 0;

  size_t readIdx = 0;
  size_t writeIdx = 0;
  while (readIdx < inLen) {
    const uint8_t code = in[readIdx];
    if (code == 0u) return 0;  // Unexpected delimiter inside COBS payload
    ++readIdx;

    const size_t copyLen = static_cast<size_t>(code) - 1u;
    if (readIdx + copyLen > inLen) return 0;
    if (writeIdx + copyLen > outCap) return 0;

    for (size_t i = 0; i < copyLen; ++i) {
      const uint8_t b = in[readIdx + i];
      if (b == 0u) return 0;
      out[writeIdx + i] = b;
    }
    readIdx += copyLen;
    writeIdx += copyLen;

    if (code < 0xFFu && readIdx < inLen) {
      if (writeIdx >= outCap) return 0;
      out[writeIdx++] = 0u;
    }
  }
  return writeIdx;
}

void putU16LE(uint8_t* dst, const uint16_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFu);
  dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void putU32LE(uint8_t* dst, const uint32_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFu);
  dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void putU64LE(uint8_t* dst, const uint64_t v) {
  putU32LE(dst, static_cast<uint32_t>(v & 0xFFFFFFFFu));
  putU32LE(dst + 4, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFu));
}

uint16_t getU16LE(const uint8_t* src) {
  return static_cast<uint16_t>(src[0]) | (static_cast<uint16_t>(src[1]) << 8);
}

uint32_t getU32LE(const uint8_t* src) {
  return static_cast<uint32_t>(src[0]) | (static_cast<uint32_t>(src[1]) << 8) | (static_cast<uint32_t>(src[2]) << 16) |
         (static_cast<uint32_t>(src[3]) << 24);
}

uint64_t getU64LE(const uint8_t* src) {
  return static_cast<uint64_t>(getU32LE(src)) | (static_cast<uint64_t>(getU32LE(src + 4)) << 32);
}

size_t encodeRawFrame(const uint8_t opcode, const uint16_t seq, const uint8_t* payload, const size_t payloadLen,
                      uint8_t* outRaw, const size_t outCap) {
  if (!outRaw || payloadLen > MAX_PAYLOAD_BYTES) return 0;
  if (payloadLen > 0 && !payload) return 0;
  const size_t total = FRAME_OVERHEAD_BYTES + payloadLen;
  if (total > outCap) return 0;

  putU16LE(outRaw + 0, FRAME_MAGIC);
  outRaw[2] = PROTO_VERSION;
  outRaw[3] = opcode;
  putU16LE(outRaw + 4, seq);
  putU16LE(outRaw + 6, static_cast<uint16_t>(payloadLen));
  if (payloadLen > 0 && payload != outRaw + FRAME_HEADER_BYTES) {
    std::memmove(outRaw + FRAME_HEADER_BYTES, payload, payloadLen);
  }
  const uint32_t crc = crc32(outRaw, FRAME_HEADER_BYTES + payloadLen);
  putU32LE(outRaw + FRAME_HEADER_BYTES + payloadLen, crc);
  return total;
}

size_t wrapWirePacket(const uint8_t* rawFrame, const size_t rawLen, uint8_t* outWire, const size_t outCap) {
  if (!rawFrame || rawLen == 0 || !outWire || outCap < 3u) return 0;
  outWire[0] = 0x00u;
  const size_t encodedLen = cobsEncode(rawFrame, rawLen, outWire + 1, outCap - 2u);
  if (encodedLen == 0) return 0;
  outWire[1u + encodedLen] = 0x00u;
  return encodedLen + 2u;
}

Status decodeRawFrame(const uint8_t* raw, const size_t rawLen, FrameHeader& outHeader, const uint8_t*& outPayload) {
  outPayload = nullptr;
  if (!raw || rawLen < FRAME_OVERHEAD_BYTES) return Status::BadFrame;
  if (getU16LE(raw + 0) != FRAME_MAGIC) return Status::BadFrame;

  const uint8_t version = raw[2];
  if (version != PROTO_VERSION) return Status::Unsupported;

  const uint16_t payloadLen = getU16LE(raw + 6);
  if (payloadLen > MAX_PAYLOAD_BYTES || rawLen != FRAME_OVERHEAD_BYTES + payloadLen) {
    return Status::BadFrame;
  }

  const uint32_t expectedCrc = getU32LE(raw + FRAME_HEADER_BYTES + payloadLen);
  const uint32_t actualCrc = crc32(raw, FRAME_HEADER_BYTES + payloadLen);
  if (actualCrc != expectedCrc) return Status::BadCrc;

  outHeader.version = version;
  outHeader.opcode = raw[3];
  outHeader.seq = getU16LE(raw + 4);
  outHeader.payloadLen = payloadLen;
  outPayload = raw + FRAME_HEADER_BYTES;
  return Status::Ok;
}

bool normalizePath(const char* raw, const size_t rawLen, char* out, const size_t outCap) {
  if (!raw || rawLen == 0 || !out || outCap < 2u) return false;

  const size_t maxOut = (outCap - 1u < MAX_PATH_BYTES) ? (outCap - 1u) : MAX_PATH_BYTES;
  size_t outLen = 0;
  out[outLen++] = '/';

  size_t i = 0;
  while (i < rawLen) {
    // Skip leading/repeated slashes or backslashes.
    while (i < rawLen && (raw[i] == '/' || raw[i] == '\\')) ++i;
    if (i >= rawLen) break;

    const size_t segStart = i;
    while (i < rawLen && raw[i] != '/' && raw[i] != '\\') {
      const unsigned char c = static_cast<unsigned char>(raw[i]);
      // Reject control characters, NUL, and FAT-forbidden characters.
      if (c < 0x20u || c == 0x7Fu || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
          c == '|') {
        return false;
      }
      ++i;
    }
    const size_t segLen = i - segStart;
    if (segLen == 0) continue;

    // Reject '.' and '..' path traversal segments strictly.
    if ((segLen == 1u && raw[segStart] == '.') ||
        (segLen == 2u && raw[segStart] == '.' && raw[segStart + 1] == '.')) {
      return false;
    }

    const size_t needSlash = (outLen > 1u) ? 1u : 0u;
    if (outLen + needSlash + segLen > maxOut) return false;
    if (needSlash) out[outLen++] = '/';
    std::memcpy(out + outLen, raw + segStart, segLen);
    outLen += segLen;
  }

  out[outLen] = '\0';
  return true;
}

bool parentDirOf(const char* normPath, char* out, const size_t outCap) {
  if (!normPath || normPath[0] != '/' || normPath[1] == '\0' || !out || outCap < 2u) return false;
  const char* lastSlash = std::strrchr(normPath, '/');
  if (!lastSlash) return false;
  if (lastSlash == normPath) {
    out[0] = '/';
    out[1] = '\0';
    return true;
  }
  const size_t len = static_cast<size_t>(lastSlash - normPath);
  if (len + 1u > outCap) return false;
  std::memcpy(out, normPath, len);
  out[len] = '\0';
  return true;
}

bool makeTempPath(const char* normPath, char* out, const size_t outCap) {
  if (!normPath || normPath[0] != '/' || normPath[1] == '\0' || !out) return false;
  const size_t len = std::strlen(normPath);
  if (len + 5u > outCap) return false;
  std::memcpy(out, normPath, len);
  std::memcpy(out + len, ".tmp", 5u);
  return true;
}

}  // namespace usbserial

#endif  // !defined(ARDUINO_ARCH_ESP32) || !FREEINK_CAP_USB_MSC
