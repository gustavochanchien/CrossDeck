#include "ZMachine.h"

#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace zmachine {
namespace {

constexpr char ALPHABET_A0[27] = "abcdefghijklmnopqrstuvwxyz";
constexpr char ALPHABET_A1[27] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
constexpr char ALPHABET_A2[27] = " \n0123456789.,!?_#'\"/\\-:()";

constexpr uint32_t SNAP_MAGIC = 0x314D5A43u;  // "CZM1"

}  // namespace

std::string makeSavePath(const std::string& savesDir, const std::string& storyPath) {
  const size_t slash = storyPath.find_last_of('/');
  const std::string fileName = (slash == std::string::npos) ? storyPath : storyPath.substr(slash + 1);
  const size_t dot = fileName.find_last_of('.');
  const std::string stemRaw = (dot == std::string::npos) ? fileName : fileName.substr(0, dot);

  std::string stem;
  stem.reserve(std::min<size_t>(stemRaw.size(), 32));
  for (char c : stemRaw) {
    if (stem.size() >= 32) break;
    const unsigned char uc = static_cast<unsigned char>(c);
    if (std::isalnum(uc) || c == '_' || c == '-') {
      stem.push_back(static_cast<char>(std::tolower(uc)));
    } else if (c == ' ') {
      stem.push_back('_');
    }
  }
  if (stem.empty()) stem = "story";

  // 32-bit FNV-1a hash over full storyPath prevents collisions across case, punctuation, extensions, or truncation.
  uint32_t h = 2166136261u;
  for (unsigned char c : storyPath) {
    h ^= c;
    h *= 16777619u;
  }

  char suffix[16];
  std::snprintf(suffix, sizeof(suffix), "_%08lx.zsave", static_cast<unsigned long>(h));
  return savesDir + "/" + stem + suffix;
}

void ZMachine::close() {
  if (storyFile) storyFile.close();
  useMemBuf = false;
  memBuf = nullptr;
  storySize = 0;
  dynRam.reset();
  dynRamSize = 0;
  outBuf.clear();
  errMsg.clear();
  runState = RunState::Unloaded;
  for (auto& p : cache) {
    p.pageNum = 0xFFFFFFFFu;
    p.lastUse = 0;
  }
}

bool ZMachine::loadFromFile(const std::string& path, const std::string& savePath) {
  close();
  storyFilePath = path;
  defaultSavePath = savePath;
  if (!Storage.openFileForRead("ZVM", path, storyFile)) {
    fail("Could not open story file");
    return false;
  }
  storySize = storyFile.size();
  if (storySize < 64) {
    fail("Story file too small");
    return false;
  }
  useMemBuf = false;
  return initHeader();
}

bool ZMachine::loadFromMemory(const uint8_t* data, const size_t len, const std::string& savePath) {
  close();
  if (!data || len < 64) {
    fail("Invalid Z-code buffer");
    return false;
  }
  useMemBuf = true;
  memBuf = data;
  storySize = len;
  defaultSavePath = savePath;
  return initHeader();
}

bool ZMachine::initHeader() {
  // Read first 64 header bytes
  uint8_t hdr[64] = {0};
  if (useMemBuf) {
    std::memcpy(hdr, memBuf, 64);
  } else {
    storyFile.seek(0);
    if (storyFile.read(hdr, 64) != 64) {
      fail("Failed to read Z-code header");
      return false;
    }
  }

  ver = hdr[0];
  if (ver != 3 && ver != 4 && ver != 5) {
    fail("Only Z-Machine v3/v4/v5 stories are supported (got v" + std::to_string(ver) + ")");
    return false;
  }

  auto u16 = [&](const int off) -> uint16_t { return static_cast<uint16_t>((hdr[off] << 8) | hdr[off + 1]); };
  highMem = u16(0x04);
  initPc = u16(0x06);
  dictAddr = u16(0x08);
  objTableAddr = u16(0x0A);
  globalsAddr = u16(0x0C);
  staticMem = u16(0x0E);
  abbrevAddr = u16(0x18);
  routineOffset = (ver >= 6) ? static_cast<uint32_t>(u16(0x28)) * 8u : 0u;
  stringOffset = (ver >= 6) ? static_cast<uint32_t>(u16(0x2A)) * 8u : 0u;

  if (staticMem < 64 || staticMem > storySize || staticMem > MAX_DYNAMIC_RAM) {
    fail("Dynamic RAM size unsupported (" + std::to_string(staticMem) + " B)");
    return false;
  }

  dynRam = makeUniqueNoThrow<uint8_t[]>(staticMem);
  if (!dynRam) {
    fail("Out of memory allocating dynamic Z-RAM (" + std::to_string(staticMem) + " B)");
    return false;
  }
  dynRamSize = staticMem;
  if (useMemBuf) {
    std::memcpy(dynRam.get(), memBuf, staticMem);
  } else {
    storyFile.seek(0);
    size_t got = 0;
    while (got < staticMem) {
      const int n = storyFile.read(dynRam.get() + got, staticMem - got);
      if (n <= 0) break;
      got += static_cast<size_t>(n);
    }
    if (got != staticMem) {
      fail("Short read loading dynamic Z-RAM");
      return false;
    }
  }

  // Advertise interpreter capabilities in header flags
  if (ver == 3) {
    dynRam[0x01] = static_cast<uint8_t>((dynRam[0x01] & ~0x30u) | 0x20u);  // status line available, screen splitting ok
  } else {
    dynRam[0x01] = 0x00;  // standard monochrome text output
    dynRam[0x1E] = 6;     // interpreter number
    dynRam[0x1F] = 'A';   // interpreter version
    dynRam[0x20] = 24;    // screen height in lines
    dynRam[0x21] = 44;    // screen width in chars
    if (ver >= 5) {
      writeWord(0x22, 44);
      writeWord(0x24, 24);
      dynRam[0x26] = 1;
      dynRam[0x27] = 1;
    }
  }

  pc = initPc;
  sp = 0;
  fp = 0;
  frames[0] = CallFrame{};
  activeWindow = 0;
  memStreamActive = false;
  outBuf.clear();
  errMsg.clear();
  runState = RunState::Running;
  return true;
}

void ZMachine::fail(const std::string& msg) {
  errMsg = msg;
  runState = RunState::Error;
  LOG_ERR("ZVM", "%s", msg.c_str());
}

uint8_t ZMachine::readByte(const uint32_t addr) {
  if (addr < dynRamSize) return dynRam[addr];
  if (addr >= storySize) return 0;
  if (useMemBuf) return memBuf[addr];

  const uint32_t pageNum = addr / PAGE_SIZE;
  const uint32_t pageOff = addr % PAGE_SIZE;
  cacheClock++;

  size_t victim = 0;
  uint32_t oldest = cache[0].lastUse;
  for (size_t i = 0; i < NUM_CACHE_PAGES; ++i) {
    if (cache[i].pageNum == pageNum) {
      cache[i].lastUse = cacheClock;
      return cache[i].data[pageOff];
    }
    if (cache[i].pageNum == 0xFFFFFFFFu) {
      victim = i;
      oldest = 0;
    } else if (cache[i].lastUse < oldest) {
      oldest = cache[i].lastUse;
      victim = i;
    }
  }

  const uint32_t base = pageNum * PAGE_SIZE;
  const size_t toRead = std::min<size_t>(PAGE_SIZE, storySize - base);
  std::memset(cache[victim].data, 0, PAGE_SIZE);
  storyFile.seek(base);
  storyFile.read(cache[victim].data, toRead);
  cache[victim].pageNum = pageNum;
  cache[victim].lastUse = cacheClock;
  return cache[victim].data[pageOff];
}

uint16_t ZMachine::readWord(const uint32_t addr) {
  return static_cast<uint16_t>((static_cast<uint16_t>(readByte(addr)) << 8) | readByte(addr + 1));
}

void ZMachine::writeByte(const uint32_t addr, const uint8_t val) {
  if (addr < dynRamSize) dynRam[addr] = val;
}

void ZMachine::writeWord(const uint32_t addr, const uint16_t val) {
  writeByte(addr, static_cast<uint8_t>(val >> 8));
  writeByte(addr + 1, static_cast<uint8_t>(val & 0xFFu));
}

bool ZMachine::pushStack(const uint16_t v) {
  if (sp >= MAX_STACK) {
    fail("Eval stack overflow");
    return false;
  }
  evalStack[sp++] = v;
  return true;
}

uint16_t ZMachine::popStack() {
  if (sp <= frames[fp].stackBase) {
    fail("Eval stack underflow");
    return 0;
  }
  return evalStack[--sp];
}

uint16_t ZMachine::getVar(const uint8_t var, const bool indirect) {
  if (var == 0) {
    if (indirect) {
      return (sp > frames[fp].stackBase) ? evalStack[sp - 1] : 0;
    }
    return popStack();
  }
  if (var < 16) {
    return frames[fp].locals[var - 1];
  }
  return readWord(static_cast<uint32_t>(globalsAddr) + static_cast<uint32_t>(var - 16) * 2u);
}

void ZMachine::setVar(const uint8_t var, const uint16_t val, const bool indirect) {
  if (var == 0) {
    if (indirect) {
      if (sp > frames[fp].stackBase) evalStack[sp - 1] = val;
    } else {
      pushStack(val);
    }
    return;
  }
  if (var < 16) {
    frames[fp].locals[var - 1] = val;
    return;
  }
  writeWord(static_cast<uint32_t>(globalsAddr) + static_cast<uint32_t>(var - 16) * 2u, val);
}

uint32_t ZMachine::unpackRoutineAddr(const uint16_t packed) const {
  return (ver <= 3) ? static_cast<uint32_t>(packed) * 2u : (static_cast<uint32_t>(packed) * 4u + routineOffset);
}

uint32_t ZMachine::unpackStringAddr(const uint16_t packed) const {
  return (ver <= 3) ? static_cast<uint32_t>(packed) * 2u : (static_cast<uint32_t>(packed) * 4u + stringOffset);
}

void ZMachine::doBranch(const bool cond) {
  const uint8_t b1 = readByte(pc++);
  const bool branchOnTrue = (b1 & 0x80u) != 0;
  int16_t offset = 0;
  if (b1 & 0x40u) {
    offset = static_cast<int16_t>(b1 & 0x3Fu);
  } else {
    const uint8_t b2 = readByte(pc++);
    uint16_t raw = static_cast<uint16_t>(((b1 & 0x3Fu) << 8) | b2);
    if (raw & 0x2000u) raw |= 0xC000u;  // 14-bit signed sign-extend
    offset = static_cast<int16_t>(raw);
  }
  if (cond == branchOnTrue) {
    if (offset == 0) {
      doReturn(0);
    } else if (offset == 1) {
      doReturn(1);
    } else {
      pc = static_cast<uint32_t>(static_cast<int32_t>(pc) + offset - 2);
    }
  }
}

void ZMachine::doCall(const uint16_t packedAddr, const uint16_t* args, const uint8_t argCount, const int16_t storeVar) {
  if (packedAddr == 0) {
    if (storeVar >= 0) setVar(static_cast<uint8_t>(storeVar), 0);
    return;
  }
  if (fp + 1 >= MAX_FRAMES) {
    fail("Call stack overflow");
    return;
  }
  uint32_t addr = unpackRoutineAddr(packedAddr);
  const uint8_t numLocals = readByte(addr++);
  if (numLocals > 15) {
    fail("Invalid routine local count");
    return;
  }

  fp++;
  CallFrame& f = frames[fp];
  f = CallFrame{};
  f.returnPc = pc;
  f.stackBase = sp;
  f.numLocals = numLocals;
  f.numArgs = argCount;
  f.storeVar = storeVar;

  for (uint8_t i = 0; i < numLocals; ++i) {
    if (ver <= 4) {
      f.locals[i] = readWord(addr);
      addr += 2;
    } else {
      f.locals[i] = 0;
    }
  }
  for (uint8_t i = 0; i < argCount && i < numLocals; ++i) {
    f.locals[i] = args[i];
  }
  pc = addr;
}

void ZMachine::doReturn(const uint16_t value) {
  if (fp == 0) {
    runState = RunState::Halted;
    return;
  }
  const CallFrame ret = frames[fp--];
  sp = ret.stackBase;
  pc = ret.returnPc;
  if (ret.storeVar >= 0) {
    setVar(static_cast<uint8_t>(ret.storeVar), value);
  }
}

void ZMachine::emitChar(const uint8_t zscii) {
  if (memStreamActive) {
    const uint16_t len = readWord(memStreamAddr);
    writeByte(memStreamAddr + 2u + len, zscii);
    writeWord(memStreamAddr, static_cast<uint16_t>(len + 1));
    return;
  }
  if (activeWindow != 0) return;  // Keep upper-window cursor drawing out of main transcript
  if (outBuf.size() >= MAX_OUT_BUF) return;
  if (zscii == 13 || zscii == 10) {
    outBuf.push_back('\n');
  } else if (zscii >= 32 && zscii <= 126) {
    outBuf.push_back(static_cast<char>(zscii));
  }
}

void ZMachine::emitString(const std::string& s) {
  for (const char c : s) {
    emitChar(c == '\n' ? 13 : static_cast<uint8_t>(c));
  }
}

uint32_t ZMachine::decodeZString(uint32_t addr, std::string& out, const int depth, const size_t maxOutLen,
                                 const size_t maxWords) {
  if (depth > 4) return addr;
  if (addr >= storySize || storySize - addr < 2u) return addr;
  const size_t outLimit = (depth == 0) ? (out.size() + maxOutLen) : maxOutLen;
  int shift = 0;
  int abbrevMode = 0;
  int tenBitState = 0;
  uint16_t tenBitVal = 0;
  size_t wordsRead = 0;

  while (wordsRead < maxWords && addr < storySize && storySize - addr >= 2u && out.size() < outLimit) {
    const uint16_t w = readWord(addr);
    addr += 2;
    ++wordsRead;
    ++stepWork;
    const uint8_t zs[3] = {
        static_cast<uint8_t>((w >> 10) & 0x1Fu),
        static_cast<uint8_t>((w >> 5) & 0x1Fu),
        static_cast<uint8_t>(w & 0x1Fu),
    };
    for (uint8_t z : zs) {
      if (out.size() >= outLimit) break;
      if (tenBitState == 1) {
        tenBitVal = static_cast<uint16_t>(z << 5);
        tenBitState = 2;
        continue;
      }
      if (tenBitState == 2) {
        tenBitVal |= z;
        tenBitState = 0;
        if (tenBitVal == 13) out.push_back('\n');
        else if (tenBitVal >= 32 && tenBitVal <= 126) out.push_back(static_cast<char>(tenBitVal));
        continue;
      }
      if (abbrevMode > 0) {
        const uint16_t idx = static_cast<uint16_t>((abbrevMode - 1) * 32 + z);
        const uint32_t entryAddr = static_cast<uint32_t>(abbrevAddr) + idx * 2u;
        if (abbrevAddr != 0 && entryAddr + 1u < storySize) {
          const uint16_t wordAddr = readWord(entryAddr);
          decodeZString(static_cast<uint32_t>(wordAddr) * 2u, out, depth + 1, outLimit, maxWords);
        }
        abbrevMode = 0;
        continue;
      }

      if (z == 0) {
        out.push_back(' ');
        shift = 0;
      } else if (z >= 1 && z <= 3) {
        abbrevMode = z;
        shift = 0;
      } else if (z == 4) {
        shift = 1;
      } else if (z == 5) {
        shift = 2;
      } else {
        if (shift == 2 && z == 6) {
          tenBitState = 1;
        } else {
          const int idx = z - 6;
          if (idx >= 0 && idx < 26) {
            if (shift == 0) out.push_back(ALPHABET_A0[idx]);
            else if (shift == 1) out.push_back(ALPHABET_A1[idx]);
            else out.push_back(ALPHABET_A2[idx]);
          }
        }
        shift = 0;
      }
    }
    if (w & 0x8000u) break;
  }
  return addr;
}

void ZMachine::encodeDictWord(const std::string& word, uint8_t* outBytes) const {
  const size_t maxZ = (ver <= 3) ? 6 : 9;
  uint8_t zc[9];
  std::fill(std::begin(zc), std::end(zc), static_cast<uint8_t>(5));  // pad with Z-char 5
  size_t n = 0;

  for (const char rawC : word) {
    if (n >= maxZ) break;
    const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(rawC)));
    if (c >= 'a' && c <= 'z') {
      zc[n++] = static_cast<uint8_t>(c - 'a' + 6);
    } else {
      const char* p2 = std::strchr(ALPHABET_A2 + 2, c);  // skip space & newline
      if (p2) {
        if (n + 2 <= maxZ) {
          zc[n++] = 5;
          zc[n++] = static_cast<uint8_t>((p2 - ALPHABET_A2) + 6);
        }
      } else if (n + 4 <= maxZ) {
        const uint8_t code = static_cast<uint8_t>(c);
        zc[n++] = 5;
        zc[n++] = 6;
        zc[n++] = static_cast<uint8_t>((code >> 5) & 0x1Fu);
        zc[n++] = static_cast<uint8_t>(code & 0x1Fu);
      }
    }
  }

  const size_t words = (ver <= 3) ? 2 : 3;
  for (size_t i = 0; i < words; ++i) {
    uint16_t w = static_cast<uint16_t>((zc[i * 3] << 10) | (zc[i * 3 + 1] << 5) | zc[i * 3 + 2]);
    if (i == words - 1) w |= 0x8000u;
    outBytes[i * 2] = static_cast<uint8_t>(w >> 8);
    outBytes[i * 2 + 1] = static_cast<uint8_t>(w & 0xFFu);
  }
}

uint16_t ZMachine::lookupDictWord(const uint32_t dAddr, const std::string& word) {
  if (dAddr == 0) return 0;
  const uint8_t numSeps = readByte(dAddr);
  const uint8_t entryLen = readByte(dAddr + 1u + numSeps);
  const int16_t rawCount = static_cast<int16_t>(readWord(dAddr + 2u + numSeps));
  const bool sorted = (rawCount >= 0);
  const uint16_t count = static_cast<uint16_t>(sorted ? rawCount : -rawCount);
  const uint32_t base = dAddr + 4u + numSeps;
  if (count == 0 || entryLen < 4) return 0;

  uint8_t target[6] = {0};
  encodeDictWord(word, target);
  const size_t cmpLen = (ver <= 3) ? 4 : 6;

  auto cmpAt = [&](const uint16_t idx) -> int {
    const uint32_t ea = base + static_cast<uint32_t>(idx) * entryLen;
    for (size_t i = 0; i < cmpLen; ++i) {
      const uint8_t eb = readByte(ea + i);
      if (target[i] != eb) return (target[i] < eb) ? -1 : 1;
    }
    return 0;
  };

  if (sorted) {
    int lo = 0;
    int hi = static_cast<int>(count) - 1;
    while (lo <= hi) {
      const int mid = lo + (hi - lo) / 2;
      const int c = cmpAt(static_cast<uint16_t>(mid));
      if (c == 0) return static_cast<uint16_t>(base + static_cast<uint32_t>(mid) * entryLen);
      if (c < 0) hi = mid - 1;
      else lo = mid + 1;
    }
    return 0;
  }

  for (uint16_t i = 0; i < count; ++i) {
    if (cmpAt(i) == 0) return static_cast<uint16_t>(base + static_cast<uint32_t>(i) * entryLen);
  }
  return 0;
}

void ZMachine::tokenizeText(const uint32_t textBuf, const uint32_t parseBuf, uint32_t dAddr, const bool flagUnknown) {
  if (parseBuf == 0) return;
  if (dAddr == 0) dAddr = dictAddr;

  const uint8_t maxTokens = readByte(parseBuf);
  if (maxTokens == 0) return;

  const uint8_t numSeps = readByte(dAddr);
  std::string seps;
  for (uint8_t i = 0; i < numSeps; ++i) seps.push_back(static_cast<char>(readByte(dAddr + 1u + i)));

  std::string text;
  uint32_t textStartOff = (ver <= 4) ? 1u : 2u;
  if (ver <= 4) {
    for (uint32_t i = 1; i < 256; ++i) {
      const uint8_t c = readByte(textBuf + i);
      if (c == 0) break;
      text.push_back(static_cast<char>(c));
    }
  } else {
    const uint8_t len = readByte(textBuf + 1);
    for (uint8_t i = 0; i < len; ++i) text.push_back(static_cast<char>(readByte(textBuf + 2u + i)));
  }

  uint8_t tokenCount = 0;
  size_t pos = 0;
  while (pos < text.size() && tokenCount < maxTokens) {
    while (pos < text.size() && text[pos] == ' ') pos++;
    if (pos >= text.size()) break;

    size_t start = pos;
    if (seps.find(text[pos]) != std::string::npos) {
      pos++;
    } else {
      while (pos < text.size() && text[pos] != ' ' && seps.find(text[pos]) == std::string::npos) pos++;
    }

    const std::string tok = text.substr(start, pos - start);
    const uint16_t hit = lookupDictWord(dAddr, tok);
    const uint32_t slot = parseBuf + 2u + static_cast<uint32_t>(tokenCount) * 4u;
    if (!flagUnknown || hit != 0) {
      writeWord(slot, hit);
      writeByte(slot + 2, static_cast<uint8_t>(tok.size()));
      writeByte(slot + 3, static_cast<uint8_t>(textStartOff + start));
    }
    tokenCount++;
  }
  writeByte(parseBuf + 1, tokenCount);
}

// ============================================================================
// Object Tree Helpers (v3 & v4/v5)
// ============================================================================
uint32_t ZMachine::objectEntryAddr(const uint16_t obj) const {
  if (obj == 0) return 0;
  if (ver <= 3) return static_cast<uint32_t>(objTableAddr) + 62u + static_cast<uint32_t>(obj - 1) * 9u;
  return static_cast<uint32_t>(objTableAddr) + 126u + static_cast<uint32_t>(obj - 1) * 14u;
}

uint16_t ZMachine::getObjParent(const uint16_t obj) {
  if (obj == 0) return 0;
  const uint32_t a = objectEntryAddr(obj);
  return (ver <= 3) ? readByte(a + 4) : readWord(a + 6);
}

uint16_t ZMachine::getObjSibling(const uint16_t obj) {
  if (obj == 0) return 0;
  const uint32_t a = objectEntryAddr(obj);
  return (ver <= 3) ? readByte(a + 5) : readWord(a + 8);
}

uint16_t ZMachine::getObjChild(const uint16_t obj) {
  if (obj == 0) return 0;
  const uint32_t a = objectEntryAddr(obj);
  return (ver <= 3) ? readByte(a + 6) : readWord(a + 10);
}

void ZMachine::setObjParent(const uint16_t obj, const uint16_t val) {
  if (obj == 0) return;
  const uint32_t a = objectEntryAddr(obj);
  if (ver <= 3) writeByte(a + 4, static_cast<uint8_t>(val));
  else writeWord(a + 6, val);
}

void ZMachine::setObjSibling(const uint16_t obj, const uint16_t val) {
  if (obj == 0) return;
  const uint32_t a = objectEntryAddr(obj);
  if (ver <= 3) writeByte(a + 5, static_cast<uint8_t>(val));
  else writeWord(a + 8, val);
}

void ZMachine::setObjChild(const uint16_t obj, const uint16_t val) {
  if (obj == 0) return;
  const uint32_t a = objectEntryAddr(obj);
  if (ver <= 3) writeByte(a + 6, static_cast<uint8_t>(val));
  else writeWord(a + 10, val);
}

bool ZMachine::testAttr(const uint16_t obj, const uint8_t attr) {
  if (obj == 0 || attr >= (ver <= 3 ? 32 : 48)) return false;
  const uint32_t a = objectEntryAddr(obj) + (attr / 8u);
  return (readByte(a) & (0x80u >> (attr % 8u))) != 0;
}

void ZMachine::setAttr(const uint16_t obj, const uint8_t attr, const bool on) {
  if (obj == 0 || attr >= (ver <= 3 ? 32 : 48)) return;
  const uint32_t a = objectEntryAddr(obj) + (attr / 8u);
  const uint8_t mask = static_cast<uint8_t>(0x80u >> (attr % 8u));
  const uint8_t cur = readByte(a);
  writeByte(a, on ? static_cast<uint8_t>(cur | mask) : static_cast<uint8_t>(cur & ~mask));
}

void ZMachine::removeObj(const uint16_t obj) {
  if (obj == 0) return;
  const uint16_t parent = getObjParent(obj);
  if (parent == 0) return;
  const uint16_t sib = getObjSibling(obj);
  const uint16_t first = getObjChild(parent);
  if (first == obj) {
    setObjChild(parent, sib);
  } else {
    uint16_t cur = first;
    int guard = 0;
    while (cur != 0 && guard++ < 512) {
      const uint16_t nxt = getObjSibling(cur);
      if (nxt == obj) {
        setObjSibling(cur, sib);
        break;
      }
      cur = nxt;
    }
  }
  setObjParent(obj, 0);
  setObjSibling(obj, 0);
}

void ZMachine::insertObj(const uint16_t obj, const uint16_t dest) {
  if (obj == 0 || dest == 0) return;
  removeObj(obj);
  const uint16_t oldChild = getObjChild(dest);
  setObjParent(obj, dest);
  setObjSibling(obj, oldChild);
  setObjChild(dest, obj);
}

uint32_t ZMachine::propTableAddr(const uint16_t obj) {
  if (obj == 0) return 0;
  const uint32_t a = objectEntryAddr(obj);
  return readWord(a + (ver <= 3 ? 7u : 12u));
}

uint32_t ZMachine::firstPropAddr(const uint16_t obj) {
  const uint32_t pt = propTableAddr(obj);
  if (pt == 0) return 0;
  const uint8_t nameWords = readByte(pt);
  return pt + 1u + static_cast<uint32_t>(nameWords) * 2u;
}

bool ZMachine::readPropHeader(const uint32_t addr, uint8_t& propNum, uint16_t& propLen, uint32_t& dataAddr) {
  const uint8_t b1 = readByte(addr);
  if (b1 == 0) return false;
  if (ver <= 3) {
    propNum = static_cast<uint8_t>(b1 & 0x1Fu);
    propLen = static_cast<uint16_t>((b1 >> 5) + 1u);
    dataAddr = addr + 1u;
    return true;
  }
  propNum = static_cast<uint8_t>(b1 & 0x3Fu);
  if (b1 & 0x80u) {
    const uint8_t b2 = readByte(addr + 1u);
    propLen = static_cast<uint16_t>(b2 & 0x3Fu);
    if (propLen == 0) propLen = 64;
    dataAddr = addr + 2u;
  } else {
    propLen = (b1 & 0x40u) ? 2u : 1u;
    dataAddr = addr + 1u;
  }
  return true;
}

uint16_t ZMachine::getPropValue(const uint16_t obj, const uint8_t targetProp) {
  uint32_t p = firstPropAddr(obj);
  uint8_t num = 0;
  uint16_t len = 0;
  uint32_t data = 0;
  while (p != 0 && readPropHeader(p, num, len, data)) {
    if (num == targetProp) {
      return (len == 1) ? readByte(data) : readWord(data);
    }
    if (num < targetProp) break;
    p = data + len;
  }
  // Fall back to property default table (1-indexed)
  if (targetProp == 0) return 0;
  return readWord(static_cast<uint32_t>(objTableAddr) + static_cast<uint32_t>(targetProp - 1) * 2u);
}

uint16_t ZMachine::getPropDataAddr(const uint16_t obj, const uint8_t targetProp) {
  uint32_t p = firstPropAddr(obj);
  uint8_t num = 0;
  uint16_t len = 0;
  uint32_t data = 0;
  while (p != 0 && readPropHeader(p, num, len, data)) {
    if (num == targetProp) return static_cast<uint16_t>(data);
    if (num < targetProp) break;
    p = data + len;
  }
  return 0;
}

uint8_t ZMachine::getNextProp(const uint16_t obj, const uint8_t targetProp) {
  uint32_t p = firstPropAddr(obj);
  uint8_t num = 0;
  uint16_t len = 0;
  uint32_t data = 0;
  if (targetProp == 0) {
    return readPropHeader(p, num, len, data) ? num : 0;
  }
  while (p != 0 && readPropHeader(p, num, len, data)) {
    p = data + len;
    if (num == targetProp) {
      return readPropHeader(p, num, len, data) ? num : 0;
    }
  }
  return 0;
}

void ZMachine::putPropValue(const uint16_t obj, const uint8_t targetProp, const uint16_t val) {
  uint32_t p = firstPropAddr(obj);
  uint8_t num = 0;
  uint16_t len = 0;
  uint32_t data = 0;
  while (p != 0 && readPropHeader(p, num, len, data)) {
    if (num == targetProp) {
      if (len == 1) writeByte(data, static_cast<uint8_t>(val & 0xFFu));
      else writeWord(data, val);
      return;
    }
    p = data + len;
  }
}

uint16_t ZMachine::getPropLenFromDataAddr(const uint32_t dataAddr) {
  if (dataAddr == 0) return 0;
  const uint8_t b = readByte(dataAddr - 1u);
  if (ver <= 3) return static_cast<uint16_t>((b >> 5) + 1u);
  if (b & 0x80u) {
    const uint16_t len = static_cast<uint16_t>(b & 0x3Fu);
    return len == 0 ? 64u : len;
  }
  return (b & 0x40u) ? 2u : 1u;
}

void ZMachine::printObjectName(const uint16_t obj, std::string& out) {
  const uint32_t pt = propTableAddr(obj);
  if (pt == 0 || pt >= storySize) return;
  const uint8_t wordCount = readByte(pt);
  if (wordCount == 0) return;
  decodeZString(pt + 1u, out, 0, MAX_DECODED_ZSTRING, wordCount);
}

StatusBar ZMachine::readStatusBar() {
  StatusBar sb;
  if (runState == RunState::Unloaded) return sb;
  const uint16_t roomObj = getVar(16);  // Global 0 = current location object
  if (roomObj != 0) printObjectName(roomObj, sb.location);
  sb.scoreOrHours = static_cast<int16_t>(getVar(17));
  sb.turnsOrMinutes = static_cast<int16_t>(getVar(18));
  sb.isTimeGame = (ver == 3) && ((readByte(0x01) & 0x02u) != 0);
  return sb;
}

// ============================================================================
// Instruction Execution
// ============================================================================
bool ZMachine::execInstruction() {
  if (pc >= storySize) {
    fail("PC past end of story");
    return false;
  }
  const uint8_t opByte = readByte(pc++);
  uint16_t ops[8] = {0};
  uint8_t opCount = 0;

  auto readTypedOps = [&](const uint8_t typeByte) {
    for (int shift = 6; shift >= 0; shift -= 2) {
      const uint8_t t = static_cast<uint8_t>((typeByte >> shift) & 0x03u);
      if (t == 3) break;
      if (t == 0) {
        ops[opCount++] = readWord(pc);
        pc += 2;
      } else if (t == 1) {
        ops[opCount++] = readByte(pc++);
      } else {
        ops[opCount++] = getVar(readByte(pc++));
      }
    }
  };

  enum class Form { TwoOp, OneOp, ZeroOp, VarOp, ExtOp };
  Form form = Form::TwoOp;
  uint8_t opcode = 0;

  if (opByte == 0xBE && ver >= 5) {
    form = Form::ExtOp;
    opcode = readByte(pc++);
    readTypedOps(readByte(pc++));
  } else if ((opByte & 0xC0u) == 0xC0u) {
    form = (opByte & 0x20u) ? Form::VarOp : Form::TwoOp;
    opcode = static_cast<uint8_t>(opByte & 0x1Fu);
    if (form == Form::VarOp && (opcode == 12 || opcode == 26)) {
      const uint8_t t1 = readByte(pc++);
      const uint8_t t2 = readByte(pc++);
      readTypedOps(t1);
      readTypedOps(t2);
    } else {
      readTypedOps(readByte(pc++));
    }
  } else if ((opByte & 0xC0u) == 0x80u) {
    const uint8_t t = static_cast<uint8_t>((opByte >> 4) & 0x03u);
    opcode = static_cast<uint8_t>(opByte & 0x0Fu);
    if (t == 3) {
      form = Form::ZeroOp;
    } else {
      form = Form::OneOp;
      if (t == 0) {
        ops[opCount++] = readWord(pc);
        pc += 2;
      } else if (t == 1) {
        ops[opCount++] = readByte(pc++);
      } else {
        ops[opCount++] = getVar(readByte(pc++));
      }
    }
  } else {
    form = Form::TwoOp;
    opcode = static_cast<uint8_t>(opByte & 0x1Fu);
    ops[opCount++] = (opByte & 0x40u) ? getVar(readByte(pc++)) : readByte(pc++);
    ops[opCount++] = (opByte & 0x20u) ? getVar(readByte(pc++)) : readByte(pc++);
  }

  auto store = [&](const uint16_t v) { setVar(readByte(pc++), v); };

  if (form == Form::TwoOp) {
    switch (opcode) {
      case 1: {  // je
        bool eq = false;
        for (uint8_t i = 1; i < opCount; ++i) {
          if (ops[0] == ops[i]) {
            eq = true;
            break;
          }
        }
        doBranch(eq);
        break;
      }
      case 2:  // jl
        doBranch(static_cast<int16_t>(ops[0]) < static_cast<int16_t>(ops[1]));
        break;
      case 3:  // jg
        doBranch(static_cast<int16_t>(ops[0]) > static_cast<int16_t>(ops[1]));
        break;
      case 4: {  // dec_chk
        const int16_t v = static_cast<int16_t>(getVar(static_cast<uint8_t>(ops[0]), true)) - 1;
        setVar(static_cast<uint8_t>(ops[0]), static_cast<uint16_t>(v), true);
        doBranch(v < static_cast<int16_t>(ops[1]));
        break;
      }
      case 5: {  // inc_chk
        const int16_t v = static_cast<int16_t>(getVar(static_cast<uint8_t>(ops[0]), true)) + 1;
        setVar(static_cast<uint8_t>(ops[0]), static_cast<uint16_t>(v), true);
        doBranch(v > static_cast<int16_t>(ops[1]));
        break;
      }
      case 6:  // jin
        doBranch(getObjParent(ops[0]) == ops[1]);
        break;
      case 7:  // test
        doBranch((ops[0] & ops[1]) == ops[1]);
        break;
      case 8:  // or
        store(static_cast<uint16_t>(ops[0] | ops[1]));
        break;
      case 9:  // and
        store(static_cast<uint16_t>(ops[0] & ops[1]));
        break;
      case 10:  // test_attr
        doBranch(testAttr(ops[0], static_cast<uint8_t>(ops[1])));
        break;
      case 11:  // set_attr
        setAttr(ops[0], static_cast<uint8_t>(ops[1]), true);
        break;
      case 12:  // clear_attr
        setAttr(ops[0], static_cast<uint8_t>(ops[1]), false);
        break;
      case 13:  // store
        setVar(static_cast<uint8_t>(ops[0]), ops[1], true);
        break;
      case 14:  // insert_obj
        insertObj(ops[0], ops[1]);
        break;
      case 15:  // loadw
        store(readWord(static_cast<uint16_t>(ops[0] + ops[1] * 2u)));
        break;
      case 16:  // loadb
        store(readByte(static_cast<uint16_t>(ops[0] + ops[1])));
        break;
      case 17:  // get_prop
        store(getPropValue(ops[0], static_cast<uint8_t>(ops[1])));
        break;
      case 18:  // get_prop_addr
        store(getPropDataAddr(ops[0], static_cast<uint8_t>(ops[1])));
        break;
      case 19:  // get_next_prop
        store(getNextProp(ops[0], static_cast<uint8_t>(ops[1])));
        break;
      case 20:  // add
        store(static_cast<uint16_t>(static_cast<int16_t>(ops[0]) + static_cast<int16_t>(ops[1])));
        break;
      case 21:  // sub
        store(static_cast<uint16_t>(static_cast<int16_t>(ops[0]) - static_cast<int16_t>(ops[1])));
        break;
      case 22:  // mul
        store(static_cast<uint16_t>(static_cast<int16_t>(ops[0]) * static_cast<int16_t>(ops[1])));
        break;
      case 23: {  // div
        const int16_t b = static_cast<int16_t>(ops[1]);
        if (b == 0) {
          fail("Z-Machine division by zero");
          return false;
        }
        store(static_cast<uint16_t>(static_cast<int16_t>(ops[0]) / b));
        break;
      }
      case 24: {  // mod
        const int16_t b = static_cast<int16_t>(ops[1]);
        if (b == 0) {
          fail("Z-Machine modulo by zero");
          return false;
        }
        store(static_cast<uint16_t>(static_cast<int16_t>(ops[0]) % b));
        break;
      }
      case 25: {  // call_2s
        const uint8_t sv = readByte(pc++);
        doCall(ops[0], ops + 1, 1, sv);
        break;
      }
      case 26:  // call_2n
        doCall(ops[0], ops + 1, 1, -1);
        break;
      case 27:  // set_colour (monochrome e-ink no-op)
        break;
      case 28: {  // throw
        if (ops[1] < MAX_FRAMES && ops[1] <= fp) {
          fp = static_cast<uint8_t>(ops[1]);
          doReturn(ops[0]);
        }
        break;
      }
      default:
        fail("Unsupported 2OP opcode " + std::to_string(opcode));
        return false;
    }
    return true;
  }

  if (form == Form::OneOp) {
    switch (opcode) {
      case 0:  // jz
        doBranch(ops[0] == 0);
        break;
      case 1: {  // get_sibling
        const uint16_t s = getObjSibling(ops[0]);
        store(s);
        doBranch(s != 0);
        break;
      }
      case 2: {  // get_child
        const uint16_t c = getObjChild(ops[0]);
        store(c);
        doBranch(c != 0);
        break;
      }
      case 3:  // get_parent
        store(getObjParent(ops[0]));
        break;
      case 4:  // get_prop_len
        store(getPropLenFromDataAddr(ops[0]));
        break;
      case 5: {  // inc
        const int16_t v = static_cast<int16_t>(getVar(static_cast<uint8_t>(ops[0]), true)) + 1;
        setVar(static_cast<uint8_t>(ops[0]), static_cast<uint16_t>(v), true);
        break;
      }
      case 6: {  // dec
        const int16_t v = static_cast<int16_t>(getVar(static_cast<uint8_t>(ops[0]), true)) - 1;
        setVar(static_cast<uint8_t>(ops[0]), static_cast<uint16_t>(v), true);
        break;
      }
      case 7: {  // print_addr
        std::string s;
        decodeZString(ops[0], s);
        emitString(s);
        break;
      }
      case 8: {  // call_1s
        const uint8_t sv = readByte(pc++);
        doCall(ops[0], nullptr, 0, sv);
        break;
      }
      case 9:  // remove_obj
        removeObj(ops[0]);
        break;
      case 10: {  // print_obj
        std::string s;
        printObjectName(ops[0], s);
        emitString(s);
        break;
      }
      case 11:  // ret
        doReturn(ops[0]);
        break;
      case 12:  // jump
        pc = static_cast<uint32_t>(static_cast<int32_t>(pc) + static_cast<int16_t>(ops[0]) - 2);
        break;
      case 13: {  // print_paddr
        std::string s;
        decodeZString(unpackStringAddr(ops[0]), s);
        emitString(s);
        break;
      }
      case 14:  // load
        store(getVar(static_cast<uint8_t>(ops[0]), true));
        break;
      case 15:  // not (v1-4) or call_1n (v5+)
        if (ver <= 4) store(static_cast<uint16_t>(~ops[0]));
        else doCall(ops[0], nullptr, 0, -1);
        break;
      default:
        fail("Unsupported 1OP opcode " + std::to_string(opcode));
        return false;
    }
    return true;
  }

  if (form == Form::ZeroOp) {
    switch (opcode) {
      case 0:  // rtrue
        doReturn(1);
        break;
      case 1:  // rfalse
        doReturn(0);
        break;
      case 2: {  // print
        std::string s;
        pc = decodeZString(pc, s);
        emitString(s);
        break;
      }
      case 3: {  // print_ret
        std::string s;
        pc = decodeZString(pc, s);
        emitString(s);
        emitChar(13);
        doReturn(1);
        break;
      }
      case 4:  // nop
        break;
      case 5: {  // save (v3 branch, v4 store)
        const bool ok = !defaultSavePath.empty() && saveSnapshot(defaultSavePath);
        if (ver <= 3) doBranch(ok);
        else store(ok ? 1 : 0);
        break;
      }
      case 6: {  // restore (v3 branch, v4 store)
        const bool ok = !defaultSavePath.empty() && restoreSnapshot(defaultSavePath);
        if (!ok) {
          if (ver <= 3) doBranch(false);
          else store(0);
        } else {
          // On successful restore, execution resumes right at the saved save's branch/store
          if (ver <= 3) doBranch(true);
          else store(2);
        }
        break;
      }
      case 7:  // restart
        initHeader();
        break;
      case 8:  // ret_popped
        doReturn(popStack());
        break;
      case 9:  // pop (v1-4) or catch (v5+)
        if (ver <= 4) popStack();
        else store(fp);
        break;
      case 10:  // quit
        runState = RunState::Halted;
        break;
      case 11:  // new_line
        emitChar(13);
        break;
      case 12:  // show_status (handled continuously by UI)
        break;
      case 13:  // verify
        doBranch(true);
        break;
      case 15:  // piracy
        doBranch(true);
        break;
      default:
        fail("Unsupported 0OP opcode " + std::to_string(opcode));
        return false;
    }
    return true;
  }

  if (form == Form::VarOp) {
    switch (opcode) {
      case 0:
      case 12: {  // call / call_vs / call_vs2
        const uint8_t sv = readByte(pc++);
        doCall(ops[0], ops + 1, opCount > 0 ? static_cast<uint8_t>(opCount - 1) : 0, sv);
        break;
      }
      case 1:  // storew
        writeWord(static_cast<uint16_t>(ops[0] + ops[1] * 2u), ops[2]);
        break;
      case 2:  // storeb
        writeByte(static_cast<uint16_t>(ops[0] + ops[1]), static_cast<uint8_t>(ops[2] & 0xFFu));
        break;
      case 3:  // put_prop
        putPropValue(ops[0], static_cast<uint8_t>(ops[1]), ops[2]);
        break;
      case 4: {  // sread (v3) / aread (v5)
        pendingTextBuf = ops[0];
        pendingParseBuf = (opCount >= 2) ? ops[1] : 0;
        pendingStoreVar = (ver >= 5) ? static_cast<int16_t>(readByte(pc++)) : -1;
        runState = RunState::WaitingLine;
        return false;
      }
      case 5:  // print_char
        emitChar(static_cast<uint8_t>(ops[0] & 0xFFu));
        break;
      case 6: {  // print_num
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(static_cast<int16_t>(ops[0])));
        emitString(buf);
        break;
      }
      case 7: {  // random
        const int16_t range = static_cast<int16_t>(ops[0]);
        if (range <= 0) {
          rngState = (range == 0) ? 0x9E3779B9u : static_cast<uint32_t>(-range);
          store(0);
        } else {
          rngState = rngState * 1664525u + 1013904223u;
          store(static_cast<uint16_t>(((rngState >> 16) % static_cast<uint32_t>(range)) + 1u));
        }
        break;
      }
      case 8:  // push
        pushStack(ops[0]);
        break;
      case 9: {  // pull
        const uint16_t v = popStack();
        setVar(static_cast<uint8_t>(ops[0]), v, true);
        break;
      }
      case 10:  // split_window
      case 13:  // erase_window
      case 14:  // erase_line
      case 15:  // set_cursor
      case 17:  // set_text_style
      case 18:  // buffer_mode
      case 20:  // input_stream
      case 21:  // sound_effect
        break;
      case 11:  // set_window
        activeWindow = static_cast<uint8_t>(ops[0]);
        break;
      case 16:  // get_cursor
        writeWord(ops[0], 1);
        writeWord(ops[0] + 2u, 1);
        break;
      case 19: {  // output_stream
        const int16_t stream = static_cast<int16_t>(ops[0]);
        if (stream == 3 && opCount >= 2) {
          memStreamActive = true;
          memStreamAddr = ops[1];
          writeWord(memStreamAddr, 0);
        } else if (stream == -3) {
          memStreamActive = false;
        }
        break;
      }
      case 22: {  // read_char
        pendingStoreVar = static_cast<int16_t>(readByte(pc++));
        runState = RunState::WaitingChar;
        return false;
      }
      case 23: {  // scan_table
        const uint16_t x = ops[0];
        const uint16_t table = ops[1];
        const uint16_t len = ops[2];
        const uint8_t formByte = (opCount >= 4) ? static_cast<uint8_t>(ops[3]) : 0x82u;
        const bool isWord = (formByte & 0x80u) != 0;
        const uint8_t stride = static_cast<uint8_t>(formByte & 0x7Fu);
        uint16_t found = 0;
        for (uint16_t i = 0; i < len; ++i) {
          if ((i & 7u) == 0) ++stepWork;
          const uint16_t addr = static_cast<uint16_t>(table + i * stride);
          const uint16_t val = isWord ? readWord(addr) : readByte(addr);
          if (val == x) {
            found = addr;
            break;
          }
        }
        store(found);
        doBranch(found != 0);
        break;
      }
      case 24:  // not (v5)
        store(static_cast<uint16_t>(~ops[0]));
        break;
      case 25:
      case 26:  // call_vn / call_vn2
        doCall(ops[0], ops + 1, opCount > 0 ? static_cast<uint8_t>(opCount - 1) : 0, -1);
        break;
      case 27:  // tokenise
        tokenizeText(ops[0], ops[1], opCount >= 3 ? ops[2] : 0, opCount >= 4 && ops[3] != 0);
        break;
      case 28: {  // encode_text
        const uint16_t len = std::min<uint16_t>(ops[1], 256u);
        std::string w;
        w.reserve(len);
        for (uint16_t i = 0; i < len; ++i) w.push_back(static_cast<char>(readByte(ops[0] + ops[2] + i)));
        uint8_t enc[6] = {0};
        encodeDictWord(w, enc);
        for (int i = 0; i < 6; ++i) writeByte(ops[3] + i, enc[i]);
        break;
      }
      case 29: {  // copy_table
        const uint16_t first = ops[0];
        const uint16_t second = ops[1];
        const int16_t sz = static_cast<int16_t>(ops[2]);
        const uint16_t absSz = static_cast<uint16_t>(sz < 0 ? -sz : sz);
        stepWork += absSz / 8u;
        if (second == 0) {
          for (uint16_t i = 0; i < absSz; ++i) writeByte(first + i, 0);
        } else if (sz > 0 && second > first) {
          for (int i = sz - 1; i >= 0; --i) writeByte(second + i, readByte(first + i));
        } else {
          for (uint16_t i = 0; i < absSz; ++i) writeByte(second + i, readByte(first + i));
        }
        break;
      }
      case 30: {  // print_table
        const uint16_t addr = ops[0];
        const uint16_t w = ops[1];
        const uint16_t h = (opCount >= 3) ? ops[2] : 1;
        const uint16_t skip = (opCount >= 4) ? ops[3] : 0;
        uint32_t cur = addr;
        size_t emitted = 0;
        const size_t maxReadable = std::max(storySize, dynRamSize);
        for (uint16_t r = 0; r < h && emitted < MAX_PRINT_TABLE_CHARS && cur < maxReadable; ++r) {
          for (uint16_t c = 0; c < w && emitted < MAX_PRINT_TABLE_CHARS && cur < maxReadable; ++c) {
            emitChar(readByte(cur++));
            ++emitted;
          }
          if (r + 1 < h && emitted < MAX_PRINT_TABLE_CHARS) emitChar(13);
          cur += skip;
        }
        stepWork += static_cast<uint32_t>(emitted / 4u + 1u);
        break;
      }
      case 31:  // check_arg_count
        doBranch(ops[0] <= frames[fp].numArgs);
        break;
      default:
        fail("Unsupported VAR opcode " + std::to_string(opcode));
        return false;
    }
    return true;
  }

  // EXT opcodes (v5)
  switch (opcode) {
    case 0: {  // save (v5)
      const bool ok = !defaultSavePath.empty() && saveSnapshot(defaultSavePath);
      store(ok ? 1 : 0);
      break;
    }
    case 1: {  // restore (v5)
      const bool ok = !defaultSavePath.empty() && restoreSnapshot(defaultSavePath);
      store(ok ? 2 : 0);
      break;
    }
    case 2: {  // log_shift
      const int16_t p = static_cast<int16_t>(ops[1]);
      store(p >= 0 ? static_cast<uint16_t>(ops[0] << p) : static_cast<uint16_t>(ops[0] >> (-p)));
      break;
    }
    case 3: {  // art_shift
      const int16_t p = static_cast<int16_t>(ops[1]);
      const int16_t v = static_cast<int16_t>(ops[0]);
      store(p >= 0 ? static_cast<uint16_t>(v << p) : static_cast<uint16_t>(v >> (-p)));
      break;
    }
    case 4:  // set_font
      store(1);
      break;
    case 9:   // save_undo
      store(static_cast<uint16_t>(-1));
      break;
    case 10:  // restore_undo
      store(0);
      break;
    case 11:  // print_unicode
      if (ops[0] < 128) emitChar(static_cast<uint8_t>(ops[0]));
      break;
    case 12:  // check_unicode
      store(ops[0] < 128 ? 3 : 0);
      break;
    default:
      fail("Unsupported EXT opcode " + std::to_string(opcode));
      return false;
  }
  return true;
}

RunState ZMachine::stepUntilInput(const uint32_t maxSteps) {
  stepWork = 0;
  if (runState != RunState::Running) return runState;
  while (stepWork < maxSteps && runState == RunState::Running) {
    ++stepWork;
    if (!execInstruction()) break;
  }
  return runState;
}

bool ZMachine::submitLine(const std::string& command) {
  if (runState != RunState::WaitingLine) return false;
  const uint8_t maxLen = readByte(pendingTextBuf);
  std::string lower;
  lower.reserve(std::min<size_t>(command.size(), maxLen));
  for (const char c : command) {
    if (lower.size() >= maxLen) break;
    lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }

  if (ver <= 4) {
    for (size_t i = 0; i < lower.size(); ++i) writeByte(pendingTextBuf + 1u + i, static_cast<uint8_t>(lower[i]));
    writeByte(pendingTextBuf + 1u + lower.size(), 0);
  } else {
    writeByte(pendingTextBuf + 1u, static_cast<uint8_t>(lower.size()));
    for (size_t i = 0; i < lower.size(); ++i) writeByte(pendingTextBuf + 2u + i, static_cast<uint8_t>(lower[i]));
  }

  if (pendingParseBuf != 0) {
    tokenizeText(pendingTextBuf, pendingParseBuf, dictAddr, false);
  }
  if (ver >= 5 && pendingStoreVar >= 0) {
    setVar(static_cast<uint8_t>(pendingStoreVar), 13);
  }
  runState = RunState::Running;
  return true;
}

bool ZMachine::submitChar(const uint8_t zsciiChar) {
  if (runState != RunState::WaitingChar) return false;
  if (pendingStoreVar >= 0) setVar(static_cast<uint8_t>(pendingStoreVar), zsciiChar);
  runState = RunState::Running;
  return true;
}

bool ZMachine::saveSnapshot(const std::string& pathArg) const {
  const std::string& path = pathArg.empty() ? defaultSavePath : pathArg;
  if (path.empty() || !dynRam || dynRamSize == 0) return false;
  Storage.ensureDirectoryExists("/.crossink");
  const size_t slash = path.find_last_of('/');
  if (slash != std::string::npos && slash > 0) {
    Storage.ensureDirectoryExists(path.substr(0, slash).c_str());
  }

  const std::string tmpPath = path + ".tmp";
  HalFile f;
  if (!Storage.openFileForWrite("ZVM", tmpPath, f)) return false;

  auto writeVal = [&](const auto& v) -> bool {
    return f.write(reinterpret_cast<const uint8_t*>(&v), sizeof(v)) == sizeof(v);
  };
  const uint32_t magic = SNAP_MAGIC;
  const uint32_t dynSz = static_cast<uint32_t>(dynRamSize);
  bool ok = writeVal(magic) && writeVal(ver) && writeVal(pc) && writeVal(sp) && writeVal(fp) && writeVal(dynSz);
  if (ok) ok = f.write(dynRam.get(), dynRamSize) == dynRamSize;
  if (ok && sp > 0) {
    ok = f.write(reinterpret_cast<const uint8_t*>(evalStack), sp * sizeof(uint16_t)) == sp * sizeof(uint16_t);
  }
  if (ok) {
    const size_t frameBytes = static_cast<size_t>(fp + 1) * sizeof(CallFrame);
    ok = f.write(reinterpret_cast<const uint8_t*>(frames), frameBytes) == frameBytes;
  }
  f.flush();
  const bool closed = f.close();
  if (!ok || !closed || !Storage.replaceFile(tmpPath.c_str(), path.c_str())) {
    Storage.remove(tmpPath.c_str());
    return false;
  }
  return true;
}

bool ZMachine::restoreSnapshot(const std::string& pathArg) {
  const std::string& path = pathArg.empty() ? defaultSavePath : pathArg;
  if (path.empty() || !dynRam || dynRamSize == 0) return false;
  const std::string bakPath = path + ".bak";
  if (!Storage.exists(path.c_str()) && Storage.exists(bakPath.c_str())) {
    Storage.rename(bakPath.c_str(), path.c_str());
  }
  HalFile f;
  if (!Storage.openFileForRead("ZVM", path, f)) return false;

  auto readVal = [&](auto& v) -> bool {
    return f.read(reinterpret_cast<uint8_t*>(&v), sizeof(v)) == static_cast<int>(sizeof(v));
  };
  uint32_t magic = 0, newPc = 0, dynSz = 0;
  uint8_t snapVer = 0, newFp = 0;
  uint16_t newSp = 0;
  if (!readVal(magic) || magic != SNAP_MAGIC || !readVal(snapVer) || snapVer != ver || !readVal(newPc) ||
      !readVal(newSp) || !readVal(newFp) || !readVal(dynSz) || dynSz != dynRamSize || newSp > MAX_STACK ||
      newFp >= MAX_FRAMES || newPc >= storySize) {
    f.close();
    return false;
  }

  auto tmpRam = makeUniqueNoThrow<uint8_t[]>(dynSz);
  if (!tmpRam) {
    LOG_ERR("ZVM", "Out of memory restoring snapshot (%u B)", static_cast<unsigned>(dynSz));
    f.close();
    return false;
  }
  if (f.read(tmpRam.get(), dynSz) != static_cast<int>(dynSz)) {
    f.close();
    return false;
  }
  uint16_t tmpStack[MAX_STACK] = {0};
  if (newSp > 0 && f.read(reinterpret_cast<uint8_t*>(tmpStack), newSp * sizeof(uint16_t)) !=
                       static_cast<int>(newSp * sizeof(uint16_t))) {
    f.close();
    return false;
  }
  CallFrame tmpFrames[MAX_FRAMES];
  const size_t frameBytes = static_cast<size_t>(newFp + 1) * sizeof(CallFrame);
  if (f.read(reinterpret_cast<uint8_t*>(tmpFrames), frameBytes) != static_cast<int>(frameBytes)) {
    f.close();
    return false;
  }
  f.close();

  // Validate restored call frames so a tampered/corrupted save cannot cause
  // out-of-bounds stack or PC jumps.
  for (uint8_t i = 0; i <= newFp; ++i) {
    if (tmpFrames[i].stackBase > newSp || tmpFrames[i].numLocals > 15 || tmpFrames[i].returnPc >= storySize ||
        tmpFrames[i].storeVar < -1 || tmpFrames[i].storeVar > 255) {
      return false;
    }
    if (i > 0 && tmpFrames[i].stackBase < tmpFrames[i - 1].stackBase) {
      return false;
    }
  }

  dynRam = std::move(tmpRam);
  pc = newPc;
  sp = newSp;
  fp = newFp;
  std::memcpy(evalStack, tmpStack, newSp * sizeof(uint16_t));
  std::memcpy(frames, tmpFrames, frameBytes);
  return true;
}

}  // namespace zmachine
