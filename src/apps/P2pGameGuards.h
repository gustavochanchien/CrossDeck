#pragma once

#include <cstdint>

namespace p2p {

// Pure turn/phase validation helpers shared by P2P games and host unit tests.

inline bool canAcceptRematch(const bool localGameOver) { return localGameOver; }

inline bool canAcceptBattleshipReady(const bool inDeployOrWait, const bool alreadyPeerReady) {
  return inDeployOrWait && !alreadyPeerReady;
}

inline bool canAcceptBattleshipShot(const bool inPlaying, const bool gameOver, const bool isLocalTurn,
                                    const bool awaitingShotReply) {
  return inPlaying && !gameOver && !isLocalTurn && !awaitingShotReply;
}

inline bool canAcceptBattleshipShotResult(const bool inPlaying, const bool gameOver, const bool isLocalTurn,
                                          const bool awaitingShotReply, const int rxX, const int rxY,
                                          const int expectedX, const int expectedY) {
  return inPlaying && !gameOver && isLocalTurn && awaitingShotReply && rxX == expectedX && rxY == expectedY;
}

inline bool canAcceptTurnBasedMove(const bool inPlaying, const bool gameOver, const bool isLocalTurn) {
  return inPlaying && !gameOver && !isLocalTurn;
}

inline bool canAcceptMastermindSecret(const bool inSecretPhase, const bool alreadyGotSecret) {
  return inSecretPhase && !alreadyGotSecret;
}

}  // namespace p2p
