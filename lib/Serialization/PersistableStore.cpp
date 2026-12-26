#include "PersistableStore.h"

#include <HalStorage.h>
#include <Logging.h>
#include <ObfuscationUtils.h>

#include <cstring>
#include <limits>

bool PersistableStoreBase::parseJson(JsonDocument& doc, const char* data, const size_t len) {
  doc.clear();
  if (!data || len == 0) return false;
  return deserializeJson(doc, data, len) == DeserializationError::Ok;
}

bool PersistableStoreBase::parseJsonLimited(JsonDocument& doc, char* data, const size_t len,
                                            const uint8_t nestingLimit) {
  doc.clear();
  if (!data || len == 0) return false;
  return deserializeJson(doc, data, len, DeserializationOption::NestingLimit(nestingLimit)) == DeserializationError::Ok;
}

bool PersistableStoreBase::parseJsonFiltered(JsonDocument& doc, const char* data, const size_t len,
                                             const JsonDocument& filter) {
  doc.clear();
  if (!data || len == 0) return false;
  return deserializeJson(doc, data, len, DeserializationOption::Filter(filter)) == DeserializationError::Ok;
}

size_t PersistableStoreBase::measureJsonDoc(const JsonDocument& doc) { return measureJson(doc); }

size_t PersistableStoreBase::measureJsonVal(JsonVariantConst val) { return measureJson(val); }

void PersistableStoreBase::stringifyJson(const JsonDocument& doc, std::string& out) {
  out.clear();
  serializeJson(doc, out);
}

void PersistableStoreBase::stringifyJson(const JsonDocument& doc, String& out) {
  out = "";
  serializeJson(doc, out);
}

size_t PersistableStoreBase::stringifyJsonToBuf(JsonVariantConst val, char* out, const size_t size) {
  return serializeJson(val, out, size);
}

#if defined(ESP_PLATFORM)
size_t PersistableStoreBase::stringifyJsonToPrint(const JsonDocument& doc, Print& out) {
  return serializeJson(doc, out);
}
#endif

bool PersistableStoreBase::writeDocToFile(const char* path, const JsonDocument& doc) {
  if (doc.overflowed()) {
    LOG_ERR("PERSIST", "JSON document overflowed writing %s", path);
    return false;
  }
  Storage.mkdir("/.crosspoint");
  String json;
  serializeJson(doc, json);
  // String drops text it cannot allocate; a short result must not replace the file.
  if (json.length() != measureJson(doc)) {
    LOG_ERR("PERSIST", "Out of memory writing %s", path);
    return false;
  }
  if (!Storage.writeFile(path, json)) {
    LOG_ERR("PERSIST", "Failed to write %s", path);
    return false;
  }
  return true;
}

void PersistableStoreBase::preloadExistingObject(const char* path, JsonDocument& doc) {
  doc.clear();
  if (!path || path[0] == '\0' || !Storage.exists(path)) {
    return;
  }
  constexpr size_t kMaxPreloadBytes = 16 * 1024;
  String json = Storage.readFile(path);
  if (json.isEmpty() || json.length() > kMaxPreloadBytes) {
    return;
  }
  if (!parseJson(doc, json.c_str(), json.length()) || !doc.is<JsonObject>()) {
    doc.clear();
  }
}

PersistableStoreBase::ReadDocStatus PersistableStoreBase::readDocFromFileDetailed(const char* path,
                                                                                  JsonDocument& doc) {
  const std::string backupPath = std::string(path) + ".bak";
  const bool liveExists = Storage.exists(path);
  const bool bakExists = Storage.exists(backupPath.c_str());

  if (!liveExists && !bakExists) {
    return ReadDocStatus::Missing;  // Expected on first boot — not an error.
  }
  if (!liveExists && bakExists) {
    if (Storage.rename(backupPath.c_str(), path)) {
      LOG_INF("PERSIST", "Recovered %s from backup", path);
    }
  }

  auto tryReadAndParse = [&](const char* targetPath) -> bool {
    doc.clear();
    String json = Storage.readFile(targetPath);
    if (json.isEmpty()) return false;
    return parseJson(doc, json.c_str(), json.length());
  };

  // Try live file twice (handles transient SD read glitches) before falling back to .bak.
  if (tryReadAndParse(path) || tryReadAndParse(path)) {
    if (liveExists && bakExists) {
      Storage.remove(backupPath.c_str());
    }
    return ReadDocStatus::Ok;
  }

  if (bakExists && Storage.exists(backupPath.c_str()) && tryReadAndParse(backupPath.c_str())) {
    LOG_INF("PERSIST", "Live %s unreadable; fell back to valid .bak", path);
    return ReadDocStatus::Ok;
  }

  LOG_ERR("PERSIST", "Failed to read or parse %s", path);
  return ReadDocStatus::Failed;
}

bool PersistableStoreBase::readDocFromFile(const char* path, JsonDocument& doc) {
  return readDocFromFileDetailed(path, doc) == ReadDocStatus::Ok;
}

std::string PersistableStoreBase::extractPassword(JsonVariantConst doc, bool& needsResave) {
  bool valid = false;
  return extractPassword(doc, needsResave, std::numeric_limits<size_t>::max(), valid);
}

std::string PersistableStoreBase::extractPassword(JsonVariantConst doc, bool& needsResave, const size_t maxLength,
                                                  bool& valid) {
  valid = true;
  bool ok = false;
  bool tooLong = false;
  const char* obf = doc["password_obf"] | "";
  std::string pass = obfuscation::deobfuscateFromBase64(obf, maxLength, &ok, &tooLong);
  if (tooLong) {
    valid = false;
    return "";
  }
  if (ok && obf[0] != '\0' && !obfuscation::isCurrentFormat(obf)) {
    // One-time upgrade from legacy MAC-XOR obfuscation to DeviceSecret v2 format.
    needsResave = true;
  }
  if (!ok) {
    // Deobfuscation failed — fall back to legacy plaintext password.
    const char* legacyPassword = doc["password"] | "";
    const size_t legacyLength = strlen(legacyPassword);
    if (legacyLength > maxLength) {
      valid = false;
      return "";
    }
    pass.assign(legacyPassword, legacyLength);
    if (!pass.empty()) needsResave = true;
  }
  // A successfully decoded empty string is a legitimate value; preserve as-is.
  return pass;
}
