#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Logging.h>

#include <mutex>
#include <string>

/**
 * @brief Non-template core of PersistableStore.
 *
 * All ArduinoJson parse/serialize machinery is instantiated once here (in
 * PersistableStore.cpp) instead of in every store's translation unit. GCC
 * emits the JSON serializer/parser templates as local .isra clones per TU
 * (~0.5KB each), so keeping serializeJson/deserializeJson out of the stores
 * is what makes the abstraction flash-neutral.
 */
class PersistableStoreBase {
 protected:
  PersistableStoreBase() = default;
  ~PersistableStoreBase() = default;

  // Serializes saveToFile/loadFromFile against each other across FreeRTOS
  // tasks, so the JSON snapshot cannot tear mid-serialize and two concurrent
  // saves cannot write their documents out of order. Concurrent saves are
  // reachable: the web server task saves settings while the main task can too.
  //
  // It is deliberately held across the SD write. That is safe only because the
  // read path does NOT take it — derived stores build their snapshots (e.g.
  // CrossPointSettings::statusBarSpec) unlocked. If you ever lock this mutex on
  // a read path, you put it on the render path and stall rendering behind SD
  // I/O, and you create a storeMutex/storageMutex ordering hazard. Don't.
  mutable std::mutex storeMutex;

  // fromJson() implementations call this (instead of saveToFile()) when the
  // on-disk JSON used a legacy shape that was upgraded in memory.
  // loadFromFile() performs the save after releasing storeMutex; calling
  // saveToFile() from inside fromJson() would deadlock on storeMutex.
  void requestResave() { resaveRequested = true; }

  bool resaveRequested = false;

 public:
  enum class ReadDocStatus : uint8_t {
    Ok = 0,
    Missing = 1,
    Failed = 2,
  };

  // Public so non-store JSON files (e.g. per-book bookmarks) can reuse them
  // instead of instantiating serializeJson/deserializeJson in their own TU —
  // that per-TU duplication is exactly what this class exists to prevent.

  // Centralized JSON parse/serialize helpers so individual stores do not
  // instantiate duplicate ArduinoJson parser/serializer templates per TU.
  static bool parseJson(JsonDocument& doc, const char* data, size_t len);
  static bool parseJsonLimited(JsonDocument& doc, char* data, size_t len, uint8_t nestingLimit);
  static bool parseJsonFiltered(JsonDocument& doc, const char* data, size_t len, const JsonDocument& filter);
  static size_t measureJsonDoc(const JsonDocument& doc);
  static size_t measureJsonVal(JsonVariantConst val);
  static void stringifyJson(const JsonDocument& doc, std::string& out);
  static void stringifyJson(const JsonDocument& doc, String& out);
  static size_t stringifyJsonToBuf(JsonVariantConst val, char* out, size_t size);
#if defined(ESP_PLATFORM)
  static size_t stringifyJsonToPrint(const JsonDocument& doc, Print& out);
#endif

  // Serializes doc and writes it to path (ensures /.crosspoint exists). Logs on failure.
  static bool writeDocToFile(const char* path, const JsonDocument& doc);

  // Preloads an existing JSON object from path (bounded to 16 KB) into doc so
  // stores that opt into preserveUnknownKeys retain unrecognized keys written
  // by upstream CrossPoint or other forks across save round-trips. Clears doc
  // if the file is missing, unreadable, oversized, or not a JSON object.
  static void preloadExistingObject(const char* path, JsonDocument& doc);

  // Opt-in flag overridden to true by stores that share JSON files with
  // upstream CrossPoint or forks (e.g. settings.json, state.json).
  static constexpr bool preserveUnknownKeys = false;

  // Reads path (recovering a sibling .bak if needed) and distinguishes missing
  // (first boot) from read/parse failure so callers never overwrite corrupt data.
  static ReadDocStatus readDocFromFileDetailed(const char* path, JsonDocument& doc);

  // Reads path and parses it into doc. Returns false silently when the file
  // does not exist (expected on first boot); logs on read/parse failure.
  static bool readDocFromFile(const char* path, JsonDocument& doc);

 protected:
  /**
   * Helper function for extracting an obfuscated password from a JSON value.
   * Accepts JsonVariantConst so callers can pass either a whole JsonDocument
   * or a JsonObject element (e.g. inside an array iteration).
   * If the decoded password requires a resave (e.g. from plaintext fallback), `needsResave` is set to true.
   */
  static std::string extractPassword(JsonVariantConst doc, bool& needsResave);
  static std::string extractPassword(JsonVariantConst doc, bool& needsResave, size_t maxLength, bool& valid);
};

/**
 * @brief Base class for persistable singletons using CRTP.
 *
 * Derived classes must provide:
 * - A private default constructor
 * - friend class PersistableStore<Derived>;
 * - static const char* getFilePath();
 * - void toJson(JsonDocument& doc) const;
 * - bool fromJson(JsonVariantConst doc);
 *
 * Note for implementers: read string values as `const char*` (e.g.
 * `obj["name"] | ""`), never as `| std::string("")` — ArduinoJson's
 * std::string converter drags a per-TU copy of the whole JSON serializer
 * into flash via its serializeJson fallback.
 *
 * Concurrency: saveToFile/loadFromFile lock storeMutex, so toJson/fromJson
 * always run under it. fromJson must signal legacy-shape upgrades with
 * requestResave(), never by calling saveToFile() directly (deadlock).
 */
template <typename T>
class PersistableStore : public PersistableStoreBase {
 protected:
  PersistableStore() = default;
  ~PersistableStore() = default;

 public:
  // Delete copy constructor and assignment
  PersistableStore(const PersistableStore&) = delete;
  PersistableStore& operator=(const PersistableStore&) = delete;

  static T& getInstance() {
    static T instance;
    return instance;
  }

  bool saveToFile() const {
    std::lock_guard<std::mutex> lock(storeMutex);
    if (loadFailed_) {
      LOG_ERR("PERSIST", "Refusing to overwrite %s after failed load", T::getFilePath());
      return false;
    }
    JsonDocument doc;
    if constexpr (T::preserveUnknownKeys) {
      preloadExistingObject(T::getFilePath(), doc);
    }
    static_cast<const T*>(this)->toJson(doc);
    return writeDocToFile(T::getFilePath(), doc);
  }

  bool loadFromFile() {
    bool ok = false;
    bool doResave = false;
    {
      std::lock_guard<std::mutex> lock(storeMutex);
      resaveRequested = false;
      JsonDocument doc;
      const ReadDocStatus status = readDocFromFileDetailed(T::getFilePath(), doc);
      if (status == ReadDocStatus::Missing) {
        loadFailed_ = false;
        return false;
      }
      if (status == ReadDocStatus::Failed) {
        loadFailed_ = true;
        return false;
      }
      loadFailed_ = false;
      ok = static_cast<T*>(this)->fromJson(doc.as<JsonVariantConst>());
      if (!ok) {
        loadFailed_ = true;
      }
      // Read the flag under the lock that guards the fromJson() that set it.
      doResave = resaveRequested;
      resaveRequested = false;
    }
    // Deliberately outside the lock: saveToFile() takes storeMutex itself.
    if (ok && doResave && !saveToFile()) {
      LOG_ERR("PERSIST", "Failed to resave %s after format update", T::getFilePath());
    }
    return ok;
  }

  bool loadFailed() const {
    std::lock_guard<std::mutex> lock(storeMutex);
    return loadFailed_;
  }

  void clearLoadFailed() {
    std::lock_guard<std::mutex> lock(storeMutex);
    loadFailed_ = false;
  }

 protected:
  mutable bool loadFailed_ = false;
};
