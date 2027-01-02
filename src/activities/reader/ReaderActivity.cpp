#include "ReaderActivity.h"

#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <KOReaderCredentialStore.h>
#include <KOReaderDocumentId.h>
#include <LibraryBuilder.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "EpubReaderActivity.h"
#include "ReaderUtils.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "VisualFileReaderActivity.h"
#include "XtcReaderActivity.h"
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "sync/ReadingSessionLog.h"
#include "util/LitePdf.h"
#include "util/PluginEvents.h"
#include "util/ReaderDispatch.h"

ReaderActivity::ReaderActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput,
                               std::string bookPath, const bool allowFastInitialRefresh)
    : Activity(name, renderer, mappedInput), bookPath(std::move(bookPath)) {
  if (allowFastInitialRefresh) {
    const int refreshFrequency = SETTINGS.getEffectiveRefreshFrequency();
    pagesUntilFullRefresh = refreshFrequency > 1 ? refreshFrequency : 2;
  }
}

namespace {

// Build a readable cached TXT path for a PDF so book titles, TOC, and status bar
// show the real PDF filename while keeping collision-free per-path hashing and
// automatic re-extraction when the source PDF's byte size changes.
bool preparePdfTextCache(GfxRenderer& renderer, const std::string& pdfPath, std::string& outTxtPath,
                         std::string* outError) {
  std::string base = litepdf::cacheTxtPathForPdf(pdfPath);
  if (base.size() > 4 && base.compare(base.size() - 4, 4, ".txt") == 0) {
    base.resize(base.size() - 4);
  }
  const std::string cacheDir = base;
  std::string stem = FsHelpers::getFileNameWithoutExtension(pdfPath);
  char cleanStem[64] = {};
  FsHelpers::sanitizePathComponentForFat32(stem.empty() ? "document" : stem.c_str(), cleanStem, sizeof(cleanStem));
  if (cleanStem[0] == '\0') {
    std::snprintf(cleanStem, sizeof(cleanStem), "document");
  }
  outTxtPath = cacheDir + "/" + cleanStem + ".txt";
  const std::string sizeMarkerPath = cacheDir + "/size.txt";

  size_t pdfSize = 0;
  {
    HalFile f;
    if (Storage.openFileForRead("PDF", pdfPath, f)) {
      pdfSize = f.size();
      f.close();
    }
  }
  const std::string expectedSize = std::to_string(pdfSize);

  if (Storage.exists(outTxtPath.c_str()) && Storage.exists(sizeMarkerPath.c_str())) {
    const String saved = Storage.readFile(sizeMarkerPath.c_str());
    if (saved == expectedSize.c_str()) {
      return true;
    }
  }

  Storage.ensureDirectoryExists("/.crosspoint");
  Storage.ensureDirectoryExists("/.crosspoint/pdf_cache");
  Storage.ensureDirectoryExists(cacheDir.c_str());

  GUI.drawPopup(renderer, tr(STR_INDEXING));
  bool ok = false;
  {
    GfxRenderer::FrameBufferLoan loan(renderer);
    ok = litepdf::extractTextToFile(pdfPath, outTxtPath, outError);
  }
  if (ok) {
    Storage.writeFile(sizeMarkerPath.c_str(), String(expectedSize.c_str()));
  }
  return ok;
}

}  // namespace

std::unique_ptr<ReaderActivity> ReaderActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                       std::string path, const bool allowFastInitialRefresh) {
  // ActivityManager requires heap ownership; each branch allocates exactly one screen-lifetime object.
  std::unique_ptr<ReaderActivity> activity;
  const auto target = reader_dispatch::resolveReaderForPath(path, SETTINGS.readerPreferences());

  switch (target) {
    case reader_dispatch::ReaderTarget::CrossPointXtc:
      activity = makeUniqueNoThrow<XtcReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
      break;

    case reader_dispatch::ReaderTarget::FileReaderVisual:
    case reader_dispatch::ReaderTarget::FileReaderPdfImages:
      activity =
          makeUniqueNoThrow<VisualFileReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
      break;

    case reader_dispatch::ReaderTarget::FileReaderPdfAuto:
    case reader_dispatch::ReaderTarget::FileReaderPdfText: {
      const litepdf::PdfInspection inspection = litepdf::inspectPdf(path);
      const bool preferText =
          (inspection.kind == litepdf::PdfKind::Text) ||
          (target == reader_dispatch::ReaderTarget::FileReaderPdfText &&
           inspection.kind != litepdf::PdfKind::Encrypted && inspection.kind != litepdf::PdfKind::Invalid);
      if (preferText) {
        std::string txtPath;
        std::string extractErr;
        if (preparePdfTextCache(renderer, path, txtPath, &extractErr)) {
          activity =
              makeUniqueNoThrow<EpubReaderActivity>(renderer, mappedInput, std::move(txtPath), /*allowFast=*/false);
          break;
        }
        LOG_ERR("READER", "PDF text extraction failed for %s: %s", path.c_str(), extractErr.c_str());
      }
      // Scanned image PDFs (or clean failure dialogs for encrypted/vector PDFs) route to VisualFileReader.
      activity =
          makeUniqueNoThrow<VisualFileReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
      break;
    }

    case reader_dispatch::ReaderTarget::FileReaderTextCode:
    case reader_dispatch::ReaderTarget::CrossPointEpub:
    case reader_dispatch::ReaderTarget::CrossPointImageViewer:
    default:
      activity = makeUniqueNoThrow<EpubReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
      break;
  }

  if (!activity) {
    LOG_ERR("READER", "OOM: reader activity");
  }
  return activity;
}

void ReaderActivity::applyInitialOrientation() { ReaderUtils::applyOrientation(renderer, SETTINGS.orientation); }

void ReaderActivity::disableFastInitialRefresh() { pagesUntilFullRefresh = 0; }

void ReaderActivity::notePageTurn(const bool forward, const bool succeeded) {
  RenderLock lock(*this);
  readerSession.noteTurn(forward, succeeded);
}

void ReaderActivity::onEnter() {
  Activity::onEnter();

  // Heap ledger for field crash reports: free vs largest block distinguishes a
  // leak (free falls) from fragmentation (free stable, largest collapses).
  LOG_INF("MEM", "reader enter: free=%u max_block=%u", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

  if (!Storage.exists(bookPath.c_str())) {
    LOG_ERR("READER", "File does not exist: %s", bookPath.c_str());
    showLoadFailureMessage(tr(STR_FILE_OPEN_FAILED));
    return;
  }

  // Clear remembered book after opening it
  if (!APP_STATE.openEpubPath.empty()) {
    APP_STATE.openEpubPath.clear();
    APP_STATE.saveToFile();
  }

  {
    RenderLock lock;
    sdFontSystem.ensureLoaded(renderer);
  }
  applyInitialOrientation();

  if (!loadBook()) {
    loadFailed = true;
    if (!handleLoadFailure()) {
      showLoadFailureMessage(tr(STR_FILE_OPEN_FAILED));
    }
    return;
  }

  requestUpdate();
}

void ReaderActivity::showLoadFailureMessage(const char* message) {
  loadFailed = true;
  const char* options[1] = {tr(STR_OK_BUTTON)};
  loadFailurePopup.showMessage("", message ? message : tr(STR_FILE_OPEN_FAILED), options, 1, 0,
                               [this](const int) { finish(); });
  requestUpdate();
}

bool ReaderActivity::handleLoadFailureLoop() {
  if (loadFailurePopup.isActive()) {
    loadFailurePopup.handleInput(mappedInput, [this] { requestUpdate(); });
    if (!loadFailurePopup.isActive() && loadFailed) {
      finish();
    }
    return true;
  }
  if (loadFailed) {
    finish();
    return true;
  }
  return false;
}

void ReaderActivity::rememberBookOnceRendered() {
  if (bookRemembered || !pageRendered.load(std::memory_order_acquire)) return;
  bookRemembered = true;
  APP_STATE.openEpubPath = bookPath;
  APP_STATE.saveToFile();
  if (library::isLibraryBookFile(bookPath)) {
    RECENT_BOOKS.addBook(bookPath, getBookTitle(), getBookAuthor(), getBookThumbBmpPath());
  }
  const pluginevents::Var openVars[] = {{"book", bookPath.c_str()}};
  pluginevents::emit(pluginevents::Event::ReaderOpen, openVars, 1);
}

void ReaderActivity::onExit() {
  Activity::onExit();

  // The first page can finish rendering after the last reader loop.
  rememberBookOnceRendered();

  // Keep rebuildable font buffers from pinning the heap between reading sessions.
  if (auto* fontCache = renderer.getFontCacheManager()) {
    fontCache->releaseSdFontCaches();
  }

  LOG_INF("MEM", "reader exit: free=%u max_block=%u", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

  // Flush BEFORE the ReaderExit event: the session's final progress must be
  // durable before a subscriber can act on the exit notification.
  flushReaderSession();

  if (pluginevents::anySubscriber(pluginevents::Event::ReaderExit)) {
    const ScreenshotInfo info = getScreenshotInfo();
    char percent[8];
    char endPercent[8];
    snprintf(percent, sizeof(percent), "%d", info.progressPercent);
    snprintf(endPercent, sizeof(endPercent), "%d", info.endProgressPercent);
    const pluginevents::Var vars[] = {{"book", bookPath.c_str()}, {"percent", percent}, {"end_percent", endPercent}};
    pluginevents::emit(pluginevents::Event::ReaderExit, vars, 3);
  }

  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  APP_STATE.readerActivityLoadCount = 0;
  APP_STATE.saveToFile();

  endOfBookOptions.reset();
  endOfBookOptionsReady.store(false, std::memory_order_release);
}

void ReaderActivity::prepareForSleep() { flushReaderSession(); }

void ReaderActivity::flushReaderSession() {
  if (!readerSession.isEmitWorthy()) {
    readerSession.reset();
    return;
  }

  // The history uses the id progress sync uses, so the server files a session under the same book.
  // Plugins always receive the binary id; hash the file only when one of the two needs it.
  const bool subscribed = pluginevents::anySubscriber(pluginevents::Event::ReaderSession);
  const bool binaryMatch = KOREADER_STORE.getMatchMethod() == DocumentMatchMethod::BINARY;
  const std::string document = (subscribed || binaryMatch) ? KOReaderDocumentId::calculate(bookPath) : std::string();
  readingSessionLog::append(binaryMatch ? document : KOReaderDocumentId::calculateFromFilename(bookPath), bookPath,
                            getBookTitle(), readerSession.startTime(), readerSession.startFromChip(),
                            readerSession.durationSeconds(), readerSession.startProgressBp(),
                            readerSession.endProgressBp(), readerSession.pagesRead(), readerSession.wordsRead());

  const bool validDocument =
      document.size() == 32 && std::all_of(document.begin(), document.end(), [](const unsigned char c) {
        return std::isdigit(c) || (c >= 'a' && c <= 'f');
      });
  if (subscribed && validDocument) {
    char startTime[24];
    char endTime[24];
    char duration[16];
    char startProgress[8];
    char endProgress[8];
    snprintf(startTime, sizeof(startTime), "%lld", static_cast<long long>(readerSession.startTime()));
    snprintf(endTime, sizeof(endTime), "%lld", static_cast<long long>(readerSession.endTime()));
    snprintf(duration, sizeof(duration), "%lu", static_cast<unsigned long>(readerSession.durationSeconds()));
    snprintf(startProgress, sizeof(startProgress), "%u", readerSession.startProgressBp());
    snprintf(endProgress, sizeof(endProgress), "%u", readerSession.endProgressBp());
    const pluginevents::Var vars[] = {{"book", bookPath.c_str()},       {"document", document.c_str()},
                                      {"start_time", startTime},        {"end_time", endTime},
                                      {"duration_seconds", duration},   {"start_progress_bp", startProgress},
                                      {"end_progress_bp", endProgress}, {"progress_scale", "10000"}};
    pluginevents::emit(pluginevents::Event::ReaderSession, vars, 8);
  }
  readerSession.reset();
}

bool ReaderActivity::handleBackNavigation() {
  return ReaderUtils::handleBackNavigation(mappedInput, activityManager, bookPath.c_str(),
                                           {this, [](void* ctx) { static_cast<ReaderActivity*>(ctx)->onGoHome(); }});
}

void ReaderActivity::clearEndOfBookOptionsIfNeeded() {
  if (isAtEndOfBook() || !endOfBookOptionsReady.load(std::memory_order_acquire)) return;

  RenderLock lock(*this);
  endOfBookOptionsReady.store(false, std::memory_order_release);
  endOfBookOptions.reset();
}

bool ReaderActivity::endOfBookMenuActive() const {
  return isAtEndOfBook() && endOfBookOptionsReady.load(std::memory_order_acquire) && endOfBookOptions->menuActive();
}

bool ReaderActivity::handleEndOfBookMenu(const bool suppressConfirmRelease) {
  if (suppressConfirmRelease || !endOfBookMenuActive()) {
    return false;
  }

  std::string openPath;
  switch (endOfBookOptions->handleMenuInput(mappedInput, &openPath)) {
    case EndOfBookOptions::Action::OpenBook:
      onOpenFromEndOfBook(openPath);
      activityManager.goToReader(openPath);
      return true;
    case EndOfBookOptions::Action::GoHome:
      onGoHome();
      return true;
    case EndOfBookOptions::Action::LastPage:
      if (onReturnFromEndOfBook()) {
        requestUpdate();
      } else {
        finish();
      }
      return true;
    case EndOfBookOptions::Action::Redraw:
      requestUpdate();
      return true;
    case EndOfBookOptions::Action::None:
      return false;
  }

  return false;
}

bool ReaderActivity::handleEndOfBookPageTurn(const bool prevTriggered, const bool nextTriggered) {
  if (!isAtEndOfBook()) return false;

  if (endOfBookOptionsReady.load(std::memory_order_acquire) && endOfBookOptions->menuActive()) {
    return true;
  }
  if (nextTriggered) {
    onGoHome();
  } else if (prevTriggered) {
    if (onReturnFromEndOfBook()) {
      requestUpdate();
    } else {
      finish();
    }
  }
  return true;
}

void ReaderActivity::loop() {
  if (handleLoadFailureLoop()) return;
  rememberBookOnceRendered();
  clearEndOfBookOptionsIfNeeded();
  if (handleEndOfBookMenu()) return;
  if (handleFormatInput()) return;
  if (handleBackNavigation()) return;

  const auto touch = ReaderUtils::detectTouchPageTurn(renderer, mappedInput);
  auto [prevTriggered, nextTriggered, fromTilt] = ReaderUtils::detectPageTurn(mappedInput);
  prevTriggered = prevTriggered || touch.prev;
  nextTriggered = nextTriggered || touch.next;
  if (!prevTriggered && !nextTriggered) return;
  if (reversePageTurnButtons()) {
    std::swap(prevTriggered, nextTriggered);
  }
  if (handleEndOfBookPageTurn(prevTriggered, nextTriggered)) return;

  const unsigned long heldMs = (touch.prev || touch.next) ? touch.heldMs : mappedInput.getHeldTime();
  const bool skip =
      !fromTilt && SETTINGS.longPressButtonBehavior == SETTINGS.CHAPTER_SKIP && heldMs >= ReaderUtils::SKIP_HOLD_MS;

  const bool changed = skip ? skipPages(prevTriggered ? -10 : 10) : pageTurn(!prevTriggered);
  // A skip is navigation, not reading: it never counts toward session dwell.
  notePageTurn(!skip && !prevTriggered, changed);
  if (changed && (touch.prev || touch.next)) haptic_feedback::touchAction(skip);
  requestUpdate();
}

void ReaderActivity::render(RenderLock&&) {
  if (loadFailurePopup.isActive()) {
    renderer.clearScreen();
    loadFailurePopup.processRender(renderer, mappedInput);
    return;
  }
  if (isAtEndOfBook()) {
    if (!endOfBookOptions) {
      endOfBookOptions = makeUniqueNoThrow<EndOfBookOptions>(renderer);
      if (!endOfBookOptions) LOG_ERR("READER", "OOM: EndOfBookOptions");
    }
    renderer.clearScreen();
    if (endOfBookOptions) {
      endOfBookOptions->loadOnce(bookPath);
      if (endOfBookOptions->chapterMode()) {
        chapterend::Stats stats;
        if (prepareChapterEndStats(stats)) endOfBookOptions->setChapterStats(stats);
        endOfBookOptions->setContinueReversed(endedWithReversedTurns());
      }
      // Release-publish AFTER loadOnce() so the main task's acquire load can't
      // observe an object whose names/selector are still being populated.
      endOfBookOptionsReady.store(true, std::memory_order_release);
      endOfBookOptions->render(renderer, mappedInput);
    }
    renderer.displayBuffer();
    onEndOfBookRendered();
    markPageRendered();
    bool fromChip = false;
    const int64_t epoch = readingSessionLog::clockNow(&fromChip);
    readerSession.onRenderComplete(millis(), epoch, fromChip, getProgressBasisPoints());
    return;
  }

  renderBook();
  bool fromChip = false;
  const int64_t epoch = readingSessionLog::clockNow(&fromChip);
  readerSession.onRenderComplete(millis(), epoch, fromChip, getProgressBasisPoints(), getCurrentPageWordCount());
}

bool ReaderActivity::handleForcedRefresh() {
  {
    RenderLock lock(*this);
    pagesUntilFullRefresh = 1;
    forcedRefreshPending = true;
  }
  requestUpdate();
  return true;
}
