#include "BattleshipActivity.h"

#include <GfxRenderer.h>

#include <cstdio>

#include "GridNav.h"
#include "P2pGameGuards.h"

#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace apps {
namespace {

void formatCoord(const int x, const int y, char out[4]) {
  out[0] = static_cast<char>('A' + (x % battleship::SIZE));
  out[1] = static_cast<char>('1' + (y % battleship::SIZE));
  out[2] = '\0';
}

}  // namespace

void BattleshipActivity::startNewMatch() {
  seedSeq = static_cast<uint32_t>(millis()) ^ (seedSeq * 1103515245u + 12345u);
  boards[0].randomizeFleet(seedSeq);
  boards[1].clear();
  if (playMode == p2p::PlayMode::SoloCpu) {
    boards[1].randomizeFleet(seedSeq ^ 0x9E3779B9u);
    ai.reset(seedSeq ^ 0x51A7F3u);
  }
  activePlayer = 0;
  deployPlayer = 0;
  curX = 3;
  curY = 3;
  myReady = false;
  peerReady = false;
  p2pMyTurn = (playMode != p2p::PlayMode::EspNowP2p) || link.isHost();
  awaitingShotReply = false;
  lastShotX = -1;
  lastShotY = -1;
  peerDisconnected = false;
  p2pEnemyShipsLeft = battleship::NUM_SHIPS;
  winner = -1;
  statusLog = "Aim and press Select to fire!";
  screen = Screen::DeployFleet;
  dirty = true;
}

void BattleshipActivity::runCpuTurn() {
  if (winner >= 0) return;
  int ax = 0, ay = 0;
  ai.pickShot(boards[0], ax, ay);
  const auto res = boards[0].receiveShot(ax, ay);
  ai.notifyResult(ax, ay, res);
  char coord[4];
  formatCoord(ax, ay, coord);
  char buf[64];
  if (res.allSunk) {
    winner = 1;
    std::snprintf(buf, sizeof(buf), "CPU hit %s — Your fleet is sunk!", coord);
  } else if (res.sunkLen > 0) {
    std::snprintf(buf, sizeof(buf), "CPU sunk your %d-ship at %s!", res.sunkLen, coord);
  } else if (res.hit) {
    std::snprintf(buf, sizeof(buf), "CPU HIT your ship at %s!", coord);
  } else {
    std::snprintf(buf, sizeof(buf), "CPU missed at %s. Your turn!", coord);
  }
  statusLog = buf;
}

void BattleshipActivity::fireAtCursor() {
  if (winner >= 0) return;
  const int enemyIdx = (playMode == p2p::PlayMode::PassAndPlay) ? (1 - activePlayer) : 1;
  auto& enemy = boards[enemyIdx];
  if (enemy.shots[curY * battleship::SIZE + curX] != battleship::CellShot::Unknown) return;

  char coord[4];
  formatCoord(curX, curY, coord);

  if (playMode == p2p::PlayMode::EspNowP2p) {
    if (!p2pMyTurn || awaitingShotReply || peerDisconnected || !link.isConnected()) return;
    uint8_t payload[3] = {2, static_cast<uint8_t>(curX), static_cast<uint8_t>(curY)};
    if (!link.sendMove(payload, 3)) {
      statusLog = "Link busy — try again";
      dirty = true;
      return;
    }
    lastShotX = curX;
    lastShotY = curY;
    awaitingShotReply = true;
    statusLog = std::string("Firing at ") + coord + "...";
    dirty = true;
    return;
  }

  const auto res = enemy.receiveShot(curX, curY);
  if (!res.valid) return;
  char buf[64];
  if (res.allSunk) {
    winner = activePlayer;
    std::snprintf(buf, sizeof(buf), "HIT %s! All enemy ships sunk!", coord);
    statusLog = buf;
    dirty = true;
    return;
  }
  if (res.sunkLen > 0) {
    std::snprintf(buf, sizeof(buf), "HIT %s — Sunk a %d-cell ship!", coord, res.sunkLen);
  } else if (res.hit) {
    std::snprintf(buf, sizeof(buf), "DIRECT HIT at %s!", coord);
  } else {
    std::snprintf(buf, sizeof(buf), "Splash! Missed at %s.", coord);
  }
  statusLog = buf;

  if (playMode == p2p::PlayMode::SoloCpu) {
    if (!res.hit) {
      runCpuTurn();
    } else {
      statusLog += " Bonus shot!";
    }
  } else {
    // Pass & Play: switch turns on miss (bonus shot on hit!)
    if (!res.hit) {
      activePlayer = 1 - activePlayer;
      screen = Screen::PassHandoff;
    } else {
      statusLog += " Shoot again!";
    }
  }
  dirty = true;
}

void BattleshipActivity::onEnter() {
  Activity::onEnter();
  screen = Screen::ModePicker;
  modeCursor = 0;
  dirty = true;
  requestUpdate();
}

void BattleshipActivity::onExit() {
  link.end();
  Activity::onExit();
}

void BattleshipActivity::loop() {
  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (playMode == p2p::PlayMode::EspNowP2p && screen != Screen::ModePicker) {
    link.poll(static_cast<uint32_t>(millis()));
    if (link.consumeStateChanged()) dirty = true;
    if (screen == Screen::P2pLobby && link.isConnected()) {
      startNewMatch();
    } else if (screen != Screen::P2pLobby && link.state() == p2p::LinkState::Error && !peerDisconnected) {
      peerDisconnected = true;
      awaitingShotReply = false;
      statusLog = (link.failure() == p2p::LinkFailure::DeliveryFailed)
                      ? "Peer unreachable — press Menu"
                      : "Connection lost — press Menu";
      dirty = true;
    } else if (link.isConnected()) {
      p2p::Packet pkt;
      while (link.popIncoming(pkt)) {
        const auto mt = static_cast<p2p::MsgType>(pkt.type);
        if (mt == p2p::MsgType::Move && pkt.payloadLen >= 1) {
          if (pkt.payload[0] == 1) {
            const bool inDeployPhase = (screen == Screen::DeployFleet || screen == Screen::WaitPeerReady);
            if (!p2p::canAcceptBattleshipReady(inDeployPhase, peerReady)) continue;
            peerReady = true;
            if (myReady && screen == Screen::WaitPeerReady) {
              screen = Screen::Playing;
              statusLog = p2pMyTurn ? "Your turn! Aim & press Select" : "Peer goes first...";
            }
            dirty = true;
          } else if (pkt.payload[0] == 2 && pkt.payloadLen >= 3) {
            // Opponent fired at our fleet (boards[0]) — enforce turn & phase
            if (!p2p::canAcceptBattleshipShot(screen == Screen::Playing, winner >= 0, p2pMyTurn, awaitingShotReply)) {
              continue;
            }
            const int sx = pkt.payload[1];
            const int sy = pkt.payload[2];
            if (sx < 0 || sx >= battleship::SIZE || sy < 0 || sy >= battleship::SIZE) continue;
            const auto res = boards[0].receiveShot(sx, sy);
            if (!res.valid) continue;
            uint8_t reply[6] = {
                3,
                static_cast<uint8_t>(sx),
                static_cast<uint8_t>(sy),
                static_cast<uint8_t>(res.hit ? 1 : 0),
                res.sunkLen,
                static_cast<uint8_t>(res.allSunk ? 1 : 0),
            };
            link.sendMove(reply, 6);
            char coord[4];
            formatCoord(sx, sy, coord);
            char buf[64];
            if (res.allSunk) {
              winner = 1;
              std::snprintf(buf, sizeof(buf), "Peer sunk your last ship at %s!", coord);
            } else if (res.hit) {
              std::snprintf(buf, sizeof(buf), "Peer HIT %s! Peer shoots again...", coord);
            } else {
              p2pMyTurn = true;
              std::snprintf(buf, sizeof(buf), "Peer missed %s. Your turn!", coord);
            }
            statusLog = buf;
            dirty = true;
          } else if (pkt.payload[0] == 3 && pkt.payloadLen >= 6) {
            // Result of our shot on enemy waters (boards[1]) — enforce awaiting reply & coords
            const int sx = pkt.payload[1];
            const int sy = pkt.payload[2];
            if (sx < 0 || sx >= battleship::SIZE || sy < 0 || sy >= battleship::SIZE) continue;
            if (!p2p::canAcceptBattleshipShotResult(screen == Screen::Playing, winner >= 0, p2pMyTurn,
                                                    awaitingShotReply, sx, sy, lastShotX, lastShotY)) {
              continue;
            }
            const bool hit = pkt.payload[3] != 0;
            const uint8_t sunkLen = pkt.payload[4] <= 4 ? pkt.payload[4] : 0;
            const bool allSunk = pkt.payload[5] != 0;
            boards[1].shots[sy * battleship::SIZE + sx] =
                hit ? battleship::CellShot::Hit : battleship::CellShot::Miss;
            awaitingShotReply = false;
            lastShotX = lastShotY = -1;
            if (sunkLen > 0 && p2pEnemyShipsLeft > 0) p2pEnemyShipsLeft--;
            char coord[4];
            formatCoord(sx, sy, coord);
            char buf[64];
            if (allSunk) {
              winner = 0;
              std::snprintf(buf, sizeof(buf), "VICTORY at %s! Enemy fleet sunk!", coord);
            } else if (sunkLen > 0) {
              std::snprintf(buf, sizeof(buf), "HIT %s! Sunk %d-ship! Bonus shot!", coord, sunkLen);
            } else if (hit) {
              std::snprintf(buf, sizeof(buf), "HIT %s! Bonus shot!", coord);
            } else {
              p2pMyTurn = false;
              std::snprintf(buf, sizeof(buf), "Missed %s. Peer's turn...", coord);
            }
            statusLog = buf;
            dirty = true;
          }
        } else if (mt == p2p::MsgType::Resign) {
          peerDisconnected = true;
          awaitingShotReply = false;
          if (winner < 0) winner = 0;
          statusLog = "Peer left the match — press Menu";
          dirty = true;
        } else if (mt == p2p::MsgType::Rematch) {
          if (p2p::canAcceptRematch(winner >= 0) && !peerDisconnected) {
            startNewMatch();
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
        link.begin(p2p::GameId::Battleship);
        screen = Screen::P2pLobby;
        dirty = true;
      } else {
        startNewMatch();
      }
    }
  } else if (screen == Screen::P2pLobby) {
    if (link.hasPendingInvite()) {
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        if (link.acceptPendingInvite()) startNewMatch();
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
  } else if (screen == Screen::WaitPeerReady) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      link.end();
      screen = Screen::ModePicker;
      dirty = true;
    }
  } else if (screen == Screen::DeployFleet) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      link.end();
      screen = Screen::ModePicker;
      dirty = true;
    } else if (mappedInput.wasPressed(navUp) || mappedInput.wasPressed(navDown) ||
               mappedInput.wasPressed(navLeft) || mappedInput.wasPressed(navRight)) {
      seedSeq = seedSeq * 1664525u + 1013904223u + static_cast<uint32_t>(millis());
      boards[deployPlayer].randomizeFleet(seedSeq);
      dirty = true;
    } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (playMode == p2p::PlayMode::PassAndPlay && deployPlayer == 0) {
        deployPlayer = 1;
        seedSeq += 7919u;
        boards[1].randomizeFleet(seedSeq);
        screen = Screen::PassHandoff;
      } else if (playMode == p2p::PlayMode::PassAndPlay && deployPlayer == 1) {
        activePlayer = 0;
        deployPlayer = 2;  // done deploying
        screen = Screen::PassHandoff;
      } else if (playMode == p2p::PlayMode::EspNowP2p) {
        myReady = true;
        uint8_t p = 1;
        link.sendMove(&p, 1);
        if (peerReady) {
          screen = Screen::Playing;
          statusLog = p2pMyTurn ? "Your turn! Aim & press Select" : "Peer goes first...";
        } else {
          screen = Screen::WaitPeerReady;
        }
      } else {
        screen = Screen::Playing;
      }
      dirty = true;
    }
  } else if (screen == Screen::PassHandoff) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      screen = Screen::ModePicker;
      dirty = true;
    } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (deployPlayer == 1) {
        screen = Screen::DeployFleet;
      } else {
        screen = Screen::Playing;
      }
      dirty = true;
    }
  } else {
    // Playing
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      link.end();
      screen = Screen::ModePicker;
      dirty = true;
    } else if (winner >= 0) {
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        if (playMode == p2p::PlayMode::EspNowP2p) link.sendControl(p2p::MsgType::Rematch);
        startNewMatch();
      }
    } else if (mappedInput.wasPressed(navUp)) {
      GridNav::stepUp(curX, curY, battleship::SIZE, battleship::SIZE);
      dirty = true;
    } else if (mappedInput.wasPressed(navDown)) {
      GridNav::stepDown(curX, curY, battleship::SIZE, battleship::SIZE);
      dirty = true;
    } else if (mappedInput.wasPressed(navLeft)) {
      GridNav::stepLeft(curX, curY, battleship::SIZE, battleship::SIZE);
      dirty = true;
    } else if (mappedInput.wasPressed(navRight)) {
      GridNav::stepRight(curX, curY, battleship::SIZE, battleship::SIZE);
      dirty = true;
    } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      fireAtCursor();
    }
  }

  if (dirty) {
    dirty = false;
    requestUpdate();
  }
}

void BattleshipActivity::render(RenderLock&&) {
  renderer.clearScreen();
  if (screen == Screen::ModePicker) {
    p2p::drawModePickerScreen(renderer, mappedInput, "Battleship", "8x8 Naval Radar · 5 Ships", modeCursor);
    renderer.displayBuffer();
    return;
  }
  if (screen == Screen::P2pLobby) {
    p2p::drawP2pLobbyScreen(renderer, mappedInput, "Battleship", link);
    renderer.displayBuffer();
    return;
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();

  if (screen == Screen::PassHandoff || screen == Screen::WaitPeerReady) {
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, "Battleship",
                   screen == Screen::WaitPeerReady ? "ESP-NOW P2P" : "Pass & Play");
    renderer.drawRoundedRect(38, h / 2 - 80, w - 76, 150, 2, 10, true);
    if (screen == Screen::WaitPeerReady) {
      renderer.drawCenteredText(UI_12_FONT_ID, h / 2 - 34, "Fleet Deployed!", true, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, h / 2 + 12, "Waiting for peer to deploy ships...");
      const auto labels = mappedInput.mapLabels("Cancel", "", "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    } else {
      char msg[48];
      if (deployPlayer == 1) {
        std::snprintf(msg, sizeof(msg), "Hand X3 to Player 2 to deploy");
      } else {
        std::snprintf(msg, sizeof(msg), "Hand X3 to Player %d", activePlayer + 1);
      }
      renderer.drawCenteredText(UI_12_FONT_ID, h / 2 - 34, msg, true, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, h / 2 + 14, "Press Select when ready");
      const auto labels = mappedInput.mapLabels("Menu", "Ready", "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    }
    renderer.displayBuffer();
    return;
  }

  if (screen == Screen::DeployFleet) {
    char sub[40];
    if (playMode == p2p::PlayMode::PassAndPlay) std::snprintf(sub, sizeof(sub), "Player %d Fleet", deployPlayer + 1);
    else std::snprintf(sub, sizeof(sub), "Your Fleet (5 ships)");
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, "Battleship", sub);

    const int cell = 44;
    const int gsz = cell * battleship::SIZE;
    const int gx = (w - gsz) / 2;
    const int gy = metrics.topPadding + metrics.headerHeight + 28;

    const auto& b = boards[deployPlayer];
    renderer.drawRect(gx - 2, gy - 2, gsz + 4, gsz + 4, true);
    for (int r = 0; r < battleship::SIZE; ++r) {
      for (int c = 0; c < battleship::SIZE; ++c) {
        const int cx = gx + c * cell;
        const int cy = gy + r * cell;
        renderer.drawRect(cx, cy, cell, cell, true);
        if (b.shipId[r * battleship::SIZE + c] != 0) {
          renderer.fillRoundedRect(cx + 5, cy + 5, cell - 10, cell - 10, 5, Color::Black);
        }
      }
    }

    renderer.drawCenteredText(UI_10_FONT_ID, gy + gsz + 22, "Up/Down or </>: Shuffle fleet layout", true,
                              EpdFontFamily::BOLD);
    renderer.drawCenteredText(SMALL_FONT_ID, gy + gsz + 50, "Fleet: 4, 3, 3, 2, 2 · Press Select to deploy!");

    const auto hints = mappedInput.mapMenuHints("Menu", "Deploy", "Shuffle", "Shuffle", "<", ">");
    GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
    GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  // Playing screen: Large interactive Enemy Radar on top + Compact My Fleet mini-grid & status below
  const int myIdx = (playMode == p2p::PlayMode::PassAndPlay) ? activePlayer : 0;
  const int enemyIdx = 1 - myIdx;
  const int myShips = boards[myIdx].shipsRemaining();
  const int enemyShips = (playMode == p2p::PlayMode::EspNowP2p) ? p2pEnemyShipsLeft : boards[enemyIdx].shipsRemaining();

  char sub[48];
  std::snprintf(sub, sizeof(sub), "You: %d/5  ·  Enemy: %d/5", myShips, enemyShips);
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, "Battleship", sub);

  // Enemy Radar (42px cells = 336x336)
  const int cell = 42;
  const int gsz = cell * battleship::SIZE;
  const int gx = (w - gsz) / 2 + 8;
  const int gy = metrics.topPadding + metrics.headerHeight + 28;

  // Column & Row headers
  for (int i = 0; i < battleship::SIZE; ++i) {
    char col[2] = {static_cast<char>('A' + i), '\0'};
    char row[2] = {static_cast<char>('1' + i), '\0'};
    renderer.drawText(SMALL_FONT_ID, gx + i * cell + 16, gy - 23, col, true, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, gx - 18, gy + i * cell + 12, row, true, EpdFontFamily::BOLD);
  }

  const auto& radar = boards[enemyIdx];
  renderer.drawRect(gx - 2, gy - 2, gsz + 4, gsz + 4, true);
  for (int r = 0; r < battleship::SIZE; ++r) {
    for (int c = 0; c < battleship::SIZE; ++c) {
      const int cx = gx + c * cell;
      const int cy = gy + r * cell;
      const bool sel = (r == curY && c == curX && winner < 0);
      bool fg = true;
      if (sel) {
        if (efficientui::enabled()) {
          renderer.drawRect(cx, cy, cell, cell, 4, true);
        } else {
          renderer.fillRect(cx + 1, cy + 1, cell - 2, cell - 2, true);
          fg = false;
        }
      } else {
        renderer.drawRect(cx, cy, cell, cell, true);
      }
      const auto st = radar.shots[r * battleship::SIZE + c];
      if (st == battleship::CellShot::Hit) {
        renderer.fillRoundedRect(cx + 8, cy + 8, cell - 16, cell - 16, 4, fg ? Color::Black : Color::White);
        renderer.drawLine(cx + 12, cy + 12, cx + cell - 12, cy + cell - 12, 2, !fg);
        renderer.drawLine(cx + cell - 12, cy + 12, cx + 12, cy + cell - 12, 2, !fg);
      } else if (st == battleship::CellShot::Miss) {
        renderer.drawLine(cx + 13, cy + 13, cx + cell - 13, cy + cell - 13, 2, fg);
        renderer.drawLine(cx + cell - 13, cy + 13, cx + 13, cy + cell - 13, 2, fg);
      } else if (winner >= 0 && playMode != p2p::PlayMode::EspNowP2p && radar.shipId[r * battleship::SIZE + c] != 0) {
        // Reveal remaining enemy ships at game over
        renderer.drawRoundedRect(cx + 10, cy + 10, cell - 20, cell - 20, 2, 3, true);
      }
    }
  }

  // Bottom strip: Mini "My Fleet" radar on left + Status log on right
  const int miniCell = 18;
  const int miniSz = miniCell * battleship::SIZE;  // 144px
  const int mx = 36;
  const int my = gy + gsz + 18;
  const auto& mine = boards[myIdx];
  renderer.drawRect(mx - 1, my - 1, miniSz + 2, miniSz + 2, true);
  for (int r = 0; r < battleship::SIZE; ++r) {
    for (int c = 0; c < battleship::SIZE; ++c) {
      const int cx = mx + c * miniCell;
      const int cy = my + r * miniCell;
      const bool hasShip = mine.shipId[r * battleship::SIZE + c] != 0;
      const auto st = mine.shots[r * battleship::SIZE + c];
      if (hasShip) {
        renderer.fillRect(cx + 2, cy + 2, miniCell - 4, miniCell - 4, true);
        if (st == battleship::CellShot::Hit) {
          renderer.drawLine(cx + 3, cy + 3, cx + miniCell - 3, cy + miniCell - 3, 2, false);
          renderer.drawLine(cx + miniCell - 3, cy + 3, cx + 3, cy + miniCell - 3, 2, false);
        }
      } else if (st == battleship::CellShot::Miss) {
        renderer.fillRect(cx + miniCell / 2 - 1, cy + miniCell / 2 - 1, 3, 3, true);
      }
    }
  }

  // Right status panel
  const int px = mx + miniSz + 18;
  const int pw = w - px - 36;
  renderer.drawRoundedRect(px, my, pw, miniSz, 2, 8, true);
  renderer.drawText(SMALL_FONT_ID, px + 10, my + 8, "MY FLEET (LEFT)", true, EpdFontFamily::BOLD);
  if (winner >= 0) {
    const char* wTxt = (winner == myIdx) ? "VICTORY!" : "DEFEAT!";
    renderer.drawText(UI_12_FONT_ID, px + 10, my + 32, wTxt, true, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, px + 10, my + 66, "Press Select for", true);
    renderer.drawText(SMALL_FONT_ID, px + 10, my + 84, "a fresh rematch!", true);
  } else {
    char coord[4];
    formatCoord(curX, curY, coord);
    char aimBuf[32];
    std::snprintf(aimBuf, sizeof(aimBuf), "Target: %s", coord);
    renderer.drawText(UI_10_FONT_ID, px + 10, my + 30, aimBuf, true, EpdFontFamily::BOLD);
    // Word-wrap statusLog cleanly across up to 2 lines without duplicating text
    if (renderer.getTextWidth(SMALL_FONT_ID, statusLog.c_str()) <= pw - 20) {
      renderer.drawText(SMALL_FONT_ID, px + 10, my + 60, statusLog.c_str(), true);
    } else {
      size_t cut = statusLog.size() / 2;
      const size_t sp = statusLog.find_last_of(' ', std::min<size_t>(26, statusLog.size() - 1));
      if (sp != std::string::npos && sp > 6) cut = sp;
      const std::string l1 = statusLog.substr(0, cut);
      const std::string l2 = statusLog.substr(cut + (statusLog[cut] == ' ' ? 1 : 0));
      renderer.drawText(SMALL_FONT_ID, px + 10, my + 58,
                        renderer.truncatedText(SMALL_FONT_ID, l1.c_str(), pw - 20).c_str(), true);
      renderer.drawText(SMALL_FONT_ID, px + 10, my + 78,
                        renderer.truncatedText(SMALL_FONT_ID, l2.c_str(), pw - 20).c_str(), true);
    }
    renderer.drawText(SMALL_FONT_ID, px + 10, my + 114, "■ Hit · × Miss", true);
  }

  const auto hints =
      mappedInput.mapDirectionalMenuHints("Menu", winner >= 0 ? "Rematch" : "Fire", "Up", "Down", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace apps
