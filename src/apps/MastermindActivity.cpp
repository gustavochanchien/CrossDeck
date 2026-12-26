#include "MastermindActivity.h"

#include <GfxRenderer.h>

#include <cstdio>

#include "P2pGameGuards.h"

#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace apps {

void MastermindActivity::drawSymbolPeg(const int cx, const int cy, const int r, const uint8_t sym, const bool fg,
                                       const bool bg) const {
  const Color fgCol = fg ? Color::Black : Color::White;
  const Color bgCol = bg ? Color::Black : Color::White;
  switch (sym % mastermind::NUM_SYMBOLS) {
    case 0:  // 1: Solid Circle
      renderer.fillRoundedRect(cx - r, cy - r, r * 2, r * 2, r, fgCol);
      break;
    case 1:  // 2: Thick Hollow Ring
      renderer.fillRoundedRect(cx - r, cy - r, r * 2, r * 2, r, fgCol);
      renderer.fillRoundedRect(cx - r + 4, cy - r + 4, (r - 4) * 2, (r - 4) * 2, r - 4, bgCol);
      break;
    case 2:  // 3: Solid Square
      renderer.fillRect(cx - r + 1, cy - r + 1, (r - 1) * 2, (r - 1) * 2, fg);
      break;
    case 3:  // 4: Diamond
      renderer.drawLine(cx, cy - r, cx + r, cy, 3, fg);
      renderer.drawLine(cx + r, cy, cx, cy + r, 3, fg);
      renderer.drawLine(cx, cy + r, cx - r, cy, 3, fg);
      renderer.drawLine(cx - r, cy, cx, cy - r, 3, fg);
      break;
    case 4:  // 5: Bold Plus
      renderer.fillRect(cx - 3, cy - r, 6, r * 2, fg);
      renderer.fillRect(cx - r, cy - 3, r * 2, 6, fg);
      break;
    case 5:  // 6: Triangle
    default:
      renderer.drawLine(cx, cy - r, cx + r, cy + r - 1, 3, fg);
      renderer.drawLine(cx + r, cy + r - 1, cx - r, cy + r - 1, 3, fg);
      renderer.drawLine(cx - r, cy + r - 1, cx, cy - r, 3, fg);
      break;
  }
}

void MastermindActivity::startRound() {
  draft = {0, 1, 2, 3};
  slotCursor = 0;
  sentMySecret = false;
  gotPeerSecret = false;
  peerGuesses = 0;
  peerResult = 0;

  if (playMode == p2p::PlayMode::SoloCpu) {
    game.startRandom(static_cast<uint32_t>(millis()) ^ 0x5A3C9E1Du);
    screen = Screen::Playing;
  } else {
    screen = Screen::SetSecret;
  }
  dirty = true;
}

void MastermindActivity::onEnter() {
  Activity::onEnter();
  screen = Screen::ModePicker;
  modeCursor = 0;
  dirty = true;
  requestUpdate();
}

void MastermindActivity::onExit() {
  link.end();
  Activity::onExit();
}

void MastermindActivity::loop() {
  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  // Poll P2P link whenever active
  if (playMode == p2p::PlayMode::EspNowP2p && screen != Screen::ModePicker) {
    link.poll(static_cast<uint32_t>(millis()));
    if (link.consumeStateChanged()) dirty = true;
    if (screen == Screen::P2pLobby && link.isConnected()) {
      startRound();
    } else if (screen != Screen::P2pLobby && link.state() == p2p::LinkState::Error && peerResult != 3) {
      peerResult = 3;
      dirty = true;
    } else if (link.isConnected()) {
      p2p::Packet pkt;
      while (link.popIncoming(pkt)) {
        const auto mt = static_cast<p2p::MsgType>(pkt.type);
        if (mt == p2p::MsgType::Move && pkt.payloadLen >= 1) {
          if (pkt.payload[0] == 1 && pkt.payloadLen >= 5) {
            const bool inSecretPhase = (screen == Screen::SetSecret || screen == Screen::WaitPeerSecret);
            if (!p2p::canAcceptMastermindSecret(inSecretPhase, gotPeerSecret)) continue;
            // Received opponent's secret code for us to crack!
            bool validCode = true;
            for (int i = 0; i < mastermind::CODE_LEN; ++i) {
              if (pkt.payload[1 + i] >= mastermind::NUM_SYMBOLS) {
                validCode = false;
                break;
              }
            }
            if (!validCode) continue;
            for (int i = 0; i < mastermind::CODE_LEN; ++i) peerSecret[i] = pkt.payload[1 + i];
            gotPeerSecret = true;
            if (sentMySecret && screen == Screen::WaitPeerSecret) {
              game.startWithSecret(peerSecret);
              draft = {0, 1, 2, 3};
              slotCursor = 0;
              screen = Screen::Playing;
            }
            dirty = true;
          } else if (pkt.payload[0] == 2 && pkt.payloadLen >= 3) {
            if (screen != Screen::Playing) continue;
            peerGuesses = std::min<int>(pkt.payload[1], mastermind::MAX_GUESSES);
            peerResult = pkt.payload[2] <= 2 ? pkt.payload[2] : 0;
            dirty = true;
          }
        } else if (mt == p2p::MsgType::Resign) {
          peerResult = 3;
          dirty = true;
        } else if (mt == p2p::MsgType::Rematch) {
          const bool localOver =
              (screen == Screen::Playing && game.getStatus() != mastermind::Game::Status::Playing);
          if (p2p::canAcceptRematch(localOver) && peerResult != 3) {
            startRound();
          }
        }
      }
    }
  }

  if (screen == Screen::ModePicker) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      finish();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      modeCursor = (modeCursor + 2) % 3;
      dirty = true;
    } else if (mappedInput.wasPressed(navDown)) {
      modeCursor = (modeCursor + 1) % 3;
      dirty = true;
    } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      playMode = static_cast<p2p::PlayMode>(modeCursor);
      if (playMode == p2p::PlayMode::EspNowP2p) {
        link.setRequirePairingConfirm(true);
        link.begin(p2p::GameId::Mastermind);
        screen = Screen::P2pLobby;
        dirty = true;
      } else {
        startRound();
      }
    }
  } else if (screen == Screen::P2pLobby) {
    if (link.hasPendingInvite()) {
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        if (link.acceptPendingInvite()) startRound();
        dirty = true;
      } else if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
        link.declinePendingInvite();
        dirty = true;
      }
    } else if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      link.end();
      screen = Screen::ModePicker;
      dirty = true;
    }
  } else if (screen == Screen::WaitPeerSecret) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      link.end();
      screen = Screen::ModePicker;
      dirty = true;
    }
  } else if (screen == Screen::SetSecret) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      link.end();
      screen = Screen::ModePicker;
      dirty = true;
    } else if (mappedInput.wasPressed(navLeft)) {
      slotCursor = (slotCursor + mastermind::CODE_LEN - 1) % mastermind::CODE_LEN;
      dirty = true;
    } else if (mappedInput.wasPressed(navRight)) {
      slotCursor = (slotCursor + 1) % mastermind::CODE_LEN;
      dirty = true;
    } else if (mappedInput.wasPressed(navUp)) {
      draft[slotCursor] = static_cast<uint8_t>((draft[slotCursor] + 1) % mastermind::NUM_SYMBOLS);
      dirty = true;
    } else if (mappedInput.wasPressed(navDown)) {
      draft[slotCursor] = static_cast<uint8_t>((draft[slotCursor] + mastermind::NUM_SYMBOLS - 1) % mastermind::NUM_SYMBOLS);
      dirty = true;
    } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (playMode == p2p::PlayMode::PassAndPlay) {
        game.startWithSecret(draft);
        draft = {0, 1, 2, 3};
        slotCursor = 0;
        screen = Screen::PassHandoff;
      } else {
        uint8_t payload[5] = {1, draft[0], draft[1], draft[2], draft[3]};
        link.sendMove(payload, 5);
        sentMySecret = true;
        if (gotPeerSecret) {
          game.startWithSecret(peerSecret);
          draft = {0, 1, 2, 3};
          slotCursor = 0;
          screen = Screen::Playing;
        } else {
          screen = Screen::WaitPeerSecret;
        }
      }
      dirty = true;
    }
  } else if (screen == Screen::PassHandoff) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      screen = Screen::ModePicker;
      dirty = true;
    } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      screen = Screen::Playing;
      dirty = true;
    }
  } else {
    // Playing
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      link.end();
      screen = Screen::ModePicker;
      dirty = true;
    } else if (game.getStatus() != mastermind::Game::Status::Playing) {
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        if (playMode == p2p::PlayMode::EspNowP2p) {
          link.sendControl(p2p::MsgType::Rematch);
        }
        startRound();
      }
    } else if (mappedInput.wasPressed(navLeft)) {
      slotCursor = (slotCursor + mastermind::CODE_LEN - 1) % mastermind::CODE_LEN;
      dirty = true;
    } else if (mappedInput.wasPressed(navRight)) {
      slotCursor = (slotCursor + 1) % mastermind::CODE_LEN;
      dirty = true;
    } else if (mappedInput.wasPressed(navUp)) {
      draft[slotCursor] = static_cast<uint8_t>((draft[slotCursor] + 1) % mastermind::NUM_SYMBOLS);
      dirty = true;
    } else if (mappedInput.wasPressed(navDown)) {
      draft[slotCursor] = static_cast<uint8_t>((draft[slotCursor] + mastermind::NUM_SYMBOLS - 1) % mastermind::NUM_SYMBOLS);
      dirty = true;
    } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (game.submitGuess(draft)) {
        if (playMode == p2p::PlayMode::EspNowP2p) {
          uint8_t payload[3] = {
              2,
              static_cast<uint8_t>(game.count()),
              static_cast<uint8_t>(game.getStatus()),
          };
          link.sendMove(payload, 3);
        }
        dirty = true;
      }
    }
  }

  if (dirty) {
    dirty = false;
    requestUpdate();
  }
}

void MastermindActivity::render(RenderLock&&) {
  renderer.clearScreen();
  if (screen == Screen::ModePicker) {
    p2p::drawModePickerScreen(renderer, mappedInput, "Code Breaker", "Mastermind · 6 Symbols", modeCursor);
    renderer.displayBuffer();
    return;
  }
  if (screen == Screen::P2pLobby) {
    p2p::drawP2pLobbyScreen(renderer, mappedInput, "Code Breaker", link);
    renderer.displayBuffer();
    return;
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();

  if (screen == Screen::SetSecret || screen == Screen::PassHandoff || screen == Screen::WaitPeerSecret) {
    const char* sub = (playMode == p2p::PlayMode::PassAndPlay) ? "Player 1 Secret" : "P2P Secret Code";
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, "Code Breaker", sub);

    if (screen == Screen::PassHandoff) {
      renderer.drawRoundedRect(38, h / 2 - 80, w - 76, 150, 2, 10, true);
      renderer.drawCenteredText(UI_12_FONT_ID, h / 2 - 42, "Secret Code Locked!", true, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, h / 2 + 4, "Hand your X3 to Player 2");
      renderer.drawCenteredText(SMALL_FONT_ID, h / 2 + 36, "Press Select when ready to guess");
      const auto labels = mappedInput.mapLabels("Menu", "Ready", "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
      renderer.displayBuffer();
      return;
    }
    if (screen == Screen::WaitPeerSecret) {
      renderer.drawCenteredText(UI_12_FONT_ID, h / 2 - 20, "Secret sent to peer!", true, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, h / 2 + 18, "Waiting for peer to lock their code...");
      const auto labels = mappedInput.mapLabels("Cancel", "", "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
      renderer.displayBuffer();
      return;
    }

    // SetSecret builder
    renderer.drawCenteredText(UI_10_FONT_ID, h / 2 - 110, "Set a 4-symbol secret code:", true, EpdFontFamily::BOLD);
    const int boxW = 76;
    const int gap = 14;
    const int totalW = 4 * boxW + 3 * gap;
    const int sx = (w - totalW) / 2;
    const int sy = h / 2 - 58;
    for (int i = 0; i < mastermind::CODE_LEN; ++i) {
      const int bx = sx + i * (boxW + gap);
      const bool sel = (i == slotCursor);
      const bool fg = efficientui::drawSelectableKey(renderer, bx, sy, boxW, 86, 10, sel, 2,
                                                     /*fillUnselectedWhite=*/true);
      drawSymbolPeg(bx + boxW / 2, sy + 34, 16, draft[i], fg, !fg);
      char num[4];
      std::snprintf(num, sizeof(num), "%d", draft[i] + 1);
      const int tw = renderer.getTextWidth(SMALL_FONT_ID, num, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, bx + (boxW - tw) / 2, sy + 60, num, fg, EpdFontFamily::BOLD);
    }
    renderer.drawCenteredText(SMALL_FONT_ID, sy + 108, "< / > choose slot  ·  Up / Down change symbol");
    const auto hints = mappedInput.mapMenuHints("Menu", "Lock Code", "Sym+", "Sym-", "<", ">");
    GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
    GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  // Playing screen
  char sub[48];
  if (playMode == p2p::PlayMode::EspNowP2p) {
    if (peerResult == 3) std::snprintf(sub, sizeof(sub), "Peer left / link lost");
    else if (peerResult == 1) std::snprintf(sub, sizeof(sub), "Peer solved in %d!", peerGuesses);
    else if (peerResult == 2) std::snprintf(sub, sizeof(sub), "Peer ran out of tries");
    else std::snprintf(sub, sizeof(sub), "Peer: %d/%d", peerGuesses, mastermind::MAX_GUESSES);
  } else {
    std::snprintf(sub, sizeof(sub), "Try %d/%d · B=Exact W=Close", game.count(), mastermind::MAX_GUESSES);
  }
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, "Code Breaker", sub);

  // 10-row guess ledger
  const int listX = 36;
  const int listW = w - 72;
  int y = metrics.topPadding + metrics.headerHeight + 8;
  const int rowH = 44;

  for (int r = 0; r < mastermind::MAX_GUESSES; ++r) {
    const bool hasRow = (r < game.count());
    renderer.drawRoundedRect(listX, y, listW, rowH - 4, 1, 6, true);
    char idxBuf[8];
    std::snprintf(idxBuf, sizeof(idxBuf), "%2d", r + 1);
    renderer.drawText(SMALL_FONT_ID, listX + 10, y + 12, idxBuf, true, EpdFontFamily::BOLD);

    for (int c = 0; c < mastermind::CODE_LEN; ++c) {
      const int cx = listX + 74 + c * 62;
      const int cy = y + (rowH - 4) / 2;
      if (hasRow) {
        drawSymbolPeg(cx, cy, 11, game.row(r).code[c], true, false);
      } else {
        renderer.drawRoundedRect(cx - 4, cy - 4, 8, 8, 1, 4, true);
      }
    }

    // 2x2 feedback pegs on right
    if (hasRow) {
      const auto fb = game.row(r).fb;
      const int fx0 = listX + listW - 96;
      for (int p = 0; p < mastermind::CODE_LEN; ++p) {
        const int px = fx0 + (p % 2) * 18;
        const int py = y + 7 + (p / 2) * 16;
        if (p < fb.exact) {
          renderer.fillRect(px, py, 11, 11, true);
        } else if (p < fb.exact + fb.partial) {
          renderer.drawRect(px, py, 11, 11, true);
          renderer.drawRect(px + 1, py + 1, 9, 9, true);
        } else {
          renderer.fillRect(px + 4, py + 4, 3, 3, true);
        }
      }
      char fbTxt[12];
      std::snprintf(fbTxt, sizeof(fbTxt), "%dB %dW", fb.exact, fb.partial);
      renderer.drawText(SMALL_FONT_ID, fx0 + 40, y + 12, fbTxt, true);
    }
    y += rowH;
  }

  // Bottom Active Guess Builder OR Reveal Secret Banner
  const int barY = y + 8;
  const int barH = 74;
  if (game.getStatus() != mastermind::Game::Status::Playing) {
    const bool won = (game.getStatus() == mastermind::Game::Status::Won);
    renderer.fillRoundedRect(listX, barY, listW, barH, 8, Color::Black);
    char endMsg[64];
    if (won) {
      std::snprintf(endMsg, sizeof(endMsg), "CRACKED IN %d TRIES! Secret:", game.count());
    } else {
      std::snprintf(endMsg, sizeof(endMsg), "OUT OF TRIES! Secret code:");
    }
    renderer.drawText(UI_10_FONT_ID, listX + 14, barY + 10, endMsg, false, EpdFontFamily::BOLD);
    for (int i = 0; i < mastermind::CODE_LEN; ++i) {
      drawSymbolPeg(listX + 66 + i * 54, barY + 50, 12, game.getSecret()[i], false, true);
    }
    renderer.drawText(SMALL_FONT_ID, listX + listW - 112, barY + 42, "Select: Again", false, EpdFontFamily::BOLD);
  } else {
    renderer.drawRoundedRect(listX, barY, listW, barH, 2, 8, true);
    const int slotW = 72;
    const int gap = 12;
    const int sx = listX + 18;
    for (int i = 0; i < mastermind::CODE_LEN; ++i) {
      const int bx = sx + i * (slotW + gap);
      const bool sel = (i == slotCursor);
      const bool fg = efficientui::drawSelectableKey(renderer, bx, barY + 8, slotW, barH - 16, 8, sel, 2,
                                                     /*fillUnselectedWhite=*/true);
      drawSymbolPeg(bx + slotW / 2, barY + 30, 12, draft[i], fg, !fg);
      char num[4];
      std::snprintf(num, sizeof(num), "%d", draft[i] + 1);
      const int tw = renderer.getTextWidth(SMALL_FONT_ID, num, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, bx + (slotW - tw) / 2, barY + 46, num, fg, EpdFontFamily::BOLD);
    }
    renderer.drawText(SMALL_FONT_ID, listX + listW - 92, barY + 18, "Select:", true, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, listX + listW - 92, barY + 38, "Guess!", true);
  }

  const auto hints = mappedInput.mapMenuHints(
      "Menu", game.getStatus() == mastermind::Game::Status::Playing ? "Guess" : "Rematch", "Sym+", "Sym-", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace apps
