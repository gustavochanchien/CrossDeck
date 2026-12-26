#pragma once

#include <HalStorage.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace zmachine {

// Build a deterministic collision-resistant save path from a full story path.
std::string makeSavePath(const std::string& savesDir, const std::string& storyPath);

enum class RunState : uint8_t {
  Unloaded = 0,
  Running = 1,
  WaitingLine = 2,  // Waiting for submitLine("command")
  WaitingChar = 3,  // Waiting for submitChar(ch)
  Halted = 4,       // Clean quit
  Error = 5,
};

struct StatusBar {
  std::string location;
  int16_t scoreOrHours = 0;
  int16_t turnsOrMinutes = 0;
  bool isTimeGame = false;
};

// Compact Z-Machine v3 / v4 / v5 bytecode interpreter engineered for ESP32-C3:
// - Keeps dynamic writable memory (0..staticMem-1) in RAM
// - Pages read-only static/high memory directly from SD card via a 4 KB (8 x 512 B) LRU cache
class ZMachine {
 public:
  ZMachine() = default;
  ~ZMachine() { close(); }

  ZMachine(const ZMachine&) = delete;
  ZMachine& operator=(const ZMachine&) = delete;

  // Load a .z3 / .z4 / .z5 story from SD card path.
  bool loadFromFile(const std::string& storyPath, const std::string& savePath = "");
  // Load directly from an in-memory buffer (great for unit tests).
  bool loadFromMemory(const uint8_t* data, size_t len, const std::string& savePath = "");
  void close();

  // Execute instructions until the story needs input (WaitingLine/WaitingChar), quits, or hits maxSteps.
  RunState stepUntilInput(uint32_t maxSteps = 20000);
  uint32_t lastStepWork() const { return stepWork; }
  void abortWithError(const std::string& msg) { fail(msg); }

  // Supply player input when in WaitingLine / WaitingChar state.
  bool submitLine(const std::string& command);
  bool submitChar(uint8_t zsciiChar);

  // Save/restore full VM snapshot to savePath.
  bool saveSnapshot(const std::string& path = "") const;
  bool restoreSnapshot(const std::string& path = "");

  RunState state() const { return runState; }
  uint8_t version() const { return ver; }
  const std::string& errorMessage() const { return errMsg; }
  const std::string& outputBuffer() const { return outBuf; }
  void clearOutputBuffer() { outBuf.clear(); }

  // Read current v3 status line (room name + score/turns).
  StatusBar readStatusBar();

 private:
  static constexpr size_t PAGE_SIZE = 512;
  static constexpr size_t NUM_CACHE_PAGES = 8;  // 4 KB static/high ROM cache
  static constexpr size_t MAX_DYNAMIC_RAM = 48 * 1024;
  static constexpr size_t MAX_STACK = 512;
  static constexpr size_t MAX_FRAMES = 32;
  static constexpr size_t MAX_DECODED_ZSTRING = 2048;
  static constexpr size_t MAX_DECODED_ZWORDS = 2048;
  static constexpr size_t MAX_OUT_BUF = 16 * 1024;
  static constexpr size_t MAX_PRINT_TABLE_CHARS = 4096;

  struct CachePage {
    uint32_t pageNum = 0xFFFFFFFFu;
    uint32_t lastUse = 0;
    uint8_t data[PAGE_SIZE];
  };

  struct CallFrame {
    uint32_t returnPc = 0;
    uint16_t stackBase = 0;
    uint16_t locals[15] = {0};
    uint8_t numLocals = 0;
    uint8_t numArgs = 0;
    int16_t storeVar = -1;  // -1 for call_*n (discard result)
  };

  bool initHeader();
  uint8_t readByte(uint32_t addr);
  uint16_t readWord(uint32_t addr);
  void writeByte(uint32_t addr, uint8_t val);
  void writeWord(uint32_t addr, uint16_t val);

  uint16_t getVar(uint8_t var, bool indirect = false);
  void setVar(uint8_t var, uint16_t val, bool indirect = false);
  bool pushStack(uint16_t v);
  uint16_t popStack();

  uint32_t unpackRoutineAddr(uint16_t packed) const;
  uint32_t unpackStringAddr(uint16_t packed) const;

  void doBranch(bool cond);
  void doCall(uint16_t packedAddr, const uint16_t* args, uint8_t argCount, int16_t storeVar);
  void doReturn(uint16_t value);

  // Z-string decoding & dictionary tokenization
  uint32_t decodeZString(uint32_t addr, std::string& out, int depth = 0, size_t maxOutLen = MAX_DECODED_ZSTRING,
                         size_t maxWords = MAX_DECODED_ZWORDS);
  void encodeDictWord(const std::string& word, uint8_t* outBytes) const;
  uint16_t lookupDictWord(uint32_t dictAddr, const std::string& word);
  void tokenizeText(uint32_t textBuf, uint32_t parseBuf, uint32_t dictAddr, bool flagUnknown);

  // Object tree helpers (v3 & v4/v5)
  uint32_t objectEntryAddr(uint16_t obj) const;
  uint16_t getObjParent(uint16_t obj);
  uint16_t getObjSibling(uint16_t obj);
  uint16_t getObjChild(uint16_t obj);
  void setObjParent(uint16_t obj, uint16_t val);
  void setObjSibling(uint16_t obj, uint16_t val);
  void setObjChild(uint16_t obj, uint16_t val);
  bool testAttr(uint16_t obj, uint8_t attr);
  void setAttr(uint16_t obj, uint8_t attr, bool on);
  void removeObj(uint16_t obj);
  void insertObj(uint16_t obj, uint16_t dest);
  uint32_t propTableAddr(uint16_t obj);
  uint32_t firstPropAddr(uint16_t obj);
  bool readPropHeader(uint32_t addr, uint8_t& propNum, uint16_t& propLen, uint32_t& dataAddr);
  uint16_t getPropValue(uint16_t obj, uint8_t propNum);
  uint16_t getPropDataAddr(uint16_t obj, uint8_t propNum);
  uint8_t getNextProp(uint16_t obj, uint8_t propNum);
  void putPropValue(uint16_t obj, uint8_t propNum, uint16_t val);
  uint16_t getPropLenFromDataAddr(uint32_t dataAddr);
  void printObjectName(uint16_t obj, std::string& out);

  void emitChar(uint8_t zscii);
  void emitString(const std::string& s);
  bool execInstruction();
  void fail(const std::string& msg);

  // Backing store
  HalFile storyFile;
  bool useMemBuf = false;
  const uint8_t* memBuf = nullptr;
  size_t storySize = 0;
  std::string storyFilePath;
  std::string defaultSavePath;

  // Dynamic RAM + LRU cache for static/high ROM
  std::unique_ptr<uint8_t[]> dynRam;
  size_t dynRamSize = 0;
  CachePage cache[NUM_CACHE_PAGES];
  uint32_t cacheClock = 0;

  // Header metadata
  uint8_t ver = 0;
  uint16_t staticMem = 0;
  uint16_t highMem = 0;
  uint16_t initPc = 0;
  uint16_t dictAddr = 0;
  uint16_t objTableAddr = 0;
  uint16_t globalsAddr = 0;
  uint16_t abbrevAddr = 0;
  uint32_t routineOffset = 0;
  uint32_t stringOffset = 0;

  // CPU state
  uint32_t pc = 0;
  uint16_t evalStack[MAX_STACK] = {0};
  uint16_t sp = 0;
  CallFrame frames[MAX_FRAMES];
  uint8_t fp = 0;
  uint32_t rngState = 0x12345678u;

  // Pending I/O state
  uint32_t pendingTextBuf = 0;
  uint32_t pendingParseBuf = 0;
  int16_t pendingStoreVar = -1;
  uint8_t activeWindow = 0;
  uint16_t memStreamAddr = 0;
  bool memStreamActive = false;

  RunState runState = RunState::Unloaded;
  uint32_t stepWork = 0;
  std::string errMsg;
  std::string outBuf;
};

}  // namespace zmachine
