#pragma once

#include <cstdint>

#include "MastermindGame.h"
#include "P2pLink.h"
#include "P2pUi.h"
#include "activities/Activity.h"

namespace apps {

class MastermindActivity final : public Activity {
 public:
  explicit MastermindActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Mastermind", renderer, mappedInput) {}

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
    SetSecret = 2,
    PassHandoff = 3,
    WaitPeerSecret = 4,
    Playing = 5,
  };

  void startRound();
  void drawSymbolPeg(int cx, int cy, int r, uint8_t sym, bool fg, bool bg) const;

  Screen screen = Screen::ModePicker;
  p2p::PlayMode playMode = p2p::PlayMode::SoloCpu;
  int modeCursor = 0;

  mastermind::Game game;
  p2p::P2pLink link;

  mastermind::Code draft = {0, 1, 2, 3};
  int slotCursor = 0;

  // P2P secret exchange & peer race tracking
  bool sentMySecret = false;
  bool gotPeerSecret = false;
  mastermind::Code peerSecret = {0, 0, 0, 0};
  int peerGuesses = 0;
  uint8_t peerResult = 0;  // 0=playing, 1=won, 2=lost, 3=disconnected
  bool dirty = true;
};

}  // namespace apps
