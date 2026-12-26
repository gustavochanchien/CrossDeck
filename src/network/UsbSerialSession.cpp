#include "UsbSerialSession.h"

#if !defined(ARDUINO_ARCH_ESP32) || !FREEINK_CAP_USB_MSC

#include <algorithm>
#include <cstring>

namespace usbserial {

namespace {
constexpr uint64_t UNKNOWN_SIZE = 0xFFFFFFFFFFFFFFFFull;

bool extractLenPrefixedPath(const uint8_t* payload, const size_t payloadLen, size_t& cursor, char* outPath,
                            const size_t outCap) {
  if (cursor + 2u > payloadLen) return false;
  const uint16_t pathLen = getU16LE(payload + cursor);
  cursor += 2u;
  if (pathLen == 0 || cursor + pathLen > payloadLen) return false;
  const char* raw = reinterpret_cast<const char*>(payload + cursor);
  cursor += pathLen;
  return normalizePath(raw, pathLen, outPath, outCap);
}

struct ListPackContext {
  uint8_t* dst = nullptr;
  size_t pos = 0;
  size_t cap = 0;
  uint16_t count = 0;
};

bool packDirEntry(const DirEntry& entry, void* rawCtx) {
  auto* ctx = static_cast<ListPackContext*>(rawCtx);
  const void* nul = std::memchr(entry.name, '\0', sizeof(entry.name));
  const size_t nameLen = nul ? static_cast<size_t>(static_cast<const char*>(nul) - entry.name) : sizeof(entry.name);
  if (nameLen == 0 || nameLen > 0xFFFFu) return true;  // Skip invalid/empty names safely
  const size_t entryBytes = 1u + 8u + 4u + 2u + nameLen;
  if (ctx->pos + entryBytes > ctx->cap) {
    return false;  // Frame full; caller sets hasMore = true and preserves cursor
  }
  ctx->dst[ctx->pos++] = static_cast<uint8_t>(entry.kind);
  putU64LE(ctx->dst + ctx->pos, entry.size);
  ctx->pos += 8u;
  putU32LE(ctx->dst + ctx->pos, entry.mtime);
  ctx->pos += 4u;
  putU16LE(ctx->dst + ctx->pos, static_cast<uint16_t>(nameLen));
  ctx->pos += 2u;
  std::memcpy(ctx->dst + ctx->pos, entry.name, nameLen);
  ctx->pos += nameLen;
  ctx->count++;
  return true;
}
}  // namespace

UsbSerialSession::UsbSerialSession(IUsbStorage& storage, const DeviceInfo info, const WriteWireFn writeFn,
                                   void* const writeCtx, const uint16_t maxChunkBytes)
    : storage_(storage),
      info_(info),
      writeFn_(writeFn),
      writeCtx_(writeCtx),
      maxChunkBytes_(std::clamp<uint16_t>(maxChunkBytes, 192u, MAX_CHUNK_BYTES)) {}

UsbSerialSession::~UsbSerialSession() { reset(); }

void UsbSerialSession::abortWrite() {
  if (!writeActive_) return;
  storage_.abortTemp(writeTmpPath_);
  writeActive_ = false;
  writeSessionId_ = 0;
  writeExpectedSize_ = 0;
  writeBytes_ = 0;
  writeCrc_ = crc32Init();
  writePath_[0] = '\0';
  writeTmpPath_[0] = '\0';
  stats_.writeInProgress = false;
  stats_.currentWriteBytes = 0;
  stats_.currentWriteExpected = 0;
}

void UsbSerialSession::closeReadCache() {
  if (!readOpen_) return;
  storage_.closeRead();
  readOpen_ = false;
  readSize_ = 0;
  readPath_[0] = '\0';
}

void UsbSerialSession::markDisconnected() {
  abortWrite();
  closeReadCache();
  stats_.hostConnected = false;
}

void UsbSerialSession::reset() {
  abortWrite();
  closeReadCache();
  rxLen_ = 0;
  rxOverflow_ = false;
}

void UsbSerialSession::updateCurrentFileLabel(const char* normPath) {
  if (!normPath || normPath[0] == '\0') {
    stats_.currentFileName[0] = '\0';
    return;
  }
  const char* slash = std::strrchr(normPath, '/');
  const char* base = (slash && slash[1] != '\0') ? (slash + 1) : normPath;
  const size_t len = std::min(std::strlen(base), sizeof(stats_.currentFileName) - 1u);
  std::memcpy(stats_.currentFileName, base, len);
  stats_.currentFileName[len] = '\0';
}

bool UsbSerialSession::feedByte(const uint8_t byte) {
  if (byte == 0x00u) {
    const bool overflowed = rxOverflow_;
    const size_t len = rxLen_;
    rxLen_ = 0;
    rxOverflow_ = false;
    if (overflowed || len == 0) return false;
    return processEncodedFrame(len);
  }

  if (rxOverflow_) return false;
  if (rxLen_ >= MAX_COBS_ENCODED_BYTES) {
    rxOverflow_ = true;
    return false;
  }
  wireBuf_[rxLen_++] = byte;
  return false;
}

bool UsbSerialSession::sendResponse(const uint8_t reqOpcode, const uint16_t seq, const Status status,
                                    const uint8_t* extraPayload, const size_t extraLen) {
  if (1u + extraLen > MAX_PAYLOAD_BYTES) return false;
  uint8_t* payloadDst = frameBuf_ + FRAME_HEADER_BYTES;
  payloadDst[0] = static_cast<uint8_t>(status);
  if (extraLen > 0 && extraPayload != nullptr) {
    std::memmove(payloadDst + 1u, extraPayload, extraLen);
  }
  return sendInPlaceOk(reqOpcode, seq, 1u + extraLen);
}

bool UsbSerialSession::sendInPlaceOk(const uint8_t reqOpcode, const uint16_t seq, const size_t totalPayloadLen) {
  const uint8_t respOpcode = static_cast<uint8_t>(reqOpcode | RESPONSE_FLAG);
  const size_t rawLen =
      encodeRawFrame(respOpcode, seq, frameBuf_ + FRAME_HEADER_BYTES, totalPayloadLen, frameBuf_, sizeof(frameBuf_));
  if (rawLen == 0) return false;

  const size_t wireLen = wrapWirePacket(frameBuf_, rawLen, wireBuf_, sizeof(wireBuf_));
  if (wireLen == 0 || !writeFn_) return false;
  return writeFn_(wireBuf_, wireLen, writeCtx_);
}

bool UsbSerialSession::sendError(const uint8_t reqOpcode, const uint16_t seq, const Status status, const char* msg) {
  const size_t msgLen = msg ? std::min<size_t>(std::strlen(msg), 64u) : 0u;
  return sendResponse(reqOpcode, seq, status, reinterpret_cast<const uint8_t*>(msg), msgLen);
}

bool UsbSerialSession::processEncodedFrame(const size_t encodedLen) {
  const size_t rawLen = cobsDecode(wireBuf_, encodedLen, frameBuf_, sizeof(frameBuf_));
  if (rawLen < FRAME_OVERHEAD_BYTES) {
    // Stray text or partial noise before a delimiter: ignore silently.
    return false;
  }

  // Only emit a wire error if the frame looks like an XUSB packet (magic matches);
  // non-XUSB line noise is discarded silently so logs/boot banners never disrupt sync.
  if (getU16LE(frameBuf_) != FRAME_MAGIC) {
    return false;
  }

  FrameHeader hdr{};
  const uint8_t* payload = nullptr;
  const Status st = decodeRawFrame(frameBuf_, rawLen, hdr, payload);
  if (st != Status::Ok) {
    const uint8_t reqOp = frameBuf_[3];
    const uint16_t seq = getU16LE(frameBuf_ + 4);
    sendError(reqOp, seq, st);
    return true;
  }

  stats_.hostConnected = true;

  switch (static_cast<Opcode>(hdr.opcode)) {
    case Opcode::Hello:
      return handleHello(hdr.seq, payload, hdr.payloadLen);
    case Opcode::Ping:
      return handlePing(hdr.seq, payload, hdr.payloadLen);
    case Opcode::Stat:
      return handleStat(hdr.seq, payload, hdr.payloadLen);
    case Opcode::ListDir:
      return handleListDir(hdr.seq, payload, hdr.payloadLen);
    case Opcode::Mkdir:
      return handleMkdir(hdr.seq, payload, hdr.payloadLen);
    case Opcode::Delete:
      return handleDelete(hdr.seq, payload, hdr.payloadLen);
    case Opcode::Rename:
      return handleRename(hdr.seq, payload, hdr.payloadLen);
    case Opcode::ReadChunk:
      return handleReadChunk(hdr.seq, payload, hdr.payloadLen);
    case Opcode::WriteBegin:
      return handleWriteBegin(hdr.seq, payload, hdr.payloadLen);
    case Opcode::WriteData:
      return handleWriteData(hdr.seq, payload, hdr.payloadLen);
    case Opcode::WriteEnd:
      return handleWriteEnd(hdr.seq, payload, hdr.payloadLen);
    case Opcode::WriteAbort:
      return handleWriteAbort(hdr.seq, payload, hdr.payloadLen);
    case Opcode::Bye:
      return handleBye(hdr.seq);
  }

  sendError(hdr.opcode, hdr.seq, Status::Unsupported, "unknown opcode");
  return true;
}

bool UsbSerialSession::handleHello(const uint16_t seq, const uint8_t* payload, const size_t len) {
  const uint8_t reqFlags = (len >= 1u) ? payload[0] : 0u;
  const uint64_t total = storage_.totalBytes();
  uint64_t used = UNKNOWN_SIZE;
  if ((reqFlags & HELLO_FLAG_INCLUDE_USED_BYTES) != 0u) {
    uint64_t measured = 0;
    if (storage_.usedBytes(measured)) {
      used = measured;
    }
  }

  const char* model = info_.model ? info_.model : "CrossDeck";
  const char* fw = info_.firmware ? info_.firmware : "0.0.0";
  const size_t modelLen = std::min<size_t>(std::strlen(model), 64u);
  const size_t fwLen = std::min<size_t>(std::strlen(fw), 64u);

  uint8_t* out = frameBuf_ + FRAME_HEADER_BYTES;
  size_t pos = 0;
  out[pos++] = static_cast<uint8_t>(Status::Ok);
  out[pos++] = PROTO_VERSION;
  putU16LE(out + pos, maxChunkBytes_);
  pos += 2u;
  putU32LE(out + pos, CAP_ATOMIC_COMMIT | CAP_RECURSIVE_DELETE);
  pos += 4u;
  putU64LE(out + pos, total);
  pos += 8u;
  putU64LE(out + pos, used);
  pos += 8u;
  out[pos++] = static_cast<uint8_t>(modelLen);
  std::memcpy(out + pos, model, modelLen);
  pos += modelLen;
  out[pos++] = static_cast<uint8_t>(fwLen);
  std::memcpy(out + pos, fw, fwLen);
  pos += fwLen;

  return sendInPlaceOk(static_cast<uint8_t>(Opcode::Hello), seq, pos);
}

bool UsbSerialSession::handlePing(const uint16_t seq, const uint8_t* payload, const size_t len) {
  const size_t echoLen = std::min<size_t>(len, 64u);
  uint8_t echoBuf[64];
  if (echoLen > 0) std::memcpy(echoBuf, payload, echoLen);
  return sendResponse(static_cast<uint8_t>(Opcode::Ping), seq, Status::Ok, echoBuf, echoLen);
}

bool UsbSerialSession::handleStat(const uint16_t seq, const uint8_t* payload, const size_t len) {
  size_t cursor = 0;
  if (!extractLenPrefixedPath(payload, len, cursor, pathA_, sizeof(pathA_))) {
    return sendError(static_cast<uint8_t>(Opcode::Stat), seq, Status::InvalidPath, "invalid path");
  }

  FileStat st{};
  if (!storage_.stat(pathA_, st)) {
    return sendError(static_cast<uint8_t>(Opcode::Stat), seq, Status::IoError, "stat failed");
  }

  uint8_t* out = frameBuf_ + FRAME_HEADER_BYTES;
  size_t pos = 0;
  out[pos++] = static_cast<uint8_t>(Status::Ok);
  out[pos++] = static_cast<uint8_t>(st.kind);
  putU64LE(out + pos, st.size);
  pos += 8u;
  putU32LE(out + pos, st.mtime);
  pos += 4u;
  return sendInPlaceOk(static_cast<uint8_t>(Opcode::Stat), seq, pos);
}

bool UsbSerialSession::handleListDir(const uint16_t seq, const uint8_t* payload, const size_t len) {
  if (len < 8u) {
    return sendError(static_cast<uint8_t>(Opcode::ListDir), seq, Status::BadFrame, "short listdir");
  }
  const uint32_t startCursor = getU32LE(payload + 0);
  const uint16_t maxEntries = getU16LE(payload + 4);
  size_t cursor = 6u;
  if (!extractLenPrefixedPath(payload, len, cursor, pathA_, sizeof(pathA_))) {
    return sendError(static_cast<uint8_t>(Opcode::ListDir), seq, Status::InvalidPath, "invalid path");
  }

  // Close cached read file so directory listing respects single-reader hardware limits.
  closeReadCache();

  FileStat st{};
  if (!storage_.stat(pathA_, st)) {
    return sendError(static_cast<uint8_t>(Opcode::ListDir), seq, Status::IoError, "stat failed");
  }
  if (st.kind == EntryKind::NotFound) {
    return sendError(static_cast<uint8_t>(Opcode::ListDir), seq, Status::NotFound, "not found");
  }
  if (st.kind != EntryKind::Directory) {
    return sendError(static_cast<uint8_t>(Opcode::ListDir), seq, Status::InvalidPath, "not a directory");
  }

  // Payload layout: [status:1][hasMore:1][nextCursor:4][count:2][entries...]
  uint8_t* out = frameBuf_ + FRAME_HEADER_BYTES;
  ListPackContext pack{};
  pack.dst = out;
  pack.pos = 8u;
  pack.cap = MAX_PAYLOAD_BYTES;
  pack.count = 0;

  uint32_t nextCursor = startCursor;
  bool hasMore = false;
  if (!storage_.listDirPage(pathA_, startCursor, maxEntries, &packDirEntry, &pack, nextCursor, hasMore)) {
    return sendError(static_cast<uint8_t>(Opcode::ListDir), seq, Status::IoError, "listdir failed");
  }

  out[0] = static_cast<uint8_t>(Status::Ok);
  out[1] = hasMore ? 1u : 0u;
  putU32LE(out + 2, nextCursor);
  putU16LE(out + 6, pack.count);
  return sendInPlaceOk(static_cast<uint8_t>(Opcode::ListDir), seq, pack.pos);
}

bool UsbSerialSession::handleMkdir(const uint16_t seq, const uint8_t* payload, const size_t len) {
  size_t cursor = 0;
  if (!extractLenPrefixedPath(payload, len, cursor, pathA_, sizeof(pathA_))) {
    return sendError(static_cast<uint8_t>(Opcode::Mkdir), seq, Status::InvalidPath, "invalid path");
  }
  if (std::strcmp(pathA_, "/") == 0) {
    return sendResponse(static_cast<uint8_t>(Opcode::Mkdir), seq, Status::Ok, nullptr, 0);
  }
  if (!storage_.mkdirs(pathA_)) {
    return sendError(static_cast<uint8_t>(Opcode::Mkdir), seq, Status::IoError, "mkdir failed");
  }
  return sendResponse(static_cast<uint8_t>(Opcode::Mkdir), seq, Status::Ok, nullptr, 0);
}

bool UsbSerialSession::handleDelete(const uint16_t seq, const uint8_t* payload, const size_t len) {
  if (len < 3u) {
    return sendError(static_cast<uint8_t>(Opcode::Delete), seq, Status::BadFrame, "short delete");
  }
  const bool recursive = (payload[0] & DELETE_FLAG_RECURSIVE) != 0u;
  size_t cursor = 1u;
  if (!extractLenPrefixedPath(payload, len, cursor, pathA_, sizeof(pathA_))) {
    return sendError(static_cast<uint8_t>(Opcode::Delete), seq, Status::InvalidPath, "invalid path");
  }
  if (std::strcmp(pathA_, "/") == 0) {
    return sendError(static_cast<uint8_t>(Opcode::Delete), seq, Status::InvalidPath, "cannot delete root");
  }

  closeReadCache();
  if (writeActive_) {
    abortWrite();
  }

  FileStat st{};
  if (!storage_.stat(pathA_, st)) {
    return sendError(static_cast<uint8_t>(Opcode::Delete), seq, Status::IoError, "stat failed");
  }
  if (st.kind == EntryKind::NotFound) {
    return sendError(static_cast<uint8_t>(Opcode::Delete), seq, Status::NotFound, "not found");
  }

  const bool isDir = (st.kind == EntryKind::Directory);
  const bool ok = isDir ? storage_.removeDir(pathA_, recursive) : storage_.removeFile(pathA_);
  if (!ok) {
    return sendError(static_cast<uint8_t>(Opcode::Delete), seq, Status::IoError, "delete failed");
  }
  storage_.onPathModified(pathA_, isDir);
  return sendResponse(static_cast<uint8_t>(Opcode::Delete), seq, Status::Ok, nullptr, 0);
}

bool UsbSerialSession::handleRename(const uint16_t seq, const uint8_t* payload, const size_t len) {
  size_t cursor = 0;
  if (!extractLenPrefixedPath(payload, len, cursor, pathA_, sizeof(pathA_)) ||
      !extractLenPrefixedPath(payload, len, cursor, pathB_, sizeof(pathB_))) {
    return sendError(static_cast<uint8_t>(Opcode::Rename), seq, Status::InvalidPath, "invalid path");
  }
  if (std::strcmp(pathA_, "/") == 0 || std::strcmp(pathB_, "/") == 0) {
    return sendError(static_cast<uint8_t>(Opcode::Rename), seq, Status::InvalidPath, "cannot rename root");
  }

  closeReadCache();
  if (writeActive_) abortWrite();

  FileStat srcStat{};
  if (!storage_.stat(pathA_, srcStat) || srcStat.kind == EntryKind::NotFound) {
    return sendError(static_cast<uint8_t>(Opcode::Rename), seq, Status::NotFound, "source not found");
  }

  if (parentDirOf(pathB_, pathC_, sizeof(pathC_)) && std::strcmp(pathC_, "/") != 0) {
    storage_.mkdirs(pathC_);
  }

  if (!storage_.renamePath(pathA_, pathB_)) {
    return sendError(static_cast<uint8_t>(Opcode::Rename), seq, Status::IoError, "rename failed");
  }

  const bool isDir = (srcStat.kind == EntryKind::Directory);
  storage_.onPathModified(pathA_, isDir);
  storage_.onPathModified(pathB_, isDir);
  return sendResponse(static_cast<uint8_t>(Opcode::Rename), seq, Status::Ok, nullptr, 0);
}

bool UsbSerialSession::handleReadChunk(const uint16_t seq, const uint8_t* payload, const size_t len) {
  // Req: [offset:8][maxLen:2][pathLen:2][path...]
  if (len < 12u) {
    return sendError(static_cast<uint8_t>(Opcode::ReadChunk), seq, Status::BadFrame, "short read");
  }
  const uint64_t offset = getU64LE(payload + 0);
  uint16_t wantLen = getU16LE(payload + 8);
  if (wantLen == 0 || wantLen > maxChunkBytes_) {
    wantLen = maxChunkBytes_;
  }
  size_t cursor = 10u;
  if (!extractLenPrefixedPath(payload, len, cursor, pathA_, sizeof(pathA_))) {
    return sendError(static_cast<uint8_t>(Opcode::ReadChunk), seq, Status::InvalidPath, "invalid path");
  }
  if (std::strcmp(pathA_, "/") == 0) {
    return sendError(static_cast<uint8_t>(Opcode::ReadChunk), seq, Status::InvalidPath, "cannot read root");
  }

  if (!readOpen_ || std::strcmp(readPath_, pathA_) != 0) {
    closeReadCache();
    FileStat st{};
    if (!storage_.stat(pathA_, st)) {
      return sendError(static_cast<uint8_t>(Opcode::ReadChunk), seq, Status::IoError, "stat failed");
    }
    if (st.kind == EntryKind::NotFound) {
      return sendError(static_cast<uint8_t>(Opcode::ReadChunk), seq, Status::NotFound, "not found");
    }
    if (st.kind != EntryKind::File) {
      return sendError(static_cast<uint8_t>(Opcode::ReadChunk), seq, Status::InvalidPath, "not a file");
    }
    uint64_t openedSize = 0;
    if (!storage_.openRead(pathA_, openedSize)) {
      return sendError(static_cast<uint8_t>(Opcode::ReadChunk), seq, Status::IoError, "open failed");
    }
    readOpen_ = true;
    readSize_ = openedSize;
    std::strncpy(readPath_, pathA_, sizeof(readPath_) - 1u);
    readPath_[sizeof(readPath_) - 1u] = '\0';
  }

  // Resp: [status:1][totalSize:8][eof:1][dataLen:2][data...]
  uint8_t* out = frameBuf_ + FRAME_HEADER_BYTES;
  constexpr size_t READ_HDR_BYTES = 12u;
  uint16_t bytesRead = 0;
  bool eof = false;

  if (offset >= readSize_) {
    eof = true;
  } else {
    const uint64_t remaining = readSize_ - offset;
    const size_t toRead = static_cast<size_t>(std::min<uint64_t>(remaining, wantLen));
    const int n = storage_.readAt(offset, out + READ_HDR_BYTES, toRead);
    if (n < 0) {
      closeReadCache();
      return sendError(static_cast<uint8_t>(Opcode::ReadChunk), seq, Status::IoError, "read failed");
    }
    bytesRead = static_cast<uint16_t>(n);
    stats_.totalBytesRead += bytesRead;
    eof = (offset + bytesRead >= readSize_) || (bytesRead == 0);
  }

  const uint64_t totalSize = readSize_;
  if (eof) {
    closeReadCache();
  }

  out[0] = static_cast<uint8_t>(Status::Ok);
  putU64LE(out + 1, totalSize);
  out[9] = eof ? 1u : 0u;
  putU16LE(out + 10, bytesRead);
  return sendInPlaceOk(static_cast<uint8_t>(Opcode::ReadChunk), seq, READ_HDR_BYTES + bytesRead);
}

bool UsbSerialSession::handleWriteBegin(const uint16_t seq, const uint8_t* payload, const size_t len) {
  // Req: [expectedSize:8][pathLen:2][path...]
  if (len < 10u) {
    return sendError(static_cast<uint8_t>(Opcode::WriteBegin), seq, Status::BadFrame, "short write_begin");
  }
  const uint64_t expectedSize = getU64LE(payload + 0);
  size_t cursor = 8u;
  if (!extractLenPrefixedPath(payload, len, cursor, pathA_, sizeof(pathA_))) {
    return sendError(static_cast<uint8_t>(Opcode::WriteBegin), seq, Status::InvalidPath, "invalid path");
  }
  if (std::strcmp(pathA_, "/") == 0) {
    return sendError(static_cast<uint8_t>(Opcode::WriteBegin), seq, Status::InvalidPath, "cannot write root");
  }
  if (!makeTempPath(pathA_, pathB_, sizeof(pathB_))) {
    return sendError(static_cast<uint8_t>(Opcode::WriteBegin), seq, Status::InvalidPath, "path too long");
  }

  // Clean up any stale write and close cached reader before inspecting/opening files.
  abortWrite();
  closeReadCache();

  FileStat existingStat{};
  if (!storage_.stat(pathA_, existingStat)) {
    return sendError(static_cast<uint8_t>(Opcode::WriteBegin), seq, Status::IoError, "stat failed");
  }
  if (existingStat.kind == EntryKind::Directory) {
    return sendError(static_cast<uint8_t>(Opcode::WriteBegin), seq, Status::InvalidPath, "target is directory");
  }

  if (parentDirOf(pathA_, pathC_, sizeof(pathC_)) && std::strcmp(pathC_, "/") != 0) {
    if (!storage_.mkdirs(pathC_)) {
      return sendError(static_cast<uint8_t>(Opcode::WriteBegin), seq, Status::IoError, "mkdir parent failed");
    }
  }

  if (!storage_.openWriteTemp(pathB_)) {
    return sendError(static_cast<uint8_t>(Opcode::WriteBegin), seq, Status::IoError, "open tmp failed");
  }

  ++nextSessionId_;
  if (nextSessionId_ == 0) ++nextSessionId_;
  writeActive_ = true;
  writeSessionId_ = nextSessionId_;
  writeExpectedSize_ = expectedSize;
  writeBytes_ = 0;
  writeCrc_ = crc32Init();
  std::strncpy(writePath_, pathA_, sizeof(writePath_) - 1u);
  writePath_[sizeof(writePath_) - 1u] = '\0';
  std::strncpy(writeTmpPath_, pathB_, sizeof(writeTmpPath_) - 1u);
  writeTmpPath_[sizeof(writeTmpPath_) - 1u] = '\0';

  stats_.writeInProgress = true;
  stats_.currentWriteBytes = 0;
  stats_.currentWriteExpected = (expectedSize == UNKNOWN_SIZE) ? 0 : expectedSize;
  updateCurrentFileLabel(writePath_);

  uint8_t* out = frameBuf_ + FRAME_HEADER_BYTES;
  out[0] = static_cast<uint8_t>(Status::Ok);
  putU32LE(out + 1, writeSessionId_);
  putU16LE(out + 5, maxChunkBytes_);
  return sendInPlaceOk(static_cast<uint8_t>(Opcode::WriteBegin), seq, 7u);
}

bool UsbSerialSession::handleWriteData(const uint16_t seq, const uint8_t* payload, const size_t len) {
  // Req: [sessionId:4][offset:8][chunk bytes...]
  if (len < 12u) {
    return sendError(static_cast<uint8_t>(Opcode::WriteData), seq, Status::BadFrame, "short write_data");
  }
  const uint32_t sessionId = getU32LE(payload + 0);
  const uint64_t offset = getU64LE(payload + 4);
  if (!writeActive_ || sessionId != writeSessionId_) {
    return sendError(static_cast<uint8_t>(Opcode::WriteData), seq, Status::NoSession, "no write session");
  }
  if (offset != writeBytes_) {
    uint8_t extra[8];
    putU64LE(extra, writeBytes_);
    return sendResponse(static_cast<uint8_t>(Opcode::WriteData), seq, Status::OffsetMismatch, extra, sizeof(extra));
  }

  const uint8_t* chunk = payload + 12u;
  const size_t chunkLen = len - 12u;
  if (chunkLen > maxChunkBytes_) {
    return sendError(static_cast<uint8_t>(Opcode::WriteData), seq, Status::TooLarge, "chunk too large");
  }
  if (chunkLen > 0) {
    const size_t written = storage_.writeTemp(chunk, chunkLen);
    if (written != chunkLen) {
      abortWrite();
      return sendError(static_cast<uint8_t>(Opcode::WriteData), seq, Status::IoError, "sd write failed");
    }
    writeCrc_ = crc32Update(writeCrc_, chunk, chunkLen);
    writeBytes_ += written;
    stats_.currentWriteBytes = writeBytes_;
    stats_.totalBytesWritten += written;
  }

  uint8_t* out = frameBuf_ + FRAME_HEADER_BYTES;
  out[0] = static_cast<uint8_t>(Status::Ok);
  putU64LE(out + 1, writeBytes_);
  return sendInPlaceOk(static_cast<uint8_t>(Opcode::WriteData), seq, 9u);
}

bool UsbSerialSession::handleWriteEnd(const uint16_t seq, const uint8_t* payload, const size_t len) {
  // Req: [sessionId:4][totalBytes:8][expectedCrc32:4]
  if (len < 16u) {
    return sendError(static_cast<uint8_t>(Opcode::WriteEnd), seq, Status::BadFrame, "short write_end");
  }
  const uint32_t sessionId = getU32LE(payload + 0);
  const uint64_t totalBytes = getU64LE(payload + 4);
  const uint32_t expectedCrc = getU32LE(payload + 12);

  if (!writeActive_ || sessionId != writeSessionId_) {
    return sendError(static_cast<uint8_t>(Opcode::WriteEnd), seq, Status::NoSession, "no write session");
  }

  const uint32_t actualCrc = crc32Final(writeCrc_);
  if (totalBytes != writeBytes_) {
    abortWrite();
    return sendError(static_cast<uint8_t>(Opcode::WriteEnd), seq, Status::OffsetMismatch, "size mismatch");
  }
  if (actualCrc != expectedCrc) {
    abortWrite();
    return sendError(static_cast<uint8_t>(Opcode::WriteEnd), seq, Status::CrcMismatch, "crc mismatch");
  }

  if (!storage_.flushAndCloseTemp()) {
    abortWrite();
    return sendError(static_cast<uint8_t>(Opcode::WriteEnd), seq, Status::IoError, "flush failed");
  }

  if (!storage_.replaceFile(writeTmpPath_, writePath_)) {
    abortWrite();
    return sendError(static_cast<uint8_t>(Opcode::WriteEnd), seq, Status::IoError, "replace failed");
  }

  const uint64_t finalSize = writeBytes_;
  std::strncpy(pathA_, writePath_, sizeof(pathA_) - 1u);
  pathA_[sizeof(pathA_) - 1u] = '\0';

  writeActive_ = false;
  writeSessionId_ = 0;
  writeExpectedSize_ = 0;
  writeBytes_ = 0;
  writeCrc_ = crc32Init();
  writePath_[0] = '\0';
  writeTmpPath_[0] = '\0';

  stats_.writeInProgress = false;
  stats_.filesWritten++;
  stats_.currentWriteBytes = finalSize;
  stats_.currentWriteExpected = finalSize;

  storage_.onPathModified(pathA_, false);

  uint8_t* out = frameBuf_ + FRAME_HEADER_BYTES;
  out[0] = static_cast<uint8_t>(Status::Ok);
  putU64LE(out + 1, finalSize);
  putU32LE(out + 9, actualCrc);
  return sendInPlaceOk(static_cast<uint8_t>(Opcode::WriteEnd), seq, 13u);
}

bool UsbSerialSession::handleWriteAbort(const uint16_t seq, const uint8_t* payload, const size_t len) {
  if (len < 4u) {
    return sendError(static_cast<uint8_t>(Opcode::WriteAbort), seq, Status::BadFrame, "short write_abort");
  }
  const uint32_t sessionId = getU32LE(payload + 0);
  if (writeActive_ && (sessionId == 0 || sessionId == writeSessionId_)) {
    abortWrite();
  }
  return sendResponse(static_cast<uint8_t>(Opcode::WriteAbort), seq, Status::Ok, nullptr, 0);
}

bool UsbSerialSession::handleBye(const uint16_t seq) {
  abortWrite();
  closeReadCache();
  stats_.hostConnected = false;
  return sendResponse(static_cast<uint8_t>(Opcode::Bye), seq, Status::Ok, nullptr, 0);
}

}  // namespace usbserial

#endif  // !defined(ARDUINO_ARCH_ESP32) || !FREEINK_CAP_USB_MSC
