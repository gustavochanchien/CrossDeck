#pragma once

#include <cstdint>

namespace sdselfheal {

struct SelfHealReport {
  bool repairedCrossPoint = false;
  bool repairedCrossInk = false;
  bool readOnlyOrWriteFailed = false;
  uint8_t orphanedTmpRemoved = 0;
  uint8_t orphanedBakRecovered = 0;
};

// Runs right after SD mount:
// 1. Repairs the common /.crosspoint or /.crossink file-vs-folder bug by
//    renaming any regular file at those paths to <path>.corrupt and creating
//    a clean directory.
// 2. Probes SD writability via /.crosspoint/.rw_probe so read-only / failing
//    cards are surfaced immediately instead of silently losing settings.
// 3. Sweeps stale orphaned .tmp files and recovers orphaned .bak files across
//    /.crosspoint and /.crossink without overwriting live files.
SelfHealReport runBootSelfHeal();

}  // namespace sdselfheal
