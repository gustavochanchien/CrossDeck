#pragma once

#include <cstdint>

class GfxRenderer;
class MappedInputManager;

namespace p2p {

class P2pLink;

enum class PlayMode : uint8_t {
  SoloCpu = 0,
  PassAndPlay = 1,
  EspNowP2p = 2,
};

// Draws a game header that truncates the trailing subtitle before the title
// so the game title stays readable on narrow screens (e.g. 528px X3 / 480px X4).
void drawGameHeader(GfxRenderer& renderer, const char* title, const char* subtitle);

// Shared out-of-line mode-picker & P2P lobby renderers used by all 4 Phase 4 games.
void drawModePickerScreen(GfxRenderer& renderer, const MappedInputManager& mappedInput, const char* title,
                          const char* subtitle, int selectedIdx);

void drawP2pLobbyScreen(GfxRenderer& renderer, const MappedInputManager& mappedInput, const char* title,
                        const P2pLink& link);

}  // namespace p2p
