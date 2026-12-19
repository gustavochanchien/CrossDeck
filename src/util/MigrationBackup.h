#pragma once

#include <cstdint>

namespace migrationBackup {

inline constexpr char kBackupDir[] = "/.crossink/pre_migration_backup";
inline constexpr char kDoneMarker[] = "/.crossink/pre_migration_backup/.done";
inline constexpr char kManifestPath[] = "/.crossink/pre_migration_backup/manifest.json";

struct MigrationProbe {
  bool hasExistingCrossPointMetadata = false;
  bool hasExistingSettingsJson = false;
  bool hasCrossDeckMarker = false;
  bool backupCreated = false;
  uint8_t filesBackedUp = 0;
};

// Detects pre-existing CrossPoint / CrossInk / Licorice metadata under
// /.crosspoint/ before CrossDeck loads or upgrades shared files.
//
// When pre-existing metadata is found on a card that has not yet been
// snapshotted by CrossDeck, copies each existing shared metadata file verbatim
// into /.crossink/pre_migration_backup/ (using atomic .tmp + replaceFile) and
// writes a .done marker so the original pre-CrossDeck snapshot is never
// overwritten on subsequent boots.
MigrationProbe ensurePreMigrationBackup();

}  // namespace migrationBackup
