#include "ChessActivity.h"

#include <GfxRenderer.h>

#include <cstdio>
#include <cstring>

#include "GridNav.h"
#include "P2pGameGuards.h"

#include "components/UITheme.h"
#include "fontIds.h"

namespace apps {

void ChessActivity::startNewMatchLocked() {
  pos.resetStart();
  selectedSq = -1;
  promoTo = -1;
  promoChoice = 5;
  std::memset(legalDestMask, 0, sizeof(legalDestMask));
  lastFrom = -1;
  lastTo = -1;
  cachedStatus = chess::Status::Playing;
  peerDisconnected = false;
  lastMoveText = "New game — White to move";
  const bool flip = (playMode == p2p::PlayMode::EspNowP2p && !localIsWhite);
  curX = flip ? 3 : 4;
  curY = (localIsWhite || flip) ? 6 : 1;
  screen = Screen::Playing;
  dirty = true;
}

bool ChessActivity::isLocalTurn() const {
  if (playMode == p2p::PlayMode::PassAndPlay) return true;
  return pos.whiteToMove == localIsWhite;
}

void ChessActivity::refreshSelectedMoves() {
  std::memset(legalDestMask, 0, sizeof(legalDestMask));
  if (selectedSq < 0) return;
  chess::Move moves[128];
  const int n = pos.generateLegalMoves(moves);
  for (int i = 0; i < n; ++i) {
    if (moves[i].from == selectedSq) {
      legalDestMask[moves[i].to] = true;
    }
  }
}

void ChessActivity::commitMoveLocked(const chess::Move& m, const bool sendOverP2p) {
  if (m.from >= 64 || m.to >= 64) return;
  const int8_t mover = pos.sq[m.from];
  if (!pos.makeMove(m)) return;

  lastFrom = m.from;
  lastTo = m.to;
  selectedSq = -1;
  promoTo = -1;
  promoChoice = 5;
  std::memset(legalDestMask, 0, sizeof(legalDestMask));
  cachedStatus = pos.getStatus();

  char f[3], t[3];
  chess::formatSquare(m.from, f);
  chess::formatSquare(m.to, t);
  char buf[40];
  if (chess::Position::absType(mover) == 1 && (m.to / 8 == 0 || m.to / 8 == 7)) {
    const uint8_t pr = (m.promo >= 2 && m.promo <= 5) ? m.promo : 5;
    std::snprintf(buf, sizeof(buf), "Last: P %s-%s=%c", f, t, chess::pieceLetter(static_cast<int8_t>(pr)));
  } else {
    std::snprintf(buf, sizeof(buf), "Last: %c %s-%s", chess::pieceLetter(mover), f, t);
  }
  lastMoveText = buf;

  if (sendOverP2p && playMode == p2p::PlayMode::EspNowP2p) {
    uint8_t payload[3] = {m.from, m.to, m.promo};
    link.sendMove(payload, 3);
  }
  dirty = true;
}

void ChessActivity::commitMove(const chess::Move& m, const bool sendOverP2p) {
  if (m.from >= 64 || m.to >= 64) return;
  RenderLock lock(*this);
  commitMoveLocked(m, sendOverP2p);
}

void ChessActivity::playLocalAndCpuMove(const chess::Move& m) {
  commitMove(m, true);
  if (playMode == p2p::PlayMode::SoloCpu && !chess::isGameOver(cachedStatus)) {
    chess::Move aiMove{};
    if (pos.findBestMove(aiMove, 2)) {
      commitMove(aiMove, false);
    }
  }
}

void ChessActivity::drawPiece(const int cx, const int cy, const int8_t piece, const bool onSelected) const {
  if (piece == chess::EMPTY) return;
  const bool whitePiece = chess::Position::isWhite(piece);
  const int r = 19;
  if (whitePiece) {
    renderer.fillRoundedRect(cx - r, cy - r, r * 2, r * 2, r, Color::White);
    renderer.drawRoundedRect(cx - r, cy - r, r * 2, r * 2, onSelected ? 3 : 2, r, true);
  } else {
    renderer.fillRoundedRect(cx - r, cy - r, r * 2, r * 2, r, Color::Black);
    renderer.drawRoundedRect(cx - r + 2, cy - r + 2, (r - 2) * 2, (r - 2) * 2, 1, r - 2, false);
  }
  char txt[2] = {chess::pieceLetter(piece), '\0'};
  const int tw = renderer.getTextWidth(UI_12_FONT_ID, txt, EpdFontFamily::BOLD);
  const int th = renderer.getLineHeight(UI_12_FONT_ID);
  renderer.drawText(UI_12_FONT_ID, cx - tw / 2, cy - th / 2 + 1, txt, whitePiece, EpdFontFamily::BOLD);
}

void ChessActivity::onEnter() {
  Activity::onEnter();
  screen = Screen::ModePicker;
  modeCursor = 0;
  dirty = true;
  requestUpdate();
}

void ChessActivity::onExit() {
  link.end();
  Activity::onExit();
}

void ChessActivity::loop() {
  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (playMode == p2p::PlayMode::EspNowP2p && screen != Screen::ModePicker) {
    link.poll(static_cast<uint32_t>(millis()));
    if (link.consumeStateChanged()) dirty = true;
    if (screen == Screen::P2pLobby && link.isConnected()) {
      RenderLock lock(*this);
      localIsWhite = link.isHost();
      startNewMatchLocked();
    } else if (screen == Screen::Playing && link.state() == p2p::LinkState::Error && !peerDisconnected) {
      RenderLock lock(*this);
      peerDisconnected = true;
      promoTo = -1;
      lastMoveText = (link.failure() == p2p::LinkFailure::DeliveryFailed)
                         ? "Peer unreachable — press Menu"
                         : "Connection lost — press Menu";
      dirty = true;
    } else if (screen == Screen::Playing && link.isConnected()) {
      p2p::Packet pkt;
      while (link.popIncoming(pkt)) {
        RenderLock lock(*this);
        const bool ended = chess::isGameOver(cachedStatus);
        const auto mt = static_cast<p2p::MsgType>(pkt.type);
        if (mt == p2p::MsgType::Move && pkt.payloadLen >= 3 &&
            p2p::canAcceptTurnBasedMove(screen == Screen::Playing, ended || peerDisconnected, isLocalTurn())) {
          commitMoveLocked({pkt.payload[0], pkt.payload[1], pkt.payload[2]}, false);
        } else if (mt == p2p::MsgType::Resign) {
          peerDisconnected = true;
          promoTo = -1;
          lastMoveText = "Peer left the match — press Menu";
          dirty = true;
        } else if (mt == p2p::MsgType::Rematch) {
          if (p2p::canAcceptRematch(ended) && !peerDisconnected) startNewMatchLocked();
        }
      }
    }
  }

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

  chess::Move pendingMove{};
  bool hasPendingMove = false;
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
          link.begin(p2p::GameId::Chess);
          screen = Screen::P2pLobby;
          dirty = true;
        } else {
          localIsWhite = true;
          startNewMatchLocked();
        }
      }
    } else if (screen == Screen::P2pLobby) {
      if (link.hasPendingInvite()) {
        if (confirm) {
          if (link.acceptPendingInvite()) {
            localIsWhite = link.isHost();
            startNewMatchLocked();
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
      const bool ended = chess::isGameOver(cachedStatus);
      if (promoTo >= 0) {
        if (back) {
          promoTo = -1;
          promoChoice = 5;
          dirty = true;
        } else if (left || up) {
          promoChoice = (promoChoice == 5) ? 2 : static_cast<uint8_t>(promoChoice + 1);
          dirty = true;
        } else if (right || down) {
          promoChoice = (promoChoice == 2) ? 5 : static_cast<uint8_t>(promoChoice - 1);
          dirty = true;
        } else if (confirm) {
          pendingMove = {static_cast<uint8_t>(selectedSq), static_cast<uint8_t>(promoTo), promoChoice};
          hasPendingMove = true;
        }
      } else if (back) {
        if (selectedSq >= 0) {
          selectedSq = -1;
          std::memset(legalDestMask, 0, sizeof(legalDestMask));
        } else {
          link.end();
          screen = Screen::ModePicker;
        }
        dirty = true;
      } else if (peerDisconnected) {
        // Stay until Back returns to Menu.
      } else if (ended) {
        if (confirm) {
          if (playMode == p2p::PlayMode::EspNowP2p) link.sendControl(p2p::MsgType::Rematch);
          startNewMatchLocked();
        }
      } else if (up) {
        GridNav::stepUp(curX, curY, 8, 8);
        dirty = true;
      } else if (down) {
        GridNav::stepDown(curX, curY, 8, 8);
        dirty = true;
      } else if (left) {
        GridNav::stepLeft(curX, curY, 8, 8);
        dirty = true;
      } else if (right) {
        GridNav::stepRight(curX, curY, 8, 8);
        dirty = true;
      } else if (confirm && isLocalTurn()) {
        const bool flip = (playMode == p2p::PlayMode::EspNowP2p && !localIsWhite);
        const int br = flip ? (7 - curY) : curY;
        const int bc = flip ? (7 - curX) : curX;
        const int sqIdx = br * 8 + bc;

        if (selectedSq >= 0 && legalDestMask[sqIdx]) {
          const int8_t mover = pos.sq[selectedSq];
          if (chess::Position::absType(mover) == 1 && (br == 0 || br == 7)) {
            promoTo = sqIdx;
            promoChoice = 5;
            dirty = true;
          } else {
            pendingMove = {static_cast<uint8_t>(selectedSq), static_cast<uint8_t>(sqIdx), 0};
            hasPendingMove = true;
          }
        } else if (sqIdx == selectedSq) {
          selectedSq = -1;
          std::memset(legalDestMask, 0, sizeof(legalDestMask));
          dirty = true;
        } else {
          const int8_t p = pos.sq[sqIdx];
          if (p != chess::EMPTY && chess::Position::isWhite(p) == pos.whiteToMove) {
            selectedSq = sqIdx;
            refreshSelectedMoves();
            dirty = true;
          }
        }
      }
    }
  }
  if (hasPendingMove) {
    playLocalAndCpuMove(pendingMove);
  }

  if (dirty) {
    dirty = false;
    requestUpdate();
  }
}

void ChessActivity::render(RenderLock&&) {
  renderer.clearScreen();
  if (screen == Screen::ModePicker) {
    p2p::drawModePickerScreen(renderer, mappedInput, "Chess", "2-Ply AI · Pass & Play · P2P", modeCursor);
    renderer.displayBuffer();
    return;
  }
  if (screen == Screen::P2pLobby) {
    p2p::drawP2pLobbyScreen(renderer, mappedInput, "Chess", link);
    renderer.displayBuffer();
    return;
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();

  char sub[48];
  if (playMode == p2p::PlayMode::SoloCpu) {
    std::snprintf(sub, sizeof(sub), "You: White · CPU: Black");
  } else if (playMode == p2p::PlayMode::PassAndPlay) {
    std::snprintf(sub, sizeof(sub), "Pass & Play · Move %u", static_cast<unsigned>(pos.ply / 2 + 1));
  } else {
    char pid[16];
    link.formatPeerShort(pid, sizeof(pid));
    std::snprintf(sub, sizeof(sub), "P2P X3-%s · %s", pid, localIsWhite ? "White" : "Black");
  }
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, "Chess", sub);

  // 8x8 board (52px squares = 416x416 centered)
  const int cell = 52;
  const int bsz = cell * 8;
  const int bx = (w - bsz) / 2 + 6;
  const int by = metrics.topPadding + metrics.headerHeight + 24;
  const bool flip = (playMode == p2p::PlayMode::EspNowP2p && !localIsWhite);

  renderer.drawRect(bx - 2, by - 2, bsz + 4, bsz + 4, true);

  for (int dr = 0; dr < 8; ++dr) {
    const int br = flip ? (7 - dr) : dr;
    char rLbl[2] = {static_cast<char>('8' - br), '\0'};
    renderer.drawText(SMALL_FONT_ID, bx - 16, by + dr * cell + 16, rLbl, true);

    for (int dc = 0; dc < 8; ++dc) {
      const int bc = flip ? (7 - dc) : dc;
      const int sqIdx = br * 8 + bc;
      const int sx = bx + dc * cell;
      const int sy = by + dr * cell;

      const bool darkSq = ((br + bc) & 1) != 0;
      const bool isCursor = (dr == curY && dc == curX);
      const bool isSelected = (sqIdx == selectedSq);
      const bool isLegalTarget = legalDestMask[sqIdx];

      // Subtle crisp dot stipple on dark squares so both White and Black pieces pop!
      if (darkSq) {
        for (int py = 4; py < cell; py += 6) {
          for (int px = ((py / 6) & 1) ? 4 : 7; px < cell; px += 6) {
            renderer.drawPixel(sx + px, sy + py, true);
          }
        }
      }

      if (sqIdx == lastFrom || sqIdx == lastTo) {
        renderer.drawRect(sx + 2, sy + 2, cell - 4, cell - 4, true);
      }

      if (isSelected) {
        renderer.drawRect(sx + 1, sy + 1, cell - 2, cell - 2, true);
        renderer.drawRect(sx + 2, sy + 2, cell - 4, cell - 4, true);
        renderer.drawRect(sx + 3, sy + 3, cell - 6, cell - 6, true);
      }

      if (isCursor) {
        // Bold corner cursor brackets
        const int arm = 12;
        renderer.drawLine(sx + 1, sy + 1, sx + arm, sy + 1, 3, true);
        renderer.drawLine(sx + 1, sy + 1, sx + 1, sy + arm, 3, true);
        renderer.drawLine(sx + cell - arm, sy + 1, sx + cell - 2, sy + 1, 3, true);
        renderer.drawLine(sx + cell - 2, sy + 1, sx + cell - 2, sy + arm, 3, true);
        renderer.drawLine(sx + 1, sy + cell - 2, sx + arm, sy + cell - 2, 3, true);
        renderer.drawLine(sx + 1, sy + cell - arm, sx + 1, sy + cell - 2, 3, true);
        renderer.drawLine(sx + cell - arm, sy + cell - 2, sx + cell - 2, sy + cell - 2, 3, true);
        renderer.drawLine(sx + cell - 2, sy + cell - arm, sx + cell - 2, sy + cell - 2, 3, true);
      }

      const int8_t piece = pos.sq[sqIdx];
      if (piece != chess::EMPTY) {
        drawPiece(sx + cell / 2, sy + cell / 2, piece, isSelected || isCursor);
        if (isLegalTarget) {
          // Capture ring around enemy piece
          renderer.drawRoundedRect(sx + 4, sy + 4, cell - 8, cell - 8, 2, 4, true);
        }
      } else if (isLegalTarget) {
        // Legal quiet destination dot
        renderer.fillRoundedRect(sx + cell / 2 - 6, sy + cell / 2 - 6, 12, 12, 6, Color::Black);
      }
    }
  }

  for (int dc = 0; dc < 8; ++dc) {
    const int bc = flip ? (7 - dc) : dc;
    char fLbl[2] = {static_cast<char>('a' + bc), '\0'};
    renderer.drawText(SMALL_FONT_ID, bx + dc * cell + 21, by + bsz + 6, fLbl, true);
  }

  // Bottom status card
  const int cardY = by + bsz + 28;
  const int cardX = 36;
  const int cardW = w - 72;
  renderer.drawRoundedRect(cardX, cardY, cardW, 74, 2, 8, true);

  const auto st = cachedStatus;
  if (promoTo >= 0) {
    renderer.drawText(UI_10_FONT_ID, cardX + 14, cardY + 12, "Promote pawn — choose piece:", true, EpdFontFamily::BOLD);
    char pbuf[48];
    std::snprintf(pbuf, sizeof(pbuf), "%s  %s  %s  %s", promoChoice == 5 ? "[Q]" : " Q ",
                  promoChoice == 4 ? "[R]" : " R ", promoChoice == 3 ? "[B]" : " B ",
                  promoChoice == 2 ? "[N]" : " N ");
    renderer.drawText(SMALL_FONT_ID, cardX + 14, cardY + 42, pbuf, true, EpdFontFamily::BOLD);
  } else {
    const char* turnStr = "";
    if (st == chess::Status::Checkmate) {
      turnStr = pos.whiteToMove ? "CHECKMATE! Black wins — Select: Rematch" : "CHECKMATE! White wins — Select: Rematch";
    } else if (st == chess::Status::Stalemate) {
      turnStr = "STALEMATE (Draw) — Select: Rematch";
    } else if (st == chess::Status::Draw50Move) {
      turnStr = "DRAW (50-move rule) — Select: Rematch";
    } else if (st == chess::Status::DrawInsufficient) {
      turnStr = "DRAW (Insufficient material) — Select: Rematch";
    } else if (st == chess::Status::Check) {
      turnStr = pos.whiteToMove ? "CHECK! White to move" : "CHECK! Black to move";
    } else if (!isLocalTurn()) {
      turnStr = "Waiting for peer's move...";
    } else {
      turnStr = pos.whiteToMove ? "White to move (White discs)" : "Black to move (Black discs)";
    }
    renderer.drawText(UI_10_FONT_ID, cardX + 14, cardY + 12, turnStr, true, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, cardX + 14, cardY + 42, lastMoveText.c_str(), true);
  }

  const bool ended = chess::isGameOver(st);
  const auto hints = mappedInput.mapDirectionalMenuHints(
      (promoTo >= 0 || selectedSq >= 0) ? "Cancel" : "Menu",
      promoTo >= 0 ? "Promote" : (ended ? "Rematch" : (selectedSq >= 0 ? "Move" : "Pick")), "Up", "Down", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace apps
