#include "UnifiedStoreInstallActivity.h"

#include <Arduino.h>
#include <HalStorage.h>
#include <Logging.h>
#include <WiFi.h>

#include <cstdio>
#include <utility>
#include <vector>

#include "AppRegistry.h"
#include "CrossPointSettings.h"
#include "SilentRestart.h"
#include "XtAppStore.h"
#include "components/CatalogScreens.h"
#include "components/UITheme.h"
#include "util/PluginEvents.h"
#include "util/PluginHttp.h"
#include "util/PluginLocations.h"

namespace apps {
namespace {

void cleanupStagedFiles(const std::string& targetDir, const std::vector<std::string>& files) {
  for (const auto& rel : files) {
    const std::string staged = targetDir + "/" + rel + ".new";
    if (Storage.exists(staged.c_str())) {
      Storage.remove(staged.c_str());
    }
  }
}

bool ensureParentDirForFile(const std::string& filePath) {
  const size_t slash = filePath.rfind('/');
  if (slash == std::string::npos || slash == 0) return true;
  const std::string dir = filePath.substr(0, slash);
  return Storage.exists(dir.c_str()) || Storage.ensureDirectoryExists(dir.c_str());
}

const char* rssiQualityLabel(const int32_t rssi) {
  if (rssi >= -55) return "Excellent";
  if (rssi >= -67) return "Good";
  if (rssi >= -77) return "Fair";
  return "Weak";
}

std::string formatWifiDiagLine() {
  if (WiFi.status() != WL_CONNECTED) {
    return "Wi-Fi: Not connected";
  }
  const String ssid = WiFi.SSID();
  const int32_t rssi = WiFi.RSSI();
  char buf[80];
  if (ssid.length() > 0) {
    std::snprintf(buf, sizeof(buf), "Wi-Fi: %.24s  ·  %ld dBm (%s)", ssid.c_str(), static_cast<long>(rssi),
                  rssiQualityLabel(rssi));
  } else {
    std::snprintf(buf, sizeof(buf), "Wi-Fi: %ld dBm (%s)", static_cast<long>(rssi), rssiQualityLabel(rssi));
  }
  return buf;
}

std::string formatHeapDiagLine() {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "Free RAM: %u KB (max block %u KB)",
                static_cast<unsigned>(ESP.getFreeHeap() / 1024),
                static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024));
  return buf;
}

}  // namespace

UnifiedStoreInstallActivity::UnifiedStoreInstallActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                         StorePackage pkg)
    : CatalogActivity("UnifiedStoreInstall", renderer, mappedInput),
      mode(Mode::InstallPackage),
      package(std::move(pkg)) {}

UnifiedStoreInstallActivity::UnifiedStoreInstallActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : CatalogActivity("UnifiedStoreInstall", renderer, mappedInput), mode(Mode::SyncPluginHubCatalog) {}

void UnifiedStoreInstallActivity::onEnter() {
  CatalogActivity::onEnter();
  {
    RenderLock lock(*this);
    doneTitle.clear();
    state = State::CHECK_WIFI;
    statusMessage = tr(STR_CHECKING_WIFI);
  }
  requestUpdate();
  checkAndConnectWifi();
}

void UnifiedStoreInstallActivity::onExit() {
  // If Wi-Fi was brought up during install or catalog sync, tear it down and
  // defragment the C3 heap via a silent restart directly back to Apps -> Store.
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    Activity::onExit();
    WiFi.disconnect(false);
    delay(30);
    silentRestartToAppsStore();
    return;
  }
  Activity::onExit();
}

void UnifiedStoreInstallActivity::startBrowse() {
  lastErrorReason.clear();
  wifiDiagLine = formatWifiDiagLine();
  heapDiagLine.clear();

  if (mode == Mode::SyncPluginHubCatalog) {
    beginDownload("Syncing Plugin Hub... (" + wifiDiagLine + ")");
    requestUpdateAndWait();
    const auto result = syncPluginHubCatalog();
    wifiDiagLine = formatWifiDiagLine();
    heapDiagLine = formatHeapDiagLine();
    if (!lastErrorReason.empty()) {
      finishDownload(result, lastErrorReason);
    } else if (result == HttpDownloader::HTTP_ERROR && lastDownloadStatus > 0) {
      char detail[24];
      std::snprintf(detail, sizeof(detail), "HTTP %d", lastDownloadStatus);
      finishDownload(result, detail);
    } else {
      finishDownload(result);
    }
    return;
  }

  char initMsg[144];
  std::snprintf(initMsg, sizeof(initMsg), "%s - Preparing... (%s)", package.title.c_str(), wifiDiagLine.c_str());
  beginDownload(initMsg);
  requestUpdateAndWait();
  const auto result = installPackage();
  wifiDiagLine = formatWifiDiagLine();
  heapDiagLine = formatHeapDiagLine();
  if (!lastErrorReason.empty()) {
    finishDownload(result, lastErrorReason);
  } else if (result == HttpDownloader::HTTP_ERROR && lastDownloadStatus > 0) {
    char detail[24];
    std::snprintf(detail, sizeof(detail), "HTTP %d", lastDownloadStatus);
    finishDownload(result, detail);
  } else {
    finishDownload(result);
  }
}

HttpDownloader::DownloadError UnifiedStoreInstallActivity::syncPluginHubCatalog() {
  if (!Storage.exists("/.crosspoint") && !Storage.ensureDirectoryExists("/.crosspoint")) {
    LOG_ERR("STORE", "Unable to create /.crosspoint");
    lastErrorReason = "SD mkdir /.crosspoint failed";
    return HttpDownloader::FILE_ERROR;
  }

  const std::string staged = std::string(PLUGIN_HUB_CACHE_FILE) + ".new";
  if (Storage.exists(staged.c_str())) Storage.remove(staged.c_str());

  const auto err = downloadFile(PLUGIN_HUB_CATALOG_URL, staged);
  if (err != HttpDownloader::OK) {
    if (Storage.exists(staged.c_str())) Storage.remove(staged.c_str());
    return err;
  }

  // Constant-RAM (~3 KB) streaming validation directly from SD: zero full-DOM
  // JsonDocument and zero StorePackage vector allocation while Wi-Fi STA is up.
  size_t validCount = 0;
  std::string parseErr;
  if (!validatePluginHubCatalogFile(staged.c_str(), &validCount, &parseErr) || validCount == 0) {
    LOG_ERR("STORE", "Downloaded Plugin Hub catalog failed validation: %s (count=%u)", parseErr.c_str(),
            static_cast<unsigned>(validCount));
    lastErrorReason =
        !parseErr.empty() ? ("Catalog parse: " + parseErr) : (validCount == 0 ? "No compatible plugins" : "Invalid catalog JSON");
    Storage.remove(staged.c_str());
    return HttpDownloader::HTTP_ERROR;
  }

  if (!Storage.replaceFile(staged.c_str(), PLUGIN_HUB_CACHE_FILE)) {
    LOG_ERR("STORE", "Atomic swap failed for %s", PLUGIN_HUB_CACHE_FILE);
    lastErrorReason = "SD save failed";
    Storage.remove(staged.c_str());
    return HttpDownloader::FILE_ERROR;
  }

  LOG_INF("STORE", "Synced CrossPoint Plugin Hub catalog (%u plugins)", static_cast<unsigned>(validCount));
  return HttpDownloader::OK;
}

HttpDownloader::DownloadError UnifiedStoreInstallActivity::installPackage() {
  if (package.filesDeferredInHubCache) {
    StorePackage resolved;
    if (!findCachedPluginHubPackageById(package.id, resolved)) {
      LOG_ERR("STORE", "Deferred Plugin Hub entry not found in cache: %s", package.id.c_str());
      lastErrorReason = "Missing from cache - re-sync";
      return HttpDownloader::FILE_ERROR;
    }
    package = std::move(resolved);
  }

  if (!isSafeCatalogId(package.id) || !isSafeCatalogBaseUrl(package.baseUrl)) {
    LOG_ERR("STORE", "Rejected unsafe package metadata: %s", package.id.c_str());
    return HttpDownloader::FILE_ERROR;
  }

  const std::vector<std::string> files = resolvePackageFiles(package);
  if (files.empty()) {
    LOG_ERR("STORE", "Package has no files: %s", package.id.c_str());
    return HttpDownloader::FILE_ERROR;
  }
  for (const auto& rel : files) {
    if (!isSafeCatalogRelPath(rel)) {
      LOG_ERR("STORE", "Rejected unsafe package file: %s", rel.c_str());
      return HttpDownloader::FILE_ERROR;
    }
  }

  std::string targetDir;
  const bool isPlugin = (package.kind == StorePackageKind::CrossPointPlugin);
  if (isPlugin) {
    targetDir = PluginLocations::findPluginDirOnDisk(package.id.c_str());
    if (targetDir.empty()) {
      if ((!Storage.exists("/.crosspoint") && !Storage.ensureDirectoryExists("/.crosspoint")) ||
          (!Storage.exists(PluginLocations::ROOTS[0]) && !Storage.ensureDirectoryExists(PluginLocations::ROOTS[0]))) {
        LOG_ERR("STORE", "Unable to create plugin root %s", PluginLocations::ROOTS[0]);
        return HttpDownloader::FILE_ERROR;
      }
      targetDir = std::string(PluginLocations::ROOTS[0]) + "/" + package.id;
    }
  } else {
    if (!Storage.exists(xtapp::XTAPPS_DIR) && !Storage.ensureDirectoryExists(xtapp::XTAPPS_DIR)) {
      LOG_ERR("STORE", "Unable to create %s", xtapp::XTAPPS_DIR);
      return HttpDownloader::FILE_ERROR;
    }
    targetDir = std::string(xtapp::XTAPPS_DIR) + "/" + package.id;
  }

  const bool dirExisted = Storage.exists(targetDir.c_str());
  if (!dirExisted && !Storage.ensureDirectoryExists(targetDir.c_str())) {
    LOG_ERR("STORE", "Unable to create %s", targetDir.c_str());
    return HttpDownloader::FILE_ERROR;
  }

  cleanupStagedFiles(targetDir, files);

  const std::string base = (!package.baseUrl.empty() && package.baseUrl.back() == '/')
                               ? package.baseUrl
                               : (package.baseUrl + "/");
  const size_t totalFiles = files.size();
  for (size_t i = 0; i < totalFiles; ++i) {
    const std::string& rel = files[i];
    const std::string dest = targetDir + "/" + rel;
    const std::string staged = dest + ".new";
    if (!ensureParentDirForFile(dest)) {
      LOG_ERR("STORE", "Unable to create parent dir for %s", dest.c_str());
      cleanupStagedFiles(targetDir, files);
      if (!dirExisted) Storage.removeDir(targetDir.c_str());
      return HttpDownloader::FILE_ERROR;
    }

    char msg[96];
    std::snprintf(msg, sizeof(msg), "%s - Downloading %u/%u...", package.title.c_str(), static_cast<unsigned>(i + 1),
                  static_cast<unsigned>(totalFiles));
    {
      RenderLock lock(*this);
      statusMessage = msg;
      downloadProgress = i;
      downloadTotal = totalFiles;
    }
    requestUpdate(true);

    const std::string url = pluginhttp::escapeUrl(base + rel);
    const auto err = downloadFile(url, staged);
    if (err != HttpDownloader::OK) {
      LOG_ERR("STORE", "Failed downloading %s (%d)", url.c_str(), static_cast<int>(err));
      if (!lastDownloadErrorDetail.empty()) {
        lastErrorReason = rel + ": " + lastDownloadErrorDetail;
      } else {
        lastErrorReason = "Failed: " + rel;
      }
      cleanupStagedFiles(targetDir, files);
      if (!dirExisted) Storage.removeDir(targetDir.c_str());
      return err;
    }
  }

  const std::string markerPath = targetDir + "/" + PluginLocations::INSTALL_MARKER;
  if (isPlugin) {
    if (!Storage.writeFile(markerPath.c_str(), String("installing"))) {
      LOG_ERR("STORE", "Unable to write quarantine marker: %s", markerPath.c_str());
      cleanupStagedFiles(targetDir, files);
      if (!dirExisted) Storage.removeDir(targetDir.c_str());
      return HttpDownloader::FILE_ERROR;
    }
  }

  for (const auto& rel : files) {
    const std::string dest = targetDir + "/" + rel;
    const std::string staged = dest + ".new";
    if (!Storage.replaceFile(staged.c_str(), dest.c_str())) {
      LOG_ERR("STORE", "Atomic swap failed for %s", dest.c_str());
      cleanupStagedFiles(targetDir, files);
      return HttpDownloader::FILE_ERROR;
    }
  }

  if (isPlugin) {
    if (Storage.exists(markerPath.c_str()) && !Storage.remove(markerPath.c_str())) {
      LOG_ERR("STORE", "Unable to clear quarantine marker: %s", markerPath.c_str());
      return HttpDownloader::FILE_ERROR;
    }
    if (SETTINGS.pluginsEnabled == 0) {
      SETTINGS.pluginsEnabled = 1;
      SETTINGS.saveToFile();
    }
    pluginevents::refreshSubscriptions();
  } else {
    AppRegistry::instance().refreshXtApps();
  }

  LOG_INF("STORE", "Installed %s '%s' (%u files)", isPlugin ? "plugin" : "XTApp", package.id.c_str(),
          static_cast<unsigned>(totalFiles));
  return HttpDownloader::OK;
}

void UnifiedStoreInstallActivity::wifiSelectionCancelled() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  ActivityResult res;
  res.isCancelled = true;
  setResult(std::move(res));
  finish();
}

void UnifiedStoreInstallActivity::downloadFinished(const bool cancelled) {
  if (cancelled) {
    ActivityResult res;
    res.isCancelled = true;
    setResult(std::move(res));
    finish();
    return;
  }

  if (mode == Mode::SyncPluginHubCatalog) {
    // Return straight back to the Store tab with newly synced CrossPoint plugins populated.
    finish();
    return;
  }

  {
    RenderLock lock(*this);
    doneTitle = "Installed " + package.title + "!";
    state = State::DONE;
  }
  requestUpdate();
}

bool UnifiedStoreInstallActivity::handleCustomInput() {
  if (CatalogActivity::handleCustomInput()) return true;
  if (state != State::DONE) return false;

  int x = 0, y = 0;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(x, y)) {
    finish();
  }
  return true;
}

void UnifiedStoreInstallActivity::onBackButton() { finish(); }

void UnifiedStoreInstallActivity::drawFooter() {
  MappedInputManager::Labels labels;
  switch (state) {
    case State::DOWNLOADING:
      labels = mappedInput.mapLabels(tr(STR_CANCEL), "", "", "");
      break;
    case State::ERROR:
      labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_RETRY), "", "");
      break;
    case State::DONE:
      labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), "", "");
      break;
    default:
      labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
      break;
  }
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void UnifiedStoreInstallActivity::buildScreen(UiScreen& screen) {
  const char* header = (mode == Mode::SyncPluginHubCatalog) ? "Plugin Hub" : package.title.c_str();
  screenHeader(screen, header);

  if (state == State::ERROR) {
    if (mappedInput.hasTouch()) {
      catalogCenteredBlock(screen, {{tr(STR_ERROR_MSG), true},
                                    {errorMessage.c_str()},
                                    {wifiDiagLine.c_str()},
                                    {heapDiagLine.c_str()},
                                    {tr(STR_TAP_TO_RETRY)}});
    } else {
      catalogCenteredBlock(screen, {{tr(STR_ERROR_MSG), true},
                                    {errorMessage.c_str()},
                                    {wifiDiagLine.c_str()},
                                    {heapDiagLine.c_str()},
                                    {"Press Select to retry"}});
    }
    return;
  }

  if (buildStatusScreen(screen, true, mode == Mode::InstallPackage)) return;

  if (state == State::DONE) {
    catalogCenteredBlock(screen, {{doneTitle.c_str(), true}, {"Press Select to return."}});
  }
}

}  // namespace apps
