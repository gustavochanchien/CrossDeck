#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace qrwallet {

constexpr const char* QR_WALLET_FILE = "/.crossink/qr_wallet.json";
constexpr size_t MAX_QR_ITEMS = 40;
constexpr size_t MAX_QR_PAYLOAD_BYTES = 512;
// Unified read/write file ceiling so a full 40-item wallet can always be read back.
constexpr size_t QR_WALLET_MAX_FILE_BYTES = 32768;

struct QrItem {
  std::string id;
  std::string label;
  std::string category;  // "link", "wifi", "contact", "pass", "text"
  std::string payload;
  bool pinned = false;
};

std::string sanitizeQrId(const std::string& raw);
std::string formatWifiQrPayload(const std::string& ssid, const std::string& password,
                                const std::string& auth = "WPA");

bool loadItems(std::vector<QrItem>& out);
bool saveItems(const std::vector<QrItem>& items);
bool upsertItem(const QrItem& item, QrItem* outSaved = nullptr);
bool deleteItem(const std::string& id);
bool togglePin(const std::string& id);

}  // namespace qrwallet
