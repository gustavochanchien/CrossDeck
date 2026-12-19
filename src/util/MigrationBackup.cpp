#include "MigrationBackup.h"

#include <HalStorage.h>
#include <Logging.h>

#include <cstring>
#include <string>

namespace migrationBackup {
namespace {

struct BackupEntry {
  const char* srcPath;
  const char* dstName;
};

// Shared non-credential metadata files that CrossDeck may upgrade or append to.
// Credential stores (wifi.json, koreader.json, opds.json, opds_tokens.json,
// lcp_passphrases.json) are intentionally not duplicated outside /.crosspoint/.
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
  if (!Storage.exists("/.crosspoint/settings.json")) {
    return false;
  }
  String raw = Storage.readFile("/.crosspoint/settings.json");
  if (raw.isEmpty() || raw.length() > kMaxSettingsProbeBytes) {
    return false;
  }
  return raw.indexOf("\"crossdeckNavVersion\"") >= 0;
}

bool copyFileAtomicallyIfAbsent(const char* srcPath, const char* dstPath) {
  if (!Storage.exists(srcPath)) {
    return false;
  }
  // Never clobber a previously captured pre-migration snapshot.
  if (Storage.exists(dstPath)) {
    return true;
  }

  HalFile in;
  if (!Storage.openFileForRead("MIGRATE", srcPath, in)) {
    return false;
  }

  const std::string tmpPath = std::string(dstPath) + ".tmp";
  HalFile out;
  if (!Storage.openFileForWrite("MIGRATE", tmpPath, out)) {
    in.close();
    return false;
  }

  // Keep stack frame <= 256 B per ESP32-C3 stack discipline.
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

  if (!ok || !closed || !Storage.replaceFile(tmpPath.c_str(), dstPath)) {
    Storage.remove(tmpPath.c_str());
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
  if (!probe.hasExistingCrossPointMetadata) {
    return probe;
  }

  probe.hasCrossDeckMarker = settingsJsonHasCrossDeckMarker();

  // Already snapshotted or already migrated by CrossDeck: fast no-op.
  if (probe.hasCrossDeckMarker || Storage.exists(kDoneMarker)) {
    return probe;
  }

  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(kBackupDir);

  std::string manifest = "{\"schema\":1,\"source\":\"pre_crossdeck\",\"files\":[";
  bool first = true;
  bool allSucceeded = true;

  for (const auto& entry : kSharedMetadataFiles) {
    if (!Storage.exists(entry.srcPath)) {
      continue;
    }
    const std::string dstPath = std::string(kBackupDir) + "/" + entry.dstName;
    if (copyFileAtomicallyIfAbsent(entry.srcPath, dstPath.c_str())) {
      probe.filesBackedUp++;
      if (!first) manifest += ",";
      manifest += "\"";
      manifest += entry.dstName;
      manifest += "\"";
      first = false;
    } else {
      allSucceeded = false;
      LOG_ERR("MIGRATE", "Failed to snapshot %s", entry.srcPath);
    }
  }
  manifest += "]}\n";

  if (probe.filesBackedUp > 0) {
    Storage.writeFile(kManifestPath, String(manifest.c_str()));
    if (allSucceeded) {
      Storage.writeFile(kDoneMarker, String("1"));
    }
    probe.backupCreated = true;
    LOG_INF("MIGRATE", "Backed up %u pre-migration file(s) to %s", static_cast<unsigned>(probe.filesBackedUp),
            kBackupDir);
  }

  return probe;
}

}  // namespace migrationBackup
