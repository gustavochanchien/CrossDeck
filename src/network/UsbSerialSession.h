#pragma once

#include <cstddef>
#include <cstdint>

#include "UsbSerialProtocol.h"

namespace usbserial {

struct DeviceInfo {
  const char* model = "CrossDeck";
  const char* firmware = "0.0.0";
};

struct FileStat {
  EntryKind kind = EntryKind::NotFound;
  uint64_t size = 0;
  uint32_t mtime = 0;
};

struct DirEntry {
  EntryKind kind = EntryKind::File;
  uint64_t size = 0;
  uint32_t mtime = 0;
  char name[256] = {};
};

struct SessionStats {
  bool hostConnected = false;
  bool writeInProgress = false;
  uint32_t filesWritten = 0;
  uint64_t totalBytesWritten = 0;
  uint64_t totalBytesRead = 0;
  uint64_t currentWriteBytes = 0;
  uint64_t currentWriteExpected = 0;
  char currentFileName[64] = {};
};

// Abstract filesystem backend so UsbSerialSession is testable on host without
// SdFat/Arduino while binding directly to HalStorage on ESP32.
class IUsbStorage {
 public:
  virtual ~IUsbStorage() = default;

  virtual uint64_t totalBytes() = 0;
  virtual bool usedBytes(uint64_t& out) = 0;
  virtual bool stat(const char* path, FileStat& out) = 0;

  // Iterates directory entries starting at `cursor` (0-based). Calls `emit(entry, ctx)`
  // for each entry. When `emit` returns false, stops BEFORE advancing `nextCursor`
  // past that entry and sets `hasMore = true`.
  virtual bool listDirPage(const char* path, uint32_t cursor, uint16_t maxEntries,
                           bool (*emit)(const DirEntry&, void* ctx), void* ctx, uint32_t& nextCursor,
                           bool& hasMore) = 0;

  virtual bool mkdirs(const char* path) = 0;
  virtual bool removeFile(const char* path) = 0;
  virtual bool removeDir(const char* path, bool recursive) = 0;
  virtual bool renamePath(const char* oldPath, const char* newPath) = 0;

  virtual bool openRead(const char* path, uint64_t& outSize) = 0;
  virtual int readAt(uint64_t offset, uint8_t* buf, size_t len) = 0;
  virtual void closeRead() = 0;

  virtual bool openWriteTemp(const char* tmpPath) = 0;
  virtual size_t writeTemp(const uint8_t* data, size_t len) = 0;
  virtual bool flushAndCloseTemp() = 0;
  virtual void abortTemp(const char* tmpPath) = 0;
  virtual bool replaceFile(const char* tmpPath, const char* dstPath) = 0;

  virtual void onPathModified(const char* path, bool isDirectoryOp) = 0;
};

// Byte-stream sink for transmitting wire-framed responses.
using WriteWireFn = bool (*)(const uint8_t* data, size_t len, void* ctx);

// Stateful USB-Serial SD bridge session (~9.6 KB object; allocate once via
// makeUniqueNoThrow in onEnter() and free in onExit(), zero hot-path churn).
class UsbSerialSession final {
 public:
  UsbSerialSession(IUsbStorage& storage, DeviceInfo info, WriteWireFn writeFn, void* writeCtx,
                   uint16_t maxChunkBytes = MAX_CHUNK_BYTES);
  ~UsbSerialSession();

  UsbSerialSession(const UsbSerialSession&) = delete;
  UsbSerialSession& operator=(const UsbSerialSession&) = delete;

  // Feeds one incoming wire byte. Returns true if a valid protocol request was
  // processed and a response was transmitted.
  bool feedByte(uint8_t byte);

  // Aborts any uncommitted write session (closing & deleting its .tmp file)
  // and closes any cached read handle.
  void abortWrite();
  void closeReadCache();
  void markDisconnected();
  void reset();

  const SessionStats& stats() const { return stats_; }
  bool isWriteActive() const { return writeActive_; }
  uint16_t maxChunkBytes() const { return maxChunkBytes_; }

 private:
  bool processEncodedFrame(size_t encodedLen);
  bool sendResponse(uint8_t reqOpcode, uint16_t seq, Status status, const uint8_t* extraPayload, size_t extraLen);
  bool sendInPlaceOk(uint8_t reqOpcode, uint16_t seq, size_t totalPayloadLen);
  bool sendError(uint8_t reqOpcode, uint16_t seq, Status status, const char* msg = nullptr);

  bool handleHello(uint16_t seq, const uint8_t* payload, size_t len);
  bool handlePing(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleStat(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleListDir(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleMkdir(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleDelete(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleRename(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleReadChunk(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleWriteBegin(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleWriteData(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleWriteEnd(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleWriteAbort(uint16_t seq, const uint8_t* payload, size_t len);
  bool handleBye(uint16_t seq);

  void updateCurrentFileLabel(const char* normPath);

  IUsbStorage& storage_;
  DeviceInfo info_;
  WriteWireFn writeFn_;
  void* writeCtx_;
  uint16_t maxChunkBytes_ = MAX_CHUNK_BYTES;

  // Half-duplex buffers: wireBuf_ collects incoming COBS bytes and is reused
  // to emit the COBS-encoded reply; frameBuf_ holds decoded RX or built TX frame.
  uint8_t wireBuf_[MAX_WIRE_PACKET_BYTES]{};
  uint8_t frameBuf_[MAX_RAW_FRAME_BYTES]{};
  size_t rxLen_ = 0;
  bool rxOverflow_ = false;

  // Scratch path buffers stored on the heap-allocated session (keeps stack tiny).
  char pathA_[256]{};
  char pathB_[256]{};
  char pathC_[256]{};

  // Cached single open read file for fast sequential READ_CHUNK streaming.
  bool readOpen_ = false;
  uint64_t readSize_ = 0;
  char readPath_[256]{};

  // Active atomic write session (streams into writeTmpPath_, commits via replaceFile).
  bool writeActive_ = false;
  uint32_t nextSessionId_ = 0;
  uint32_t writeSessionId_ = 0;
  uint64_t writeExpectedSize_ = 0;
  uint64_t writeBytes_ = 0;
  uint32_t writeCrc_ = 0;
  char writePath_[256]{};
  char writeTmpPath_[256]{};

  SessionStats stats_{};
};

}  // namespace usbserial
