#include "TicTacToeActivity.h"

#include <GfxRenderer.h>

#include <cstdio>

#include "GridNav.h"
#include "P2pGameGuards.h"

#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace apps {

void TicTacToeActivity::startNewMatch(const bool resetScores) {
  game.reset();
  curX = 1;
  curY = 1;
  scoreCounted = false;
  peerStatusNote = nullptr;
  if (resetScores) {
    scoreX = scoreO = scoreDraw = 0;
  }
  screen = Screen::Playing;
  dirty = true;
}

void TicTacToeActivity::recordOutcomeIfEnded() {
  if (scoreCounted || game.getStatus() == 0) return;
  scoreCounted = true;
  if (game.getStatus() == 1) scoreX++;
  else if (game.getStatus() == 2) scoreO++;
  else if (game.getStatus() == 3) scoreDraw++;
}

bool TicTacToeActivity::isLocalTurn() const {
  if (playMode == p2p::PlayMode::PassAndPlay) return true;
  return game.currentTurn() == localPlayer;
}

void TicTacToeActivity::onEnter() {
  Activity::onEnter();
  screen = Screen::ModePicker;
  modeCursor = 0;
  dirty = true;
  requestUpdate();
}

void TicTacToeActivity::onExit() {
  link.end();
  Activity::onExit();
}

void TicTacToeActivity::loop() {
  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  const bool back = mappedInput.wasReleased(MappedInputManager::Button::Back);
  const bool confirm = mappedInput.wasReleased(MappedInputManager::Button::Confirm);
  const bool up = mappedInput.wasPressed(navUp);
  const bool down = mappedInput.wasPressed(navDown);
  const bool left = mappedInput.wasPressed(navLeft);
  const bool right = mappedInput.wasPressed(navRight);

  if (screen == Screen::ModePicker && back) {
    finish();
    return;
  }

  if (screen == Screen::P2pLobby || (screen == Screen::Playing && playMode == p2p::PlayMode::EspNowP2p)) {
    link.poll(static_cast<uint32_t>(millis()));
    if (link.consumeStateChanged()) dirty = true;
    if (screen == Screen::P2pLobby && !link.hasPendingInvite() && link.isConnected()) {
      RenderLock lock(*this);
      localPlayer = link.isHost() ? 1 : 2;
      startNewMatch(true);
    } else if (screen == Screen::Playing) {
      if (link.state() == p2p::LinkState::Error && peerStatusNote == nullptr) {
        RenderLock lock(*this);
        peerStatusNote = (link.failure() == p2p::LinkFailure::DeliveryFailed)
                             ? "Peer unreachable — press Menu"
                             : "Connection lost — press Menu";
        dirty = true;
      }
      p2p::Packet pkt;
      while (link.popIncoming(pkt)) {
        RenderLock lock(*this);
        const auto mt = static_cast<p2p::MsgType>(pkt.type);
        if (mt == p2p::MsgType::Move && pkt.payloadLen >= 1 &&
            p2p::canAcceptTurnBasedMove(screen == Screen::Playing, game.getStatus() != 0, isLocalTurn())) {
          if (pkt.payload[0] < 9 && game.play(pkt.payload[0])) {
            recordOutcomeIfEnded();
            dirty = true;
          }
        } else if (mt == p2p::MsgType::Resign) {
          peerStatusNote = "Peer left the match — press Menu";
          dirty = true;
        } else if (mt == p2p::MsgType::Rematch) {
          if (p2p::canAcceptRematch(game.getStatus() != 0) && peerStatusNote == nullptr) startNewMatch(false);
        }
      }
    }
  }

  if (back || confirm || up || down || left || right) {
    RenderLock lock(*this);
    if (screen == Screen::ModePicker) {
      if (up) {
        modeCursor = (modeCursor + 2) % 3;
        dirty = true;
      } else if (down) {
        modeCursor = (modeCursor + 1) % 3;
        dirty = true;
      } else if (confirm) {
        playMode = static_cast<p2p::PlayMode>(modeCursor);
        if (playMode == p2p::PlayMode::EspNowP2p) {
          link.setRequirePairingConfirm(true);
          link.begin(p2p::GameId::TicTacToe);
          screen = Screen::P2pLobby;
          dirty = true;
        } else {
          localPlayer = 1;
          startNewMatch(true);
        }
      }
    } else if (screen == Screen::P2pLobby) {
      if (link.hasPendingInvite()) {
        if (confirm) {
          if (link.acceptPendingInvite()) {
            localPlayer = link.isHost() ? 1 : 2;
            startNewMatch(true);
          }
          dirty = true;
        } else if (back) {
          link.declinePendingInvite();
          dirty = true;
        }
      } else if (back) {
        link.end();
        screen = Screen::ModePicker;
        dirty = true;
      }
    } else {
      if (back) {
        link.end();
        screen = Screen::ModePicker;
        dirty = true;
      } else if (up) {
        GridNav::stepUp(curX, curY, 3, 3);
        dirty = true;
      } else if (down) {
        GridNav::stepDown(curX, curY, 3, 3);
        dirty = true;
      } else if (left) {
        GridNav::stepLeft(curX, curY, 3, 3);
        dirty = true;
      } else if (right) {
        GridNav::stepRight(curX, curY, 3, 3);
        dirty = true;
      } else if (confirm) {
        if (playMode == p2p::PlayMode::EspNowP2p && peerStatusNote != nullptr) {
        } else if (game.getStatus() != 0) {
          if (playMode == p2p::PlayMode::EspNowP2p) link.sendControl(p2p::MsgType::Rematch);
          startNewMatch(false);
        } else if (isLocalTurn()) {
          const int idx = curY * 3 + curX;
          if (game.play(idx)) {
            recordOutcomeIfEnded();
            if (playMode == p2p::PlayMode::EspNowP2p) {
              const uint8_t b = static_cast<uint8_t>(idx);
              link.sendMove(&b, 1);
            } else if (playMode == p2p::PlayMode::SoloCpu && game.getStatus() == 0) {
              const int aiIdx = game.bestMove(2);
              if (aiIdx >= 0) {
                game.play(aiIdx);
                recordOutcomeIfEnded();
              }
            }
            dirty = true;
          }
        }
      }
    }
  }

  if (dirty) {
    dirty = false;
    requestUpdate();
  }
}

void TicTacToeActivity::render(RenderLock&&) {
  renderer.clearScreen();
  if (screen == Screen::ModePicker) {
    p2p::drawModePickerScreen(renderer, mappedInput, "Tic-Tac-Toe", "Solo · Pass & Play · P2P", modeCursor);
    renderer.displayBuffer();
    return;
  }
  if (screen == Screen::P2pLobby) {
    p2p::drawP2pLobbyScreen(renderer, mappedInput, "Tic-Tac-Toe", link);
    renderer.displayBuffer();
    return;
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();

  char sub[48];
  if (playMode == p2p::PlayMode::SoloCpu) {
    std::snprintf(sub, sizeof(sub), "You: X  ·  CPU: O");
  } else if (playMode == p2p::PlayMode::PassAndPlay) {
    std::snprintf(sub, sizeof(sub), "Pass & Play");
  } else {
    char pid[16];
    link.formatPeerShort(pid, sizeof(pid));
    std::snprintf(sub, sizeof(sub), "P2P X3-%s · You: %c", pid, localPlayer == 1 ? 'X' : 'O');
  }
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, "Tic-Tac-Toe", sub);

  // Score pill strip
  char scoreBuf[64];
  std::snprintf(scoreBuf, sizeof(scoreBuf), "X: %d   ·   Draw: %d   ·   O: %d", scoreX, scoreDraw, scoreO);
  const int topY = metrics.topPadding + metrics.headerHeight + 14;
  renderer.drawCenteredText(UI_10_FONT_ID, topY, scoreBuf, true, EpdFontFamily::BOLD);

  // Large centered 3x3 grid
  const int gridSz = 360;
  const int cellSz = gridSz / 3;
  const int gx = (w - gridSz) / 2;
  const int gy = topY + 42;

  renderer.drawRoundedRect(gx - 4, gy - 4, gridSz + 8, gridSz + 8, 2, 10, true);
  for (int i = 1; i < 3; ++i) {
    renderer.drawLine(gx + i * cellSz, gy, gx + i * cellSz, gy + gridSz, 3, true);
    renderer.drawLine(gx, gy + i * cellSz, gx + gridSz, gy + i * cellSz, 3, true);
  }

  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      const int idx = r * 3 + c;
      const int cx = gx + c * cellSz;
      const int cy = gy + r * cellSz;
      const bool sel = (r == curY && c == curX && game.getStatus() == 0);
      bool fg = true;
      if (sel) {
        if (efficientui::enabled()) {
          renderer.drawRect(cx + 6, cy + 6, cellSz - 12, cellSz - 12, 4, true);
        } else {
          renderer.fillRoundedRect(cx + 6, cy + 6, cellSz - 12, cellSz - 12, 8, Color::Black);
          fg = false;
        }
      }
      const uint8_t v = game.at(idx);
      const int pad = 26;
      if (v == 1) {
        // Bold X
        renderer.drawLine(cx + pad, cy + pad, cx + cellSz - pad, cy + cellSz - pad, 6, fg);
        renderer.drawLine(cx + cellSz - pad, cy + pad, cx + pad, cy + cellSz - pad, 6, fg);
      } else if (v == 2) {
        // Bold O (ring)
        const int d = cellSz - pad * 2;
        renderer.drawRoundedRect(cx + pad, cy + pad, d, d, 5, d / 2, fg);
      }
    }
  }

  // Winning strike-through line
  if (game.getWinLine().won) {
    const uint8_t a = game.getWinLine().cells[0];
    const uint8_t b = game.getWinLine().cells[2];
    const int x1 = gx + (a % 3) * cellSz + cellSz / 2;
    const int y1 = gy + (a / 3) * cellSz + cellSz / 2;
    const int x2 = gx + (b % 3) * cellSz + cellSz / 2;
    const int y2 = gy + (b / 3) * cellSz + cellSz / 2;
    renderer.drawLine(x1, y1, x2, y2, 6, true);
  }

  // Status banner below board
  const int bannerY = gy + gridSz + 26;
  const char* msg = "";
  if (peerStatusNote != nullptr) msg = peerStatusNote;
  else if (game.getStatus() == 1) msg = "X Wins! Press Select for rematch";
  else if (game.getStatus() == 2) msg = "O Wins! Press Select for rematch";
  else if (game.getStatus() == 3) msg = "Draw! Press Select for rematch";
  else if (!isLocalTurn()) msg = "Waiting for peer's move...";
  else msg = (game.currentTurn() == 1) ? "X to move — Select to place" : "O to move — Select to place";
  renderer.drawCenteredText(UI_10_FONT_ID, bannerY, msg, true, EpdFontFamily::BOLD);

  const auto hints =
      mappedInput.mapDirectionalMenuHints("Menu", game.getStatus() ? "Rematch" : "Place", "Up", "Down", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace apps
