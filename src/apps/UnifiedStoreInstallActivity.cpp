#include "UnifiedStoreInstallActivity.h"

#include <Arduino.h>
#include <FontCacheManager.h>
#include <HalStorage.h>
#include <Logging.h>
#include <WiFi.h>

#include <cstdio>
#include <ctime>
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
#include "util/PowerEstimator.h"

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
                                                         StorePackage pkg, const ReturnTab returnTab)
    : CatalogActivity("UnifiedStoreInstall", renderer, mappedInput),
      mode(Mode::InstallPackage),
      returnTab(returnTab),
      package(std::move(pkg)) {}

UnifiedStoreInstallActivity::UnifiedStoreInstallActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                         const Mode mode, const ReturnTab returnTab)
    : CatalogActivity("UnifiedStoreInstall", renderer, mappedInput), mode(mode), returnTab(returnTab) {}

UnifiedStoreInstallActivity::UnifiedStoreInstallActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                         std::vector<StorePackage> batchPackages,
                                                         const ReturnTab returnTab)
    : CatalogActivity("UnifiedStoreInstall", renderer, mappedInput),
      mode(Mode::UpdateAllPackages),
      returnTab(returnTab),
      batchPackages(std::move(batchPackages)) {}

void UnifiedStoreInstallActivity::onEnter() {
  CatalogActivity::onEnter();
  {
    RenderLock lock(*this);
    doneTitle.clear();
    doneDetail.clear();
    state = State::CHECK_WIFI;
    statusMessage = tr(STR_CHECKING_WIFI);
  }
  requestUpdate();
  checkAndConnectWifi();
}

void UnifiedStoreInstallActivity::onExit() {
  // If Wi-Fi was brought up during install, update check, or catalog sync, tear
  // it down and defragment the C3 heap via a silent restart straight back to
  // the tab the user launched from (Installed vs Store).
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    Activity::onExit();
    WiFi.disconnect(false);
    delay(30);
    if (returnTab == ReturnTab::Installed) {
      silentRestartToApps();
    } else {
      silentRestartToAppsStore();
    }
    return;
  }
  Activity::onExit();
}

void UnifiedStoreInstallActivity::startBrowse() {
  lastErrorReason.clear();
  wifiDiagLine = formatWifiDiagLine();
  heapDiagLine.clear();

  auto reportResult = [this](const HttpDownloader::DownloadError result) {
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
  };

  if (mode == Mode::SyncPluginHubCatalog) {
    beginDownload("Syncing Plugin Hub... (" + wifiDiagLine + ")");
    requestUpdateAndWait();
    reportResult(syncPluginHubCatalog());
    return;
  }

  if (mode == Mode::CheckAppUpdates) {
    beginDownload("Checking CrossDeck app updates... (" + wifiDiagLine + ")");
    requestUpdateAndWait();
    reportResult(checkAppUpdates());
    return;
  }

  if (mode == Mode::UpdateAllPackages) {
    const size_t remaining =
        (batchResumeIndex < batchPackages.size()) ? (batchPackages.size() - batchResumeIndex) : 0;
    char initMsg[144];
    std::snprintf(initMsg, sizeof(initMsg), "Updating %u app%s... (%s)", static_cast<unsigned>(remaining),
                  remaining == 1 ? "" : "s", wifiDiagLine.c_str());
    beginDownload(initMsg);
    requestUpdateAndWait();
    reportResult(updateAllPackages());
    return;
  }

  char initMsg[144];
  std::snprintf(initMsg, sizeof(initMsg), "%s - Preparing... (%s)", package.title.c_str(), wifiDiagLine.c_str());
  beginDownload(initMsg);
  requestUpdateAndWait();
  reportResult(installPackage());
}

HttpDownloader::DownloadError UnifiedStoreInstallActivity::checkAppUpdates() {
  checkedUpdateCount = 0;
  checkedInstalledCount = 0;
  checkedUpdatablePackages.clear();

  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }

  CrossDeckCatalogCache fetched;
  std::string fetchErr;
  if (!fetchCrossDeckCatalogVersions(fetched, &fetchErr)) {
    lastDownloadStatus = HttpDownloader::lastStatus();
    if (!fetchErr.empty()) {
      lastErrorReason = fetchErr;
    } else if (!HttpDownloader::lastErrorDetail().empty()) {
      lastErrorReason = HttpDownloader::lastErrorDetail();
    } else {
      lastErrorReason = "Update check failed";
    }
    LOG_ERR("STORE", "CrossDeck app update check failed: %s", lastErrorReason.c_str());
    return HttpDownloader::HTTP_ERROR;
  }

  auto curated = curatedCrossDeckPackages();
  applyCrossDeckCatalogVersions(curated, fetched);

  auto& reg = AppRegistry::instance();
  reg.refreshXtApps();
  const auto allApps = reg.allApps();
  for (const AppDescriptor* d : allApps) {
    if (!d || d->source != AppSource::XtApp) continue;
    const xtapp::XtAppManifest* m = reg.findXtManifest(d->id);
    if (!m) continue;
    ++checkedInstalledCount;
    const std::string remoteVer = remoteVersionForApp(fetched, m->id);
    if (!remoteVer.empty() && isVersionNewer(m->version, remoteVer)) {
      ++checkedUpdateCount;
      for (const auto& pkg : curated) {
        if (pkg.id == m->id) {
          checkedUpdatablePackages.push_back(pkg);
          break;
        }
      }
    }
  }

  LOG_INF("STORE", "CrossDeck app update check complete: %u update(s) across %u installed XTApp(s)",
          static_cast<unsigned>(checkedUpdateCount), static_cast<unsigned>(checkedInstalledCount));
  return HttpDownloader::OK;
}

HttpDownloader::DownloadError UnifiedStoreInstallActivity::syncPluginHubCatalog() {
  if (!Storage.exists("/.crosspoint") && !Storage.ensureDirectoryExists("/.crosspoint")) {
    LOG_ERR("STORE", "Unable to create /.crosspoint");
    lastErrorReason = "SD mkdir /.crosspoint failed";
    return HttpDownloader::FILE_ERROR;
  }

  // 1. Refresh CrossDeck app version catalog (compact SD cache at /.crosspoint/crossdeck_catalog_cache.json).
  {
    {
      RenderLock lock(*this);
      statusMessage = "Checking CrossDeck app updates...";
    }
    requestUpdate(true);

    const std::string cdRaw = std::string(CROSSDECK_CATALOG_CACHE_FILE) + ".raw";
    if (Storage.exists(cdRaw.c_str())) Storage.remove(cdRaw.c_str());

    const auto cdErr = downloadFile(CROSSDECK_CATALOG_URL, cdRaw);
    if (cdErr == HttpDownloader::ABORTED) {
      if (Storage.exists(cdRaw.c_str())) Storage.remove(cdRaw.c_str());
      return HttpDownloader::ABORTED;
    }
    if (cdErr == HttpDownloader::OK) {
      CrossDeckCatalogCache parsed;
      std::string cdParseErr;
      if (parseCrossDeckCatalogVersionsFile(cdRaw.c_str(), parsed, &cdParseErr) && !parsed.entries.empty()) {
        const std::time_t now = std::time(nullptr);
        parsed.updatedAt = (now > 0) ? static_cast<uint64_t>(now) : 0;
        if (saveCrossDeckCatalogVersions(parsed)) {
          LOG_INF("STORE", "Synced CrossDeck catalog versions (%u apps)",
                  static_cast<unsigned>(parsed.entries.size()));
        }
      } else {
        LOG_ERR("STORE", "CrossDeck catalog parse failed: %s", cdParseErr.c_str());
      }
    } else {
      LOG_ERR("STORE", "CrossDeck catalog fetch failed (%d): %s", static_cast<int>(cdErr),
              lastDownloadErrorDetail.c_str());
    }
    if (Storage.exists(cdRaw.c_str())) Storage.remove(cdRaw.c_str());
  }

  // 2. Sync CrossPoint Plugin Hub catalog.
  {
    RenderLock lock(*this);
    statusMessage = "Syncing Plugin Hub... (" + wifiDiagLine + ")";
  }
  requestUpdate(true);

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
  return installSinglePackage(package, package.title);
}

HttpDownloader::DownloadError UnifiedStoreInstallActivity::updateAllPackages() {
  if (batchPackages.empty()) {
    lastErrorReason = "No apps to update";
    return HttpDownloader::FILE_ERROR;
  }

  const size_t total = batchPackages.size();
  for (size_t i = batchResumeIndex; i < total; ++i) {
    char prefix[80];
    std::snprintf(prefix, sizeof(prefix), "[%u/%u] %s", static_cast<unsigned>(i + 1), static_cast<unsigned>(total),
                  batchPackages[i].title.c_str());
    lastErrorReason.clear();
    const auto err = installSinglePackage(batchPackages[i], prefix);
    if (err == HttpDownloader::ABORTED) {
      return HttpDownloader::ABORTED;
    }
    if (err != HttpDownloader::OK) {
      const std::string detail = !lastErrorReason.empty()
                                     ? lastErrorReason
                                     : (!lastDownloadErrorDetail.empty() ? lastDownloadErrorDetail : "Download failed");
      if (batchUpdatedCount > 0) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "Updated %u/%u; %s: %s", static_cast<unsigned>(batchUpdatedCount),
                      static_cast<unsigned>(total), batchPackages[i].title.c_str(), detail.c_str());
        lastErrorReason = buf;
      } else {
        lastErrorReason = batchPackages[i].title + ": " + detail;
      }
      return err;
    }
    ++batchUpdatedCount;
    batchResumeIndex = i + 1;
  }
  return HttpDownloader::OK;
}

HttpDownloader::DownloadError UnifiedStoreInstallActivity::installSinglePackage(StorePackage& pkg,
                                                                                const std::string& progressTitle) {
  if (pkg.filesDeferredInHubCache) {
    StorePackage resolved;
    if (!findCachedPluginHubPackageById(pkg.id, resolved)) {
      LOG_ERR("STORE", "Deferred Plugin Hub entry not found in cache: %s", pkg.id.c_str());
      lastErrorReason = "Missing from cache - re-sync";
      return HttpDownloader::FILE_ERROR;
    }
    pkg = std::move(resolved);
  }

  if (!isSafeCatalogId(pkg.id) || !isSafeCatalogBaseUrl(pkg.baseUrl)) {
    LOG_ERR("STORE", "Rejected unsafe package metadata: %s", pkg.id.c_str());
    return HttpDownloader::FILE_ERROR;
  }

  const std::vector<std::string> files = resolvePackageFiles(pkg);
  if (files.empty()) {
    LOG_ERR("STORE", "Package has no files: %s", pkg.id.c_str());
    return HttpDownloader::FILE_ERROR;
  }
  const bool isPlugin = (pkg.kind == StorePackageKind::CrossPointPlugin);
  for (const auto& rel : files) {
    if (!isSafeCatalogRelPath(rel)) {
      LOG_ERR("STORE", "Rejected unsafe package file: %s", rel.c_str());
      return HttpDownloader::FILE_ERROR;
    }
    // Never allow an XTApp update package to overwrite user data under <appDir>/files/.
    if (!isPlugin && (rel == "files" || rel.rfind("files/", 0) == 0)) {
      LOG_ERR("STORE", "Rejected XTApp package file targeting user files/: %s", rel.c_str());
      return HttpDownloader::FILE_ERROR;
    }
  }

  std::string targetDir;
  if (isPlugin) {
    targetDir = PluginLocations::findPluginDirOnDisk(pkg.id.c_str());
    if (targetDir.empty()) {
      if ((!Storage.exists("/.crosspoint") && !Storage.ensureDirectoryExists("/.crosspoint")) ||
          (!Storage.exists(PluginLocations::ROOTS[0]) && !Storage.ensureDirectoryExists(PluginLocations::ROOTS[0]))) {
        LOG_ERR("STORE", "Unable to create plugin root %s", PluginLocations::ROOTS[0]);
        return HttpDownloader::FILE_ERROR;
      }
      targetDir = std::string(PluginLocations::ROOTS[0]) + "/" + pkg.id;
    }
  } else {
    // Preserve existing install location (/xtapps/<id> or /.xtapps/<id>) during in-place updates
    // so user data under <appDir>/files/ is untouched.
    xtapp::XtAppManifest existing;
    if (xtapp::findAppById(pkg.id, existing) && !existing.rootDir.empty()) {
      targetDir = existing.rootDir;
    } else {
      if (!Storage.exists(xtapp::XTAPPS_DIR) && !Storage.ensureDirectoryExists(xtapp::XTAPPS_DIR)) {
        LOG_ERR("STORE", "Unable to create %s", xtapp::XTAPPS_DIR);
        return HttpDownloader::FILE_ERROR;
      }
      targetDir = std::string(xtapp::XTAPPS_DIR) + "/" + pkg.id;
    }
  }

  const bool dirExisted = Storage.exists(targetDir.c_str());
  wasUpdate = dirExisted;
  if (!dirExisted && !Storage.ensureDirectoryExists(targetDir.c_str())) {
    LOG_ERR("STORE", "Unable to create %s", targetDir.c_str());
    return HttpDownloader::FILE_ERROR;
  }

  cleanupStagedFiles(targetDir, files);

  const std::string base = (!pkg.baseUrl.empty() && pkg.baseUrl.back() == '/') ? pkg.baseUrl : (pkg.baseUrl + "/");
  const size_t totalFiles = files.size();
  PowerEstimator powerEst;
  powerEst.reset(static_cast<uint32_t>(millis()));
  powerEst.sampleNow();
  uint64_t totalDlMs = 0;
  uint64_t totalDlBytes = 0;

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

    powerEst.sampleNow();
    char msg[144];
    int pos = std::snprintf(msg, sizeof(msg), "%s - %u/%u", progressTitle.c_str(), static_cast<unsigned>(i + 1),
                            static_cast<unsigned>(totalFiles));
    if (i > 0 && totalDlMs > 0 && pos > 0 && static_cast<size_t>(pos) < sizeof(msg)) {
      const uint64_t remSec = (totalDlMs * (totalFiles - i) + (i * 500ULL)) / (i * 1000ULL);
      char speedBuf[24] = {};
      if (totalDlBytes > 0) {
        const uint64_t kbps = (totalDlBytes * 1000ULL + (totalDlMs * 512ULL)) / (totalDlMs * 1024ULL);
        if (kbps > 0) {
          std::snprintf(speedBuf, sizeof(speedBuf), "%llu KB/s", static_cast<unsigned long long>(kbps));
        }
      }
      PowerEstimator::Estimate battEst;
      char battBuf[24] = {};
      const bool hasBatt = powerEst.estimateForRemainingSec(remSec, battEst) &&
                           PowerEstimator::formatCost(battEst.estPctTenths, battBuf, sizeof(battBuf)) > 0;
      if (speedBuf[0] && hasBatt) {
        std::snprintf(msg + pos, sizeof(msg) - static_cast<size_t>(pos), " (%s · %s)", speedBuf, battBuf);
      } else if (speedBuf[0]) {
        std::snprintf(msg + pos, sizeof(msg) - static_cast<size_t>(pos), " (%s)", speedBuf);
      } else if (hasBatt) {
        std::snprintf(msg + pos, sizeof(msg) - static_cast<size_t>(pos), " (%s)", battBuf);
      }
    } else if (pos > 0 && static_cast<size_t>(pos) + 3 < sizeof(msg)) {
      std::snprintf(msg + pos, sizeof(msg) - static_cast<size_t>(pos), "...");
    }
    {
      RenderLock lock(*this);
      statusMessage = msg;
      downloadProgress = i;
      downloadTotal = totalFiles;
    }
    requestUpdate(true);

    const std::string url = pluginhttp::escapeUrl(base + rel);
    const unsigned long fileStartMs = millis();
    const auto err = downloadFile(url, staged);
    const unsigned long fileMs = millis() - fileStartMs;
    totalDlMs += (fileMs > 0) ? fileMs : 1UL;
    totalDlBytes += downloadProgress;
    powerEst.sampleNow();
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
    // Invalidate stale compiled .luac bytecode caches so updated .lua scripts recompile fresh
    // while strictly preserving user data under <targetDir>/files/.
    const size_t purged = invalidateXtAppBytecodeCaches(targetDir, files);
    if (purged > 0) {
      LOG_INF("STORE", "Invalidated %u stale .luac cache(s) for '%s'", static_cast<unsigned>(purged), pkg.id.c_str());
    }
    AppRegistry::instance().refreshXtApps();
  }

  LOG_INF("STORE", "Installed %s '%s' (%u files)", isPlugin ? "plugin" : "XTApp", pkg.id.c_str(),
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

  if (mode == Mode::CheckAppUpdates) {
    RenderLock lock(*this);
    if (!checkedUpdatablePackages.empty()) {
      const size_t n = checkedUpdatablePackages.size();
      char buf[48];
      std::snprintf(buf, sizeof(buf), "%u update%s ready", static_cast<unsigned>(n), n == 1 ? "" : "s");
      doneTitle = buf;
      doneDetail.clear();
      const size_t show = std::min<size_t>(n, 3u);
      for (size_t i = 0; i < show; ++i) {
        if (i > 0) doneDetail += ", ";
        doneDetail += checkedUpdatablePackages[i].title;
        if (n == 1 && !checkedUpdatablePackages[i].version.empty()) {
          doneDetail += " (" + checkedUpdatablePackages[i].version + ")";
        }
      }
      if (n > show) {
        char more[16];
        std::snprintf(more, sizeof(more), " +%u more", static_cast<unsigned>(n - show));
        doneDetail += more;
      }
    } else if (checkedUpdateCount > 0) {
      char buf[48];
      std::snprintf(buf, sizeof(buf), "%u update%s available", static_cast<unsigned>(checkedUpdateCount),
                    checkedUpdateCount == 1 ? "" : "s");
      doneTitle = buf;
      doneDetail = "Return to Installed tab to update.";
    } else {
      doneTitle = "All installed apps are up to date";
      if (checkedInstalledCount > 0) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "Checked %u installed app%s.", static_cast<unsigned>(checkedInstalledCount),
                      checkedInstalledCount == 1 ? "" : "s");
        doneDetail = buf;
      } else {
        doneDetail = "No XTApps installed yet.";
      }
    }
    state = State::DONE;
    requestUpdate();
    return;
  }

  if (mode == Mode::UpdateAllPackages) {
    RenderLock lock(*this);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "Updated %u app%s!", static_cast<unsigned>(batchUpdatedCount),
                  batchUpdatedCount == 1 ? "" : "s");
    doneTitle = buf;
    doneDetail = "Saved app files preserved.";
    state = State::DONE;
    requestUpdate();
    return;
  }

  {
    RenderLock lock(*this);
    doneTitle = std::string(wasUpdate ? "Updated " : "Installed ") + package.title + "!";
    doneDetail.clear();
    state = State::DONE;
  }
  requestUpdate();
}

bool UnifiedStoreInstallActivity::handleCustomInput() {
  if (CatalogActivity::handleCustomInput()) return true;
  if (state != State::DONE) return false;

  int x = 0, y = 0;
  const bool back = mappedInput.wasReleased(MappedInputManager::Button::Back);
  const bool confirm = mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(x, y);

  if (mode == Mode::CheckAppUpdates && !checkedUpdatablePackages.empty()) {
    if (confirm) {
      // Install immediately over the already-connected Wi-Fi (no reboot or second Wi-Fi join).
      batchPackages = std::move(checkedUpdatablePackages);
      checkedUpdatablePackages.clear();
      batchResumeIndex = 0;
      batchUpdatedCount = 0;
      mode = Mode::UpdateAllPackages;
      startBrowse();
      return true;
    }
    if (back) {
      finish();
    }
    return true;
  }

  if (back || confirm) {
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
      if (mode == Mode::CheckAppUpdates && !checkedUpdatablePackages.empty()) {
        labels = mappedInput.mapLabels("Later", checkedUpdatablePackages.size() == 1 ? "Update Now" : "Update All", "",
                                       "");
      } else {
        labels = mappedInput.mapLabels(tr(STR_BACK), "Done", "", "");
      }
      break;
    default:
      labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
      break;
  }
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void UnifiedStoreInstallActivity::buildScreen(UiScreen& screen) {
  const char* header = package.title.c_str();
  if (mode == Mode::SyncPluginHubCatalog) {
    header = "Store Sync";
  } else if (mode == Mode::CheckAppUpdates) {
    header = "App Updates";
  } else if (mode == Mode::UpdateAllPackages) {
    header = tr(STR_UPDATE_ALL);
  }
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

  if (buildStatusScreen(screen, true, mode == Mode::InstallPackage || mode == Mode::UpdateAllPackages)) return;

  if (state == State::DONE) {
    const char* actionHint = (mode == Mode::CheckAppUpdates && !checkedUpdatablePackages.empty())
                                 ? "Press Select to update now · Back for later"
                                 : "Press Select to return.";
    if (!doneDetail.empty()) {
      catalogCenteredBlock(screen, {{doneTitle.c_str(), true}, {doneDetail.c_str()}, {actionHint}});
    } else {
      catalogCenteredBlock(screen, {{doneTitle.c_str(), true}, {actionHint}});
    }
  }
}

}  // namespace apps
