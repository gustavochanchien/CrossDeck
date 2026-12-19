#include "SdSelfHeal.h"

#include <HalStorage.h>
#include <Logging.h>

#include <cstdio>
#include <cstring>

namespace sdselfheal {
namespace {

bool repairDirIfRegularFile(const char* dirPath) {
  if (!Storage.exists(dirPath)) {
    Storage.mkdir(dirPath);
    return false;
  }

  HalFile entry = Storage.open(dirPath);
  if (!entry) {
    return false;
  }
  const bool isDir = entry.isDirectory();
  entry.close();
  if (isDir) {
    return false;
  }

  char corruptPath[32];
  std::snprintf(corruptPath, sizeof(corruptPath), "%s.corrupt", dirPath);
  Storage.remove(corruptPath);
  if (!Storage.rename(dirPath, corruptPath)) {
    LOG_ERR("SDHEAL", "Rename failed: %s", dirPath);
    return false;
  }
  const bool made = Storage.mkdir(dirPath);
  LOG_INF("SDHEAL", "Repaired %s -> %s", dirPath, corruptPath);
  return made;
}

bool probeReadWrite() {
  constexpr char kProbePath[] = "/.crosspoint/.rw_probe";
  constexpr uint8_t kMagic[4] = {'C', 'D', 'R', 'W'};

  HalFile wf;
  if (!Storage.openFileForWrite("SDHEAL", kProbePath, wf)) {
    return false;
  }
  const bool wroteOk = (wf.write(kMagic, sizeof(kMagic)) == sizeof(kMagic));
  const bool closed = wf.close();
  if (!wroteOk || !closed) {
    Storage.remove(kProbePath);
    return false;
  }

  uint8_t readBack[4] = {};
  bool verified = false;
  HalFile rf;
  if (Storage.openFileForRead("SDHEAL", kProbePath, rf)) {
    verified = (rf.read(readBack, sizeof(readBack)) == static_cast<int>(sizeof(readBack))) &&
               (std::memcmp(readBack, kMagic, sizeof(kMagic)) == 0);
    rf.close();
  }
  Storage.remove(kProbePath);
  return verified;
}

bool endsWith4(const char* str, const size_t len, const char* suffix4) {
  return len > 4 && std::memcmp(str + len - 4, suffix4, 4) == 0;
}

void sweepOrphansInDir(const char* dirPath, SelfHealReport& report) {
  // Perform bounded passes (max 8 actions per dir) closing the directory handle
  // before mutating FAT32 entries so iteration never sees mutated slots.
  for (int pass = 0; pass < 8; ++pass) {
    HalFile dir = Storage.open(dirPath);
    if (!dir || !dir.isDirectory()) {
      if (dir) dir.close();
      return;
    }

    char targetName[64] = {};
    bool isTmp = false;
    bool isBak = false;
    char name[64];

    for (auto f = dir.openNextFile(); f; f = dir.openNextFile()) {
      name[0] = '\0';
      const bool isDir = f.isDirectory();
      f.getName(name, sizeof(name));
      f.close();
      if (isDir || name[0] == '\0') continue;

      const size_t len = std::strlen(name);
      if (endsWith4(name, len, ".tmp")) {
        std::memcpy(targetName, name, len + 1);
        isTmp = true;
        break;
      }
      if (endsWith4(name, len, ".bak")) {
        char livePath[96];
        std::snprintf(livePath, sizeof(livePath), "%s/%.*s", dirPath, static_cast<int>(len - 4), name);
        if (!Storage.exists(livePath)) {
          std::memcpy(targetName, name, len + 1);
          isBak = true;
          break;
        }
      }
    }
    dir.close();

    if (!isTmp && !isBak) {
      return;
    }

    char fullPath[96];
    std::snprintf(fullPath, sizeof(fullPath), "%s/%s", dirPath, targetName);
    if (isTmp) {
      if (!Storage.remove(fullPath)) return;
      if (report.orphanedTmpRemoved < 255) report.orphanedTmpRemoved++;
    } else {
      const size_t fullLen = std::strlen(fullPath);
      char livePath[96];
      std::snprintf(livePath, sizeof(livePath), "%.*s", static_cast<int>(fullLen - 4), fullPath);
      if (!Storage.rename(fullPath, livePath)) return;
      if (report.orphanedBakRecovered < 255) report.orphanedBakRecovered++;
    }
  }
}

}  // namespace

SelfHealReport runBootSelfHeal() {
  SelfHealReport report;
  report.repairedCrossPoint = repairDirIfRegularFile("/.crosspoint");
  report.repairedCrossInk = repairDirIfRegularFile("/.crossink");

  if (!probeReadWrite()) {
    report.readOnlyOrWriteFailed = true;
    LOG_ERR("SDHEAL", "SD write probe failed");
    return report;
  }

  sweepOrphansInDir("/.crosspoint", report);
  sweepOrphansInDir("/.crossink", report);
  return report;
}

}  // namespace sdselfheal
