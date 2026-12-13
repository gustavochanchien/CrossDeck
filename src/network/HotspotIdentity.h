#pragma once

#include <string>
#include <string_view>

// The device's hotspot id, kept in SETTINGS.hotspotId (the SD settings file).
namespace hotspot_identity {

// The id, generated with the hardware RNG and saved on first use. A saved
// value that is blank or has characters an SSID can't carry is cleaned (or
// replaced) and saved again.
const char* id();

// Sets the id from user input, keeping only the allowed characters. Input
// that leaves nothing keeps the current id. Saves the settings file.
void setId(std::string_view raw);

// "CrossDeck-<id>", the hotspot's network name.
std::string ssid();

}  // namespace hotspot_identity
