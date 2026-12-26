#include "QrWalletStore.h"

#include "CompactSort.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <PersistableStore.h>

#include <algorithm>
#include <cctype>

namespace qrwallet {
namespace {

std::string escapeWifiField(const std::string& in) {
  std::string out;
  out.reserve(in.size() + 4);
  for (const char c : in) {
    if (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"') out.push_back('\\');
    out.push_back(c);
  }
  return out;
}

void sortItems(std::vector<QrItem>& items) {
  compact::stableSort(items.begin(), items.end(), [](const QrItem& a, const QrItem& b) {
    if (a.pinned != b.pinned) return a.pinned;
    return false;
  });
}

}  // namespace

std::string sanitizeQrId(const std::string& raw) {
  std::string out;
  out.reserve(std::min<size_t>(raw.size(), 36));
  bool lastSep = false;
  for (const unsigned char uc : raw) {
    if (std::isalnum(uc)) {
      out.push_back(static_cast<char>(std::tolower(uc)));
      lastSep = false;
    } else if (uc == '-' || uc == '_') {
      if (!out.empty() && !lastSep) {
        out.push_back(static_cast<char>(uc));
        lastSep = true;
      }
    } else if (!out.empty() && !lastSep) {
      out.push_back('_');
      lastSep = true;
    }
    if (out.size() >= 32) break;
  }
  while (!out.empty() && (out.back() == '_' || out.back() == '-')) out.pop_back();
  return out.empty() ? "qr" : out;
}

std::string formatWifiQrPayload(const std::string& ssid, const std::string& password, const std::string& auth) {
  std::string sec = auth.empty() ? "WPA" : auth;
  if (password.empty()) sec = "nopass";
  return "WIFI:T:" + sec + ";S:" + escapeWifiField(ssid) + ";P:" + escapeWifiField(password) + ";;";
}

namespace {
bool storeFilePresent(const char* path) {
  const std::string bak = std::string(path) + ".bak";
  return Storage.exists(path) || Storage.exists(bak.c_str());
}

bool loadItemsForMutation(std::vector<QrItem>& out) {
  if (loadItems(out)) return true;
  // Only start from an empty list when neither the live file nor its .bak exists.
  if (!storeFilePresent(QR_WALLET_FILE)) {
    out.clear();
    return true;
  }
  return false;
}
}  // namespace

bool loadItems(std::vector<QrItem>& out) {
  out.clear();
  std::string raw;
  if (!Storage.readFileToString("QRW", QR_WALLET_FILE, QR_WALLET_MAX_FILE_BYTES, raw) || raw.empty()) {
    return false;
  }
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size()) || !doc.is<JsonArray>()) {
    return false;
  }
  for (JsonObjectConst o : doc.as<JsonArrayConst>()) {
    if (out.size() >= MAX_QR_ITEMS) break;
    QrItem item;
    const char* rawLabel = o["label"] | "";
    const char* rawId = o["id"] | rawLabel;
    item.id = sanitizeQrId(rawId);
    item.label = rawLabel[0] ? std::string(rawLabel) : item.id;
    item.category = o["category"] | "text";
    item.payload = o["payload"] | "";
    item.pinned = o["pinned"] | false;
    if (item.label.size() > 40) item.label.resize(40);
    if (item.category.size() > 16) item.category.resize(16);
    if (item.payload.empty() || item.payload.size() > MAX_QR_PAYLOAD_BYTES) continue;
    out.push_back(std::move(item));
  }
  sortItems(out);
  return true;
}

bool saveItems(const std::vector<QrItem>& items) {
  Storage.ensureDirectoryExists("/.crossink");
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  size_t count = 0;
  for (const auto& item : items) {
    if (count >= MAX_QR_ITEMS) break;
    if (item.payload.empty()) continue;
    JsonObject o = arr.add<JsonObject>();
    o["id"] = item.id;
    o["label"] = item.label;
    o["category"] = item.category;
    o["payload"] = item.payload;
    if (item.pinned) o["pinned"] = true;
    count++;
  }
  if (doc.overflowed()) return false;
  const size_t expectedLen = PersistableStoreBase::measureJsonDoc(doc);
  if (expectedLen == 0 || expectedLen > QR_WALLET_MAX_FILE_BYTES) return false;
  String encoded;
  PersistableStoreBase::stringifyJson(doc, encoded);
  if (encoded.length() != expectedLen) return false;
  return Storage.writeFile(QR_WALLET_FILE, encoded);
}

bool upsertItem(const QrItem& input, QrItem* outSaved) {
  if (input.payload.empty() || input.payload.size() > MAX_QR_PAYLOAD_BYTES) return false;

  QrItem clean = input;
  clean.label = input.label.empty() ? "Saved QR" : input.label;
  if (clean.label.size() > 40) clean.label.resize(40);
  clean.id = sanitizeQrId(input.id.empty() ? clean.label : input.id);
  clean.category = input.category.empty() ? "text" : input.category;
  if (clean.category.size() > 16) clean.category.resize(16);

  std::vector<QrItem> items;
  if (!loadItemsForMutation(items)) return false;
  bool replaced = false;
  for (auto& existing : items) {
    if (existing.id == clean.id) {
      existing = clean;
      replaced = true;
      break;
    }
  }
  if (!replaced) {
    if (items.size() >= MAX_QR_ITEMS) return false;
    items.push_back(clean);
  }
  sortItems(items);
  const bool ok = saveItems(items);
  if (ok && outSaved) *outSaved = clean;
  return ok;
}

bool deleteItem(const std::string& rawId) {
  const std::string id = sanitizeQrId(rawId);
  std::vector<QrItem> items;
  if (!loadItems(items)) return false;
  const size_t before = items.size();
  items.erase(std::remove_if(items.begin(), items.end(), [&](const QrItem& i) { return i.id == id; }), items.end());
  if (items.size() == before) return false;
  return saveItems(items);
}

bool togglePin(const std::string& rawId) {
  const std::string id = sanitizeQrId(rawId);
  std::vector<QrItem> items;
  if (!loadItems(items)) return false;
  bool found = false;
  for (auto& item : items) {
    if (item.id == id) {
      item.pinned = !item.pinned;
      found = true;
      break;
    }
  }
  if (!found) return false;
  sortItems(items);
  return saveItems(items);
}

}  // namespace qrwallet
