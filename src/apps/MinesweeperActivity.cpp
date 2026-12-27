#include "MinesweeperActivity.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalStorage.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "GridNav.h"

#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace apps {
namespace {

constexpr int OUTER_X = 34;
constexpr const char* BEST_TIMES_FILE = "/.crossink/minesweeper_best.json";
constexpr unsigned long FLAG_HOLD_MS = 320;

uint32_t randomSeed() {
#ifndef SIMULATOR
  return esp_random() ^ static_cast<uint32_t>(millis());
#else
  return static_cast<uint32_t>(std::rand()) ^ static_cast<uint32_t>(millis() + 1337);
#endif
}

}  // namespace

void MinesweeperActivity::onEnter() {
  Activity::onEnter();
  loadBestTimes();
  startNewGame(minesweeper::Difficulty::Easy);
  requestUpdate();
}

void MinesweeperActivity::startNewGame(const minesweeper::Difficulty diff) {
  RenderLock lock(*this);
  game.reset(diff);
  curX = game.width() / 2;
  curY = game.height() / 2;
  flagMode = false;
  startMs = 0;
  finalSec = 0;
  confirmHeld = false;
  confirmHoldConsumed = false;
}

void MinesweeperActivity::loadBestTimes() {
  bestSec[0] = bestSec[1] = bestSec[2] = 0;
  std::string raw;
  if (!Storage.readFileToString("MINE", BEST_TIMES_FILE, 256, raw) || raw.empty()) return;
  unsigned e = 0, m = 0, h = 0;
  if (std::sscanf(raw.c_str(), "{\"easy\":%u,\"medium\":%u,\"hard\":%u}", &e, &m, &h) == 3) {
    bestSec[0] = e;
    bestSec[1] = m;
    bestSec[2] = h;
  }
}

void MinesweeperActivity::saveBestTimeIfRecord(const uint32_t elapsedSec) {
  const int idx = static_cast<int>(game.getDifficulty());
  if (idx < 0 || idx > 2) return;
  uint32_t snapshot[3];
  {
    RenderLock lock(*this);
    if (bestSec[idx] != 0 && elapsedSec >= bestSec[idx]) return;
    bestSec[idx] = std::max<uint32_t>(1, elapsedSec);
    snapshot[0] = bestSec[0];
    snapshot[1] = bestSec[1];
    snapshot[2] = bestSec[2];
  }

  Storage.ensureDirectoryExists("/.crossink");
  char buf[96];
  std::snprintf(buf, sizeof(buf), "{\"easy\":%u,\"medium\":%u,\"hard\":%u}", static_cast<unsigned>(snapshot[0]),
                static_cast<unsigned>(snapshot[1]), static_cast<unsigned>(snapshot[2]));
  Storage.writeFile(BEST_TIMES_FILE, String(buf));
}

void MinesweeperActivity::loop() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    finishAfterBackPress();
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  const bool up = mappedInput.wasPressed(navUp);
  const bool down = mappedInput.wasPressed(navDown);
  const bool left = mappedInput.wasPressed(navLeft);
  const bool right = mappedInput.wasPressed(navRight);
  if (up || down || left || right) {
    {
      RenderLock lock(*this);
      if (up) {
        if (curY == -1) {
          curY = game.height() - 1;
          curX = (curX == 0) ? 0 : (game.width() - 1);
        } else if (curY == 0 && curX == 0) {
          curY = -1;
          curX = 1;
        } else {
          GridNav::stepUp(curX, curY, game.width(), game.height());
        }
      } else if (down) {
        if (curY == -1) {
          curY = 0;
          curX = (curX == 0) ? 0 : (game.width() / 2);
        } else if (curY == game.height() - 1 && curX == game.width() - 1) {
          curY = -1;
          curX = 0;
        } else {
          GridNav::stepDown(curX, curY, game.width(), game.height());
        }
      } else if (left) {
        if (curY == -1) {
          if (curX == 1) {
            curX = 0;
          } else {
            curY = game.height() - 1;
            curX = game.width() - 1;
          }
        } else if (curX == 0 && curY == 0) {
          curY = -1;
          curX = 1;
        } else {
          GridNav::stepLeft(curX, curY, game.width(), game.height());
        }
      } else {
        if (curY == -1) {
          if (curX == 0) {
            curX = 1;
          } else {
            curY = 0;
            curX = 0;
          }
        } else if (curX == game.width() - 1 && curY == game.height() - 1) {
          curY = -1;
          curX = 0;
        } else {
          GridNav::stepRight(curX, curY, game.width(), game.height());
        }
      }
    }
    requestUpdate();
    return;
  }

  // Handle Confirm: tap = Reveal/Chord (or Flag in flagMode); hold >= 320ms = quick Flag!
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    if (curY == -1) {
      if (curX == 0) {
        RenderLock lock(*this);
        flagMode = !flagMode;
      } else {
        const int nextDiff = (static_cast<int>(game.getDifficulty()) + 1) % 3;
        startNewGame(static_cast<minesweeper::Difficulty>(nextDiff));
      }
      requestUpdate();
      return;
    }
    if (game.getStatus() == minesweeper::Status::Won || game.getStatus() == minesweeper::Status::Lost) {
      startNewGame(game.getDifficulty());
      requestUpdate();
      return;
    }
    confirmHeld = true;
    confirmHoldConsumed = false;
    confirmDownMs = millis();
  }

  if (confirmHeld && !confirmHoldConsumed && mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
    if (millis() - confirmDownMs >= FLAG_HOLD_MS) {
      confirmHoldConsumed = true;
      bool changed = false;
      if (curY >= 0) {
        RenderLock lock(*this);
        changed = game.toggleFlag(curX, curY);
      }
      if (changed) requestUpdate();
    }
  }

  if (confirmHeld && !mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
    const bool wasHold = confirmHoldConsumed;
    confirmHeld = false;
    confirmHoldConsumed = false;
    if (!wasHold && curY >= 0) {
      if (flagMode) {
        bool changed = false;
        {
          RenderLock lock(*this);
          changed = game.toggleFlag(curX, curY);
        }
        if (changed) requestUpdate();
      } else {
        bool changed = false;
        bool wonNow = false;
        uint32_t wonSec = 0;
        {
          RenderLock lock(*this);
          const bool wasReady = (game.getStatus() == minesweeper::Status::Ready);
          if (game.reveal(curX, curY, randomSeed())) {
            changed = true;
            if (wasReady) startMs = millis();
            if (game.getStatus() == minesweeper::Status::Won || game.getStatus() == minesweeper::Status::Lost) {
              finalSec = startMs ? static_cast<uint32_t>((millis() - startMs) / 1000) : 0;
              if (game.getStatus() == minesweeper::Status::Won) {
                wonNow = true;
                wonSec = finalSec;
              }
            }
          }
        }
        if (wonNow) saveBestTimeIfRecord(wonSec);
        if (changed) requestUpdate();
      }
    }
  }
}

void MinesweeperActivity::render(RenderLock&&) {
  renderer.clearScreen(0xFF);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "Minesweeper", true, EpdFontFamily::BOLD);
  char statBuf[48];
  const uint32_t elapsed =
      (game.getStatus() == minesweeper::Status::Playing && startMs > 0)
          ? static_cast<uint32_t>((millis() - startMs) / 1000)
          : finalSec;
  const uint32_t best = bestSec[static_cast<int>(game.getDifficulty())];
  if (best > 0) {
    std::snprintf(statBuf, sizeof(statBuf), "Mines %d · %lus (Best %lus)", game.minesRemaining(),
                  static_cast<unsigned long>(elapsed), static_cast<unsigned long>(best));
  } else {
    std::snprintf(statBuf, sizeof(statBuf), "Mines %d · %lus", game.minesRemaining(),
                  static_cast<unsigned long>(elapsed));
  }
  const int sw = renderer.getTextWidth(SMALL_FONT_ID, statBuf);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - sw, headerY + 6, statBuf, true);

  // Top 2-button toolbar: [Mode: REVEAL/FLAG]  [Size: 9x9/12x12/12x16]
  const int barY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  const int barH = 34;
  const int btnGap = 10;
  const int btnW = (contentW - btnGap) / 2;

  for (int b = 0; b < 2; ++b) {
    const int bx = safe.x + OUTER_X + b * (btnW + btnGap);
    const bool sel = (curY == -1 && curX == b);
    const bool fg = efficientui::drawSelectableKey(renderer, bx, barY, btnW, barH, 8, sel, 1);
    char lbl[32];
    if (b == 0) {
      std::snprintf(lbl, sizeof(lbl), "Tool: %s", flagMode ? "FLAG" : "REVEAL");
    } else {
      std::snprintf(lbl, sizeof(lbl), "New Grid: %s", minesweeper::Game::difficultyLabel(game.getDifficulty()));
    }
    const int lw = renderer.getTextWidth(SMALL_FONT_ID, lbl, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, bx + (btnW - lw) / 2, barY + 8, lbl, fg, EpdFontFamily::BOLD);
  }

  // Status banner if won or lost
  int boardTop = barY + barH + 12;
  if (game.getStatus() == minesweeper::Status::Won || game.getStatus() == minesweeper::Status::Lost) {
    const char* msg = (game.getStatus() == minesweeper::Status::Won) ? "YOU CLEARED THE BOARD! Press Select for New"
                                                                     : "BOOM! Mine hit — Press Select for New";
    const int mw = renderer.getTextWidth(SMALL_FONT_ID, msg, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, safe.x + std::max(OUTER_X, (safe.width - mw) / 2), boardTop, msg, true,
                      EpdFontFamily::BOLD);
    boardTop += renderer.getLineHeight(SMALL_FONT_ID) + 10;
  }

  const int boardBottom = safe.y + safe.height - metrics.buttonHintsHeight - 30;
  const int availH = std::max(200, boardBottom - boardTop);
  const int cellSz = std::min(contentW / game.width(), availH / game.height());
  const int boardW = cellSz * game.width();
  const int boardH = cellSz * game.height();
  const int bx0 = safe.x + (safe.width - boardW) / 2;
  const int by0 = boardTop + std::max(0, (availH - boardH) / 2);

  renderer.drawRect(bx0 - 1, by0 - 1, boardW + 2, boardH + 2, true);

  const int fontId = (cellSz >= 38) ? UI_12_FONT_ID : UI_10_FONT_ID;
  const int fontH = renderer.getLineHeight(fontId);

  for (int y = 0; y < game.height(); ++y) {
    for (int x = 0; x < game.width(); ++x) {
      const auto& c = game.at(x, y);
      const int cx = bx0 + x * cellSz;
      const int cy = by0 + y * cellSz;
      const bool sel = (curY == y && curX == x);

      bool fg = true;
      if (sel) {
        if (efficientui::enabled()) {
          renderer.drawRect(cx, cy, cellSz, cellSz, 4, true);
        } else {
          renderer.fillRect(cx + 1, cy + 1, cellSz - 2, cellSz - 2, true);
          fg = false;
        }
      } else if (!c.revealed) {
        // Unrevealed tile: light crisp raised hatch frame
        renderer.drawRect(cx, cy, cellSz, cellSz, true);
        renderer.drawRect(cx + 3, cy + 3, cellSz - 6, cellSz - 6, true);
      } else {
        renderer.drawRect(cx, cy, cellSz, cellSz, true);
      }
      if (c.flagged && !c.revealed) {
        const int tw = renderer.getTextWidth(fontId, "F", EpdFontFamily::BOLD);
        renderer.drawText(fontId, cx + (cellSz - tw) / 2, cy + (cellSz - fontH) / 2, "F", fg, EpdFontFamily::BOLD);
      } else if (c.revealed && c.mine) {
        const int r = std::max(4, cellSz / 4);
        renderer.fillRoundedRect(cx + cellSz / 2 - r, cy + cellSz / 2 - r, r * 2, r * 2, r,
                                 fg ? Color::Black : Color::White);
      } else if (c.revealed && c.adj > 0) {
        char num[4];
        std::snprintf(num, sizeof(num), "%u", static_cast<unsigned>(c.adj));
        const int tw = renderer.getTextWidth(fontId, num, EpdFontFamily::BOLD);
        renderer.drawText(fontId, cx + (cellSz - tw) / 2, cy + (cellSz - fontH) / 2, num, fg, EpdFontFamily::BOLD);
      }
    }
  }

  const char* tip = "Tap Select: Reveal/Chord · Hold Select: Flag";
  const int tw = renderer.getTextWidth(SMALL_FONT_ID, tip);
  renderer.drawText(SMALL_FONT_ID, safe.x + (safe.width - tw) / 2, safe.y + safe.height - metrics.buttonHintsHeight - 24,
                    tip, true);

  const auto hints = mappedInput.mapDirectionalMenuHints("Back", flagMode ? "Flag" : "Reveal", "Up", "Down", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace apps
