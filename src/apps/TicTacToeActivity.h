#pragma once

#include <cstdint>

#include "P2pLink.h"
#include "P2pUi.h"
#include "TicTacToeGame.h"
#include "activities/Activity.h"

namespace apps {

class TicTacToeActivity final : public Activity {
 public:
  explicit TicTacToeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("TicTacToe", renderer, mappedInput) {}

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
    Playing = 2,
  };

  void startNewMatch(bool resetScores);
  void recordOutcomeIfEnded();
  bool isLocalTurn() const;

  Screen screen = Screen::ModePicker;
  p2p::PlayMode playMode = p2p::PlayMode::SoloCpu;
  int modeCursor = 0;

  tictactoe::Game game;
  p2p::P2pLink link;
  int curX = 1;
  int curY = 1;
  uint8_t localPlayer = 1;  // 1=X, 2=O (used in Solo & P2P)
  int scoreX = 0;
  int scoreO = 0;
  int scoreDraw = 0;
  bool scoreCounted = false;
  const char* peerStatusNote = nullptr;
  bool dirty = true;
};

}  // namespace apps
