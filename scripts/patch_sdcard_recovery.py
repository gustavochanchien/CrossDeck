"""Build freeink-sdk's SDCardManager.cpp with safe .bak recovery (PER-09).

When an atomic replaceFile() loses power after renaming tmp -> path and before
removing path.bak, BOTH path (the newer complete file) and path.bak (the older
copy) exist. Upstream recoverWrittenFile() deleted path and restored path.bak,
discarding the newer save. Patch it at build time to keep the live file and
remove the stale .bak when both exist, restoring .bak only when path is missing.
"""

from pathlib import Path

BEFORE = """bool SDCardManager::recoverWrittenFile(const char* path) {
  if (!initialized || !path) return false;
  const String backup = String(path) + ".bak";
  if (backup.length() != strlen(path) + 4) return false;
  if (!vol().exists(backup.c_str())) return true;
  if ((vol().exists(path) && !vol().remove(path)) || !vol().rename(backup.c_str(), path)) {
    if (Serial) Serial.printf("[%lu] [SD] Could not recover saved file: %s\\n", millis(), path);
    return false;
  }
  return true;
}"""

AFTER = """bool SDCardManager::recoverWrittenFile(const char* path) {
  if (!initialized || !path) return false;
  const String backup = String(path) + ".bak";
  if (backup.length() != strlen(path) + 4) return false;
  if (!vol().exists(backup.c_str())) return true;
  // If the live destination already exists, replaceFile() already moved the new
  // complete file into place and only backup cleanup remained — drop the stale .bak
  // instead of discarding the newer file.
  if (vol().exists(path)) {
    if (!vol().remove(backup.c_str())) {
      if (Serial) Serial.printf("[%lu] [SD] Could not remove stale backup: %s\\n", millis(), backup.c_str());
      return false;
    }
    return true;
  }
  if (!vol().rename(backup.c_str(), path)) {
    if (Serial) Serial.printf("[%lu] [SD] Could not recover saved file: %s\\n", millis(), path);
    return false;
  }
  return true;
}"""


def patch_source(source: str) -> str:
    if BEFORE not in source:
        if "if (vol().exists(path))" in source and "Could not remove stale backup" in source:
            return source
        raise RuntimeError("Review scripts/patch_sdcard_recovery.py for this freeink-sdk SDCardManager.cpp version")
    if source.count(BEFORE) != 1:
        raise RuntimeError("Review scripts/patch_sdcard_recovery.py: expected exactly one recoverWrittenFile()")
    return source.replace(BEFORE, AFTER, 1)


def patch_sdcard_manager(env, node):
    project_dir = Path(env.subst("$PROJECT_DIR"))
    upstream = (project_dir / "freeink-sdk/libs/hardware/SDCardManager/src/SDCardManager.cpp").resolve()
    if Path(node.srcnode().get_abspath()).resolve() != upstream:
        return node
    patched = patch_source(upstream.read_text(encoding="utf-8"))
    target = Path(env.subst("$BUILD_DIR")) / "patched/SDCardManager.cpp"
    if not target.is_file() or target.read_text(encoding="utf-8") != patched:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(patched, encoding="utf-8")
        print(f"Patched SDCardManager backup recovery: {target}")
    return env.File(str(target))


if "Import" in globals():
    Import("env")  # noqa: F821
    env.AddBuildMiddleware(patch_sdcard_manager, "*SDCardManager.cpp")  # noqa: F821
