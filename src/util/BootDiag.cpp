// Adapted from InkPointX src/util/BootDiag.cpp (MIT, see licenses/borrowed-code.txt).
#include "BootDiag.h"

#include <Arduino.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <Logging.h>
#include <esp_app_desc.h>
#include <esp_system.h>

#include <cstdio>
#include <cstring>

namespace {

constexpr char kDir[] = "/.crosspoint";
constexpr char kMarkerPath[] = "/.crosspoint/session.bin";
constexpr char kLogPath[] = "/.crosspoint/diag.log";
constexpr char kOldLogPath[] = "/.crosspoint/diag.old.log";
constexpr uint32_t kMarkerMagic = 0x32444443;  // "CDD2" (CDD1 had no buildId)
// Rotate past this: field reports need the last few boots, not the device's whole life.
constexpr size_t kLogMaxBytes = 4096;
constexpr unsigned long kFlushIntervalMs = 2000;

struct Marker {
  uint32_t magic;
  uint32_t uptimeSec;
  uint32_t buildId;  // first bytes of the firmware's ELF SHA-256: tells a reflash/OTA from a reset
  uint8_t shutdown;  // BootDiag::Shutdown
  uint8_t battery;
  char screen[18];
};
static_assert(sizeof(Marker) == 32, "marker layout is persisted on SD");

Marker current{kMarkerMagic, 0, 0, static_cast<uint8_t>(BootDiag::Shutdown::BootCheck), 0, "boot"};

uint32_t thisBuildId() {
  uint32_t id = 0;
  memcpy(&id, esp_app_get_description()->app_elf_sha256, sizeof(id));
  return id;
}
bool storageUp = false;
bool running = false;
bool dirty = false;
unsigned long lastWriteAt = 0;

const char* resetReasonName(const esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON:
      return "power-on";
    case ESP_RST_EXT:
      return "external-pin";
    case ESP_RST_SW:
      return "software";
    case ESP_RST_PANIC:
      return "PANIC";
    case ESP_RST_INT_WDT:
      return "INTERRUPT-WDT";
    case ESP_RST_TASK_WDT:
      return "TASK-WDT";
    case ESP_RST_WDT:
      return "OTHER-WDT";
    case ESP_RST_DEEPSLEEP:
      return "deep-sleep";
    case ESP_RST_BROWNOUT:
      return "BROWNOUT";
    case ESP_RST_SDIO:
      return "sdio";
    case ESP_RST_USB:
      return "usb-peripheral";
    case ESP_RST_JTAG:
      return "jtag";
    case ESP_RST_CPU_LOCKUP:
      return "CPU-LOCKUP";
    case ESP_RST_PWR_GLITCH:
      return "POWER-GLITCH";
    default:
      return "unknown";
  }
}

const char* shutdownName(const uint8_t reason) {
  switch (static_cast<BootDiag::Shutdown>(reason)) {
    case BootDiag::Shutdown::PowerButton:
      return "power button";
    case BootDiag::Shutdown::IdleTimeout:
      return "idle timeout";
    case BootDiag::Shutdown::Restart:
      return "restart";
    case BootDiag::Shutdown::BootCheck:
      return "boot check";
    default:
      return "unexpected";
  }
}

void writeMarker() {
  dirty = true;
  if (!storageUp) return;
  // Overwritten in place, not via tmp+rename: it is 32 bytes of diagnostics,
  // and a torn write only reads back as "no previous marker".
  HalFile file = Storage.open(kMarkerPath, O_WRONLY | O_CREAT | O_TRUNC);
  if (!file) {
    LOG_ERR("DIAG", "Cannot open %s", kMarkerPath);
    return;
  }
  const size_t written = file.write(&current, sizeof(current));
  file.flush();
  file.close();
  if (written != sizeof(current)) {
    LOG_ERR("DIAG", "Short marker write: %u/%u", static_cast<unsigned>(written), static_cast<unsigned>(sizeof(current)));
    return;
  }
  dirty = false;
  lastWriteAt = millis();
}

void appendLogLine(const char* line) {
  if (!storageUp) return;
  {
    HalFile probe = Storage.open(kLogPath, O_RDONLY);
    const size_t size = probe ? probe.size() : 0;
    if (probe) probe.close();
    if (size > kLogMaxBytes) {
      Storage.remove(kOldLogPath);
      if (!Storage.replaceFile(kLogPath, kOldLogPath)) LOG_ERR("DIAG", "Cannot rotate %s", kLogPath);
    }
  }
  HalFile file = Storage.open(kLogPath, O_WRONLY | O_CREAT | O_APPEND);
  if (!file) {
    LOG_ERR("DIAG", "Cannot open %s", kLogPath);
    return;
  }
  file.write(line, strlen(line));
  file.write(reinterpret_cast<const uint8_t*>("\n"), 1);
  file.flush();
  file.close();
}

void setScreen(const char* screen) {
  strncpy(current.screen, screen, sizeof(current.screen) - 1);
  current.screen[sizeof(current.screen) - 1] = '\0';
}

}  // namespace

void BootDiag::begin() {
  storageUp = true;
  Storage.ensureDirectoryExists(kDir);

  Marker previous{};
  bool havePrevious = false;
  {
    HalFile file = Storage.open(kMarkerPath, O_RDONLY);
    if (file) {
      havePrevious =
          file.read(&previous, sizeof(previous)) == static_cast<int>(sizeof(previous)) && previous.magic == kMarkerMagic;
      file.close();
    }
  }
  previous.screen[sizeof(previous.screen) - 1] = '\0';

  const esp_reset_reason_t resetCode = esp_reset_reason();
  const char* reset = resetReasonName(resetCode);
  const uint32_t buildId = thisBuildId();
  // Neither a reflash nor a reset from the USB host (esptool, or a serial
  // monitor opening the C3's USB-Serial/JTAG port) lets the old session mark
  // itself clean; without these two cases each would read as a crash.
  const bool newFirmware = havePrevious && previous.buildId != buildId;
  const bool hostReset = resetCode == ESP_RST_USB || resetCode == ESP_RST_JTAG;
  char line[160];
  if (!havePrevious) {
    snprintf(line, sizeof(line), "boot: reset=%s, no previous session marker", reset);
    LOG_INF("DIAG", "%s", line);
  } else if (newFirmware) {
    snprintf(line, sizeof(line), "boot: reset=%s on new firmware (previous build's session: %s on %s at %us)", reset,
             shutdownName(previous.shutdown), previous.screen, static_cast<unsigned>(previous.uptimeSec));
    LOG_INF("DIAG", "%s", line);
  } else if (hostReset) {
    snprintf(line, sizeof(line), "boot: reset=%s by the USB host (previous session on %s at %us)", reset,
             previous.screen, static_cast<unsigned>(previous.uptimeSec));
    LOG_INF("DIAG", "%s", line);
  } else if (previous.shutdown != static_cast<uint8_t>(Shutdown::Unexpected)) {
    snprintf(line, sizeof(line), "boot: reset=%s after a clean shutdown (%s) from %s at %us, battery %u%%", reset,
             shutdownName(previous.shutdown), previous.screen, static_cast<unsigned>(previous.uptimeSec),
             previous.battery);
    LOG_INF("DIAG", "%s", line);
  } else {
    snprintf(line, sizeof(line), "boot: reset=%s AFTER AN UNEXPECTED SHUTDOWN, last on %s at %us, battery %u%%", reset,
             previous.screen, static_cast<unsigned>(previous.uptimeSec), previous.battery);
    LOG_ERR("DIAG", "%s", line);
  }
  appendLogLine(line);

  // Clean until the main loop runs: a setup()-time sleep (wake not held,
  // scheduled dashboard refresh) is not a failure.
  current.magic = kMarkerMagic;
  current.buildId = buildId;
  current.uptimeSec = 0;
  current.shutdown = static_cast<uint8_t>(Shutdown::BootCheck);
  current.battery = static_cast<uint8_t>(powerManager.getBatteryPercentage());
  setScreen("boot");
  writeMarker();
}

void BootDiag::noteScreen(const char* screen) {
  if (!screen || !*screen || strncmp(current.screen, screen, sizeof(current.screen) - 1) == 0) return;
  setScreen(screen);
  current.uptimeSec = millis() / 1000;
  dirty = true;
}

void BootDiag::tick() {
  if (!storageUp) return;
  if (!running) {
    running = true;
    current.shutdown = static_cast<uint8_t>(Shutdown::Unexpected);
    current.uptimeSec = millis() / 1000;
    writeMarker();
    return;
  }
  if (dirty && millis() - lastWriteAt >= kFlushIntervalMs) {
    current.battery = static_cast<uint8_t>(powerManager.getBatteryPercentage());
    writeMarker();
  }
}

void BootDiag::markCleanShutdown(const Shutdown reason) {
  current.uptimeSec = millis() / 1000;
  current.battery = static_cast<uint8_t>(powerManager.getBatteryPercentage());
  current.shutdown = static_cast<uint8_t>(reason);
  writeMarker();
}
