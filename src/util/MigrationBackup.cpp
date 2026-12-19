#include "MigrationBackup.h"

#include <HalStorage.h>
#include <Logging.h>

#include <cstdio>
#include <cstring>

namespace migrationBackup {
namespace {

struct BackupEntry {
  const char* srcPath;
  const char* dstName;
};

constexpr BackupEntry kSharedMetadataFiles[] = {
    {"/.crosspoint/settings.json", "settings.json"},
    {"/.crosspoint/settings.bin", "settings.bin"},
    {"/.crosspoint/state.json", "state.json"},
    {"/.crosspoint/recent.json", "recent.json"},
    {"/.crosspoint/favorites.json", "favorites.json"},
    {"/.crosspoint/reading_sessions.jsonl", "reading_sessions.jsonl"},
};

constexpr size_t kMaxSettingsProbeBytes = 16 * 1024;

bool settingsJsonHasCrossDeckMarker() {
  if (!Storage.exists("/.crosspoint/settings.json")) return false;
  String raw = Storage.readFile("/.crosspoint/settings.json");
  return !raw.isEmpty() && raw.length() <= kMaxSettingsProbeBytes && raw.indexOf("\"crossdeckNavVersion\"") >= 0;
}

bool copyFileAtomicallyIfAbsent(const char* srcPath, const char* dstPath) {
  if (!Storage.exists(srcPath)) return false;
  if (Storage.exists(dstPath)) return true;

  HalFile in;
  if (!Storage.openFileForRead("MIGRATE", srcPath, in)) return false;

  char tmpPath[96];
  std::snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", dstPath);
  HalFile out;
  if (!Storage.openFileForWrite("MIGRATE", tmpPath, out)) {
    in.close();
    return false;
  }

  uint8_t buf[256];
  bool ok = true;
  int n = 0;
  while ((n = in.read(buf, sizeof(buf))) > 0) {
    if (out.write(buf, static_cast<size_t>(n)) != static_cast<size_t>(n)) {
      ok = false;
      break;
    }
  }
  const bool closed = out.close();
  in.close();

  if (!ok || !closed || !Storage.replaceFile(tmpPath, dstPath)) {
    Storage.remove(tmpPath);
    return false;
  }
  return true;
}

}  // namespace

MigrationProbe ensurePreMigrationBackup() {
  MigrationProbe probe;
  probe.hasExistingSettingsJson = Storage.exists("/.crosspoint/settings.json");
  for (const auto& entry : kSharedMetadataFiles) {
    if (Storage.exists(entry.srcPath)) {
      probe.hasExistingCrossPointMetadata = true;
      break;
    }
  }
  if (!probe.hasExistingCrossPointMetadata) return probe;

  probe.hasCrossDeckMarker = settingsJsonHasCrossDeckMarker();
  if (probe.hasCrossDeckMarker || Storage.exists(kDoneMarker)) return probe;

  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(kBackupDir);

  char manifest[240];
  size_t mpos = static_cast<size_t>(
      std::snprintf(manifest, sizeof(manifest), "{\"schema\":1,\"source\":\"pre_crossdeck\",\"files\":["));
  bool first = true;
  bool allSucceeded = true;

  for (const auto& entry : kSharedMetadataFiles) {
    if (!Storage.exists(entry.srcPath)) continue;
    char dstPath[96];
    std::snprintf(dstPath, sizeof(dstPath), "%s/%s", kBackupDir, entry.dstName);
    if (copyFileAtomicallyIfAbsent(entry.srcPath, dstPath)) {
      probe.filesBackedUp++;
      if (mpos < sizeof(manifest) - 8) {
        mpos += static_cast<size_t>(
            std::snprintf(manifest + mpos, sizeof(manifest) - mpos, "%s\"%s\"", first ? "" : ",", entry.dstName));
      }
      first = false;
    } else {
      allSucceeded = false;
      LOG_ERR("MIGRATE", "Failed snapshot %s", entry.srcPath);
    }
  }
  if (mpos < sizeof(manifest) - 4) {
    std::snprintf(manifest + mpos, sizeof(manifest) - mpos, "]}\n");
  }

  if (probe.filesBackedUp > 0) {
    Storage.writeFile(kManifestPath, String(manifest));
    if (allSucceeded) Storage.writeFile(kDoneMarker, String("1"));
    probe.backupCreated = true;
    LOG_INF("MIGRATE", "Backed up %u file(s)", static_cast<unsigned>(probe.filesBackedUp));
  }

  return probe;
}

}  // namespace migrationBackup
