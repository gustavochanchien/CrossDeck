#pragma once

#include <cstdint>
#include <string>

#include "ChessEngine.h"
#include "P2pLink.h"
#include "P2pUi.h"
#include "activities/Activity.h"

namespace apps {

class ChessActivity final : public Activity {
 public:
  explicit ChessActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Chess", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool handleHomeGesture() override {
    if (screen != Screen::ModePicker) {
      {
        RenderLock lock(*this);
        link.end();
        selectedSq = -1;
        promoTo = -1;
        promoChoice = 5;
        for (bool& m : legalDestMask) m = false;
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

  void startNewMatchLocked();
  bool isLocalTurn() const;
  void refreshSelectedMoves();
  void commitMove(const chess::Move& m, bool sendOverP2p);
  void commitMoveLocked(const chess::Move& m, bool sendOverP2p);
  void playLocalAndCpuMove(const chess::Move& m);
  void drawPiece(int cx, int cy, int8_t piece, bool onSelected) const;

  Screen screen = Screen::ModePicker;
  p2p::PlayMode playMode = p2p::PlayMode::SoloCpu;
  int modeCursor = 0;

  chess::Position pos;
  p2p::P2pLink link;
  bool localIsWhite = true;

  int curX = 4;  // e2
  int curY = 6;
  int selectedSq = -1;
  int promoTo = -1;
  uint8_t promoChoice = 5;  // 5=Q, 4=R, 3=B, 2=N
  bool legalDestMask[64] = {false};

  int lastFrom = -1;
  int lastTo = -1;
  chess::Status cachedStatus = chess::Status::Playing;
  bool peerDisconnected = false;
  std::string lastMoveText;
  bool dirty = true;
};

}  // namespace apps
