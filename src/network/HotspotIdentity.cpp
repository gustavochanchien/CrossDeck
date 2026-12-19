#include "HotspotIdentity.h"

#include <Logging.h>
#include <esp_random.h>

#include <cstring>

#include "CrossPointSettings.h"
#include "HotspotName.h"

namespace hotspot_identity {

namespace {

static_assert(sizeof(CrossPointSettings::hotspotId) > hotspot_name::kMaxIdLength, "hotspotId must hold a full id");

void store(const std::string& value) {
  strncpy(SETTINGS.hotspotId, value.c_str(), sizeof(SETTINGS.hotspotId) - 1);
  SETTINGS.hotspotId[sizeof(SETTINGS.hotspotId) - 1] = '\0';
  if (!SETTINGS.saveToFile()) LOG_ERR("HOTSPOT", "Could not save hotspot id");
}

std::string generate() {
  uint8_t rnd[hotspot_name::kGeneratedIdLength] = {};
  esp_fill_random(rnd, sizeof(rnd));
  return hotspot_name::formatGeneratedId(rnd);
}

}  // namespace

void ensureInitialized() {
  const std::string clean = hotspot_name::sanitizeId(SETTINGS.hotspotId);
  if (clean.empty()) {
    store(generate());
    LOG_INF("HOTSPOT", "Generated hotspot id %s", SETTINGS.hotspotId);
  } else if (clean != SETTINGS.hotspotId) {
    store(clean);
  }
}

const char* id() { return SETTINGS.hotspotId; }

void setId(const std::string_view raw) {
  const std::string clean = hotspot_name::sanitizeId(raw);
  if (clean.empty()) {
    ensureInitialized();  // keep (or create) the current id
    return;
  }
  store(clean);
}

std::string ssid() { return hotspot_name::ssidFor(id()); }

}  // namespace hotspot_identity
