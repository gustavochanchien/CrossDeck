#pragma once

#include <cstddef>
#include <cstdint>

namespace usbserial {

// Wire protocol v1 ("XUSB"):
//   Wire packet: [0x00] + COBS(raw_frame) + [0x00]
//   raw_frame:
//     [0..1]  magic      uint16 LE = 0x5558 ('X', 'U')
//     [2]     version    uint8     = 1
//     [3]     opcode     uint8     (request: 0x01..0x0D; response: 0x80 | req)
//     [4..5]  seq        uint16 LE
//     [6..7]  payloadLen uint16 LE (0 .. MAX_PAYLOAD_BYTES)
//     [8 .. 8+payloadLen-1] payload
//     [8+payloadLen .. 11+payloadLen] crc32 uint32 LE over [0 .. 8+payloadLen-1]
//
// Every response payload begins with 1-byte Status.

constexpr uint16_t FRAME_MAGIC = 0x5558u;  // 'X', 'U' in little-endian
constexpr uint8_t PROTO_VERSION = 1u;
constexpr uint8_t RESPONSE_FLAG = 0x80u;

constexpr size_t FRAME_HEADER_BYTES = 8u;
constexpr size_t FRAME_CRC_BYTES = 4u;
constexpr size_t FRAME_OVERHEAD_BYTES = FRAME_HEADER_BYTES + FRAME_CRC_BYTES;

// 4 KB payload chunks align cleanly with FAT32 512 B sectors while keeping
// the entire session working set under ~9 KB on ESP32-C3 internal RAM.
constexpr uint16_t MAX_CHUNK_BYTES = 4096u;
// Extra 16 B allows chunk headers (sessionId + offset or totalSize + eof + len).
constexpr size_t MAX_PAYLOAD_BYTES = MAX_CHUNK_BYTES + 16u;
constexpr size_t MAX_RAW_FRAME_BYTES = FRAME_OVERHEAD_BYTES + MAX_PAYLOAD_BYTES;
// COBS adds at most ceil(n / 254) + 1 overhead bytes, plus optional leading/trailing 0x00.
constexpr size_t MAX_COBS_ENCODED_BYTES = MAX_RAW_FRAME_BYTES + (MAX_RAW_FRAME_BYTES / 254u) + 2u;
constexpr size_t MAX_WIRE_PACKET_BYTES = MAX_COBS_ENCODED_BYTES + 2u;

// Leaves room for ".tmp" / ".bak" suffixes within 255-byte FAT path buffers.
constexpr size_t MAX_PATH_BYTES = 240u;

// Protocol capability flags reported in HELLO.
constexpr uint32_t CAP_ATOMIC_COMMIT = 1u << 0;
constexpr uint32_t CAP_RECURSIVE_DELETE = 1u << 1;

// HELLO request flags.
constexpr uint8_t HELLO_FLAG_INCLUDE_USED_BYTES = 1u << 0;

// DELETE request flags.
constexpr uint8_t DELETE_FLAG_RECURSIVE = 1u << 0;

enum class Opcode : uint8_t {
  Hello = 0x01,
  Ping = 0x02,
  Stat = 0x03,
  ListDir = 0x04,
  Mkdir = 0x05,
  Delete = 0x06,
  Rename = 0x07,
  ReadChunk = 0x08,
  WriteBegin = 0x09,
  WriteData = 0x0A,
  WriteEnd = 0x0B,
  WriteAbort = 0x0C,
  Bye = 0x0D,
};

enum class Status : uint8_t {
  Ok = 0x00,
  BadFrame = 0x01,
  BadCrc = 0x02,
  Unsupported = 0x03,
  InvalidPath = 0x04,
  NotFound = 0x05,
  IoError = 0x06,
  Busy = 0x07,
  NoSession = 0x08,
  OffsetMismatch = 0x09,
  CrcMismatch = 0x0A,
  TooLarge = 0x0B,
};

enum class EntryKind : uint8_t {
  NotFound = 0,
  File = 1,
  Directory = 2,
};

struct FrameHeader {
  uint8_t version = 0;
  uint8_t opcode = 0;
  uint16_t seq = 0;
  uint16_t payloadLen = 0;
};

// IEEE 802.3 CRC32 (reflected polynomial 0xEDB88320).
uint32_t crc32Init();
uint32_t crc32Update(uint32_t state, const uint8_t* data, size_t len);
uint32_t crc32Final(uint32_t state);
uint32_t crc32(const uint8_t* data, size_t len);

// COBS encoding/decoding (without the 0x00 frame delimiter byte).
// Returns output length, or 0 on error (overflow or corrupt COBS block).
size_t cobsEncode(const uint8_t* in, size_t inLen, uint8_t* out, size_t outCap);
size_t cobsDecode(const uint8_t* in, size_t inLen, uint8_t* out, size_t outCap);

// Safe unaligned little-endian serialization helpers.
void putU16LE(uint8_t* dst, uint16_t v);
void putU32LE(uint8_t* dst, uint32_t v);
void putU64LE(uint8_t* dst, uint64_t v);
uint16_t getU16LE(const uint8_t* src);
uint32_t getU32LE(const uint8_t* src);
uint64_t getU64LE(const uint8_t* src);

// Encodes a raw frame into `outRaw` (must be >= FRAME_OVERHEAD_BYTES + payloadLen).
// Returns total raw frame bytes, or 0 on overflow/invalid length.
size_t encodeRawFrame(uint8_t opcode, uint16_t seq, const uint8_t* payload, size_t payloadLen, uint8_t* outRaw,
                      size_t outCap);

// Encodes a complete framed wire packet: [0x00] + COBS(raw) + [0x00].
// `rawFrame` and `outWire` must not overlap. Returns wire byte length, or 0 on error.
size_t wrapWirePacket(const uint8_t* rawFrame, size_t rawLen, uint8_t* outWire, size_t outCap);

// Validates magic, version, length, and CRC32 of a decoded raw frame.
// Returns Status::Ok on success and populates `outHeader` + `outPayload`.
Status decodeRawFrame(const uint8_t* raw, size_t rawLen, FrameHeader& outHeader, const uint8_t*& outPayload);

// Normalizes a client-supplied SD path into canonical POSIX form ("/" or "/a/b").
// Rejects traversal (".."), "." segments, control characters, ':', NUL, or > MAX_PATH_BYTES.
bool normalizePath(const char* raw, size_t rawLen, char* out, size_t outCap);

// Extracts the parent directory of a normalized path into `out`.
// Returns false if `normPath` is "/" or invalid.
bool parentDirOf(const char* normPath, char* out, size_t outCap);

// Builds "<normPath>.tmp" into `out`. Rejects "/" or buffer overflow.
bool makeTempPath(const char* normPath, char* out, size_t outCap);

}  // namespace usbserial
