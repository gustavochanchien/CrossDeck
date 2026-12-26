#pragma once

#include <cstdint>
#include <string>

#include "BattleshipGame.h"
#include "P2pLink.h"
#include "P2pUi.h"
#include "activities/Activity.h"

namespace apps {

class BattleshipActivity final : public Activity {
 public:
  explicit BattleshipActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Battleship", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool handleHomeGesture() override {
    if (screen != Screen::ModePicker) {
      {
        RenderLock lock(*this);
        link.end();
        screen = Screen::ModePicker;
        dirty = true;
      }
      requestUpdate();
      return true;
    }
    return false;
  }

 private:
  enum class Screen : uint8_t {
    ModePicker = 0,
    P2pLobby = 1,
    DeployFleet = 2,
    WaitPeerReady = 3,
    PassHandoff = 4,
    Playing = 5,
  };

  void startNewMatch();
  void fireAtCursor();
  void runCpuTurn();

  Screen screen = Screen::ModePicker;
  p2p::PlayMode playMode = p2p::PlayMode::SoloCpu;
  int modeCursor = 0;

  // In Solo/P2P: boards[0] = my fleet, boards[1] = enemy fleet (in P2P, only boards[1].shots is populated!)
  // In Pass & Play: boards[0] = P1 fleet, boards[1] = P2 fleet.
  battleship::Board boards[2];
  battleship::HuntTargetAi ai;
  p2p::P2pLink link;

  int activePlayer = 0;  // 0 or 1
  int deployPlayer = 0;
  int curX = 3;
  int curY = 3;
  uint32_t seedSeq = 1;

  bool myReady = false;
  bool peerReady = false;
  bool p2pMyTurn = true;
  bool awaitingShotReply = false;
  int lastShotX = -1;
  int lastShotY = -1;
  bool peerDisconnected = false;
  int p2pEnemyShipsLeft = battleship::NUM_SHIPS;
  int winner = -1;  // -1=none, 0=P1/You, 1=P2/Enemy
  std::string statusLog;
  bool dirty = true;
};

}  // namespace apps
