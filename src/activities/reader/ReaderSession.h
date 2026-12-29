#pragma once

#include <cstdint>

// Fixed-scalar active-reading summary. The owner reports turn outcomes before
// render and completed pages after render; no allocation or I/O occurs here.
class ReaderSession {
 public:
  // A page counts once it was on screen this long; longer dwells are capped (idle device).
  static constexpr uint32_t MIN_DWELL_SECONDS = 2;
  static constexpr uint32_t MAX_DWELL_SECONDS = 1800;

  void noteTurn(bool forward, bool succeeded);
  // epochFromChip: sessionEpoch came from the clock chip rather than the trusted clock.
  // pageWords: words visible on the page that just rendered (0 for image/manga pages).
  void onRenderComplete(uint32_t monotonicMs, int64_t sessionEpoch, bool epochFromChip, int progressBp,
                        uint16_t pageWords = 0);
  void reset();

  bool isEmitWorthy() const { return startEpoch > 0 && duration >= 10 && endTime() > startEpoch; }
  int64_t startTime() const { return startEpoch; }
  bool startFromChip() const { return startChip; }
  int64_t endTime() const { return startEpoch > 0 ? startEpoch + duration : 0; }
  uint32_t durationSeconds() const { return duration; }
  uint16_t startProgressBp() const { return startProgress; }
  uint16_t endProgressBp() const { return endProgress; }
  // Pages whose dwell counted: each one was on screen long enough to be read.
  uint16_t pagesRead() const { return pages; }
  // Words on counted pages (EPUB/TXT text pages; 0 for image-only pages).
  uint32_t wordsRead() const { return words; }

 private:
  static uint16_t clampProgress(int progressBp);

  int64_t anchorEpoch = 0;
  int64_t startEpoch = 0;
  uint32_t anchorMs = 0;
  uint32_t duration = 0;
  uint32_t words = 0;
  uint16_t anchorProgress = 0;
  uint16_t startProgress = 0;
  uint16_t endProgress = 0;
  uint16_t pages = 0;
  uint16_t anchorWords = 0;
  bool anchorChip = false;
  bool startChip = false;
  bool hasAnchor = false;
  bool pendingForward = false;
};
