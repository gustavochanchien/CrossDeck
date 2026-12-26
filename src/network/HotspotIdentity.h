#pragma once

#include <string>
#include <string_view>

// The device's hotspot id, kept in SETTINGS.hotspotId (the SD settings file).
namespace hotspot_identity {

// Ensures SETTINGS.hotspotId holds a valid sanitized id, generating and
// persisting one if blank or invalid. Call from the main task after loading
// settings (never from the render task).
void ensureInitialized();

// Read-only getter for the current hotspot id (safe to call from the render
// task; never writes to SD). Call ensureInitialized() during boot/setup.
const char* id();

// Sets the id from user input, keeping only the allowed characters. Input
// that leaves nothing keeps the current id. Saves the settings file.
void setId(std::string_view raw);

// "CrossDeck-<id>", the hotspot's network name.
std::string ssid();

}  // namespace hotspot_identity
