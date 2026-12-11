#pragma once

#include <cstdint>
#include <cstring>

namespace battleship {

static constexpr int SIZE = 8;
static constexpr int NUM_SHIPS = 5;
static constexpr uint8_t SHIP_LENGTHS[NUM_SHIPS] = {4, 3, 3, 2, 2};

enum class CellShot : uint8_t {
  Unknown = 0,
  Miss = 1,
  Hit = 2,
};

struct ShotOutcome {
  bool valid = false;
  bool hit = false;
  uint8_t sunkLen = 0;  // 0 if not sunk, else length of ship just sunk
  bool allSunk = false;
};

struct Board {
  // shipId: 0 = empty water, 1..NUM_SHIPS = ship index+1
  uint8_t shipId[SIZE * SIZE] = {0};
  CellShot shots[SIZE * SIZE] = {CellShot::Unknown};
  uint8_t shipHits[NUM_SHIPS] = {0};

  void clear() {
    std::memset(shipId, 0, sizeof(shipId));
    std::memset(shots, 0, sizeof(shots));
    std::memset(shipHits, 0, sizeof(shipHits));
  }

  bool placeShip(const int idx, const int x, const int y, const bool horiz) {
    if (idx < 0 || idx >= NUM_SHIPS) return false;
    const int len = SHIP_LENGTHS[idx];
    if (horiz) {
      if (x < 0 || y < 0 || y >= SIZE || x + len > SIZE) return false;
      for (int i = 0; i < len; ++i) {
        if (shipId[y * SIZE + (x + i)] != 0) return false;
      }
      for (int i = 0; i < len; ++i) shipId[y * SIZE + (x + i)] = static_cast<uint8_t>(idx + 1);
    } else {
      if (x < 0 || y < 0 || x >= SIZE || y + len > SIZE) return false;
      for (int i = 0; i < len; ++i) {
        if (shipId[(y + i) * SIZE + x] != 0) return false;
      }
      for (int i = 0; i < len; ++i) shipId[(y + i) * SIZE + x] = static_cast<uint8_t>(idx + 1);
    }
    return true;
  }

  void randomizeFleet(uint32_t seed) {
    if (seed == 0) seed = 0xB4771E5Au;
    for (int attempt = 0; attempt < 32; ++attempt) {
      clear();
      bool okAll = true;
      for (int s = 0; s < NUM_SHIPS; ++s) {
        bool placed = false;
        for (int tries = 0; tries < 120; ++tries) {
          seed = seed * 1664525u + 1013904223u;
          const bool horiz = ((seed >> 24) & 1u) != 0;
          const int x = static_cast<int>((seed >> 16) % SIZE);
          const int y = static_cast<int>((seed >> 8) % SIZE);
          if (placeShip(s, x, y, horiz)) {
            placed = true;
            break;
          }
        }
        if (!placed) {
          okAll = false;
          break;
        }
      }
      if (okAll) return;
    }
    // Deterministic fallback layout if RNG somehow collided
    clear();
    for (int s = 0; s < NUM_SHIPS; ++s) placeShip(s, 0, s, true);
  }

  ShotOutcome receiveShot(const int x, const int y) {
    ShotOutcome out{};
    if (x < 0 || x >= SIZE || y < 0 || y >= SIZE) return out;
    const int idx = y * SIZE + x;
    if (shots[idx] != CellShot::Unknown) return out;
    out.valid = true;
    const uint8_t sid = shipId[idx];
    if (sid == 0) {
      shots[idx] = CellShot::Miss;
      return out;
    }
    shots[idx] = CellShot::Hit;
    out.hit = true;
    const int s = sid - 1;
    shipHits[s]++;
    if (shipHits[s] >= SHIP_LENGTHS[s]) {
      out.sunkLen = SHIP_LENGTHS[s];
    }
    out.allSunk = (shipsRemaining() == 0);
    return out;
  }

  int shipsRemaining() const {
    int alive = 0;
    for (int s = 0; s < NUM_SHIPS; ++s) {
      if (shipHits[s] < SHIP_LENGTHS[s]) alive++;
    }
    return alive;
  }
};

// Hunt & Target AI: checkerboard search + orthogonal neighbor follow-up on hits.
class HuntTargetAi {
 public:
  void reset(uint32_t seed) {
    rng = seed ? seed : 0xA17A9E7u;
    qHead = qTail = 0;
  }

  void pickShot(const Board& target, int& outX, int& outY) {
    // Try queued target cells first
    while (qHead != qTail) {
      const uint8_t c = queue[qHead];
      qHead = static_cast<uint8_t>((qHead + 1) % Q_CAP);
      const int x = c % SIZE;
      const int y = c / SIZE;
      if (target.shots[y * SIZE + x] == CellShot::Unknown) {
        outX = x;
        outY = y;
        return;
      }
    }
    // Hunt mode: prefer checkerboard parity cells, fall back to any unknown cell
    uint8_t cands[SIZE * SIZE];
    int nParity = 0;
    for (int y = 0; y < SIZE; ++y) {
      for (int x = 0; x < SIZE; ++x) {
        if (target.shots[y * SIZE + x] == CellShot::Unknown && ((x + y) & 1) == 0) {
          cands[nParity++] = static_cast<uint8_t>(y * SIZE + x);
        }
      }
    }
    if (nParity == 0) {
      for (int y = 0; y < SIZE; ++y) {
        for (int x = 0; x < SIZE; ++x) {
          if (target.shots[y * SIZE + x] == CellShot::Unknown) {
            cands[nParity++] = static_cast<uint8_t>(y * SIZE + x);
          }
        }
      }
    }
    if (nParity == 0) {
      outX = 0;
      outY = 0;
      return;
    }
    rng = rng * 1664525u + 1013904223u;
    const uint8_t pick = cands[(rng >> 12) % static_cast<uint32_t>(nParity)];
    outX = pick % SIZE;
    outY = pick / SIZE;
  }

  void notifyResult(const int x, const int y, const ShotOutcome& res) {
    if (!res.hit) return;
    static constexpr int dx[4] = {0, 0, -1, 1};
    static constexpr int dy[4] = {-1, 1, 0, 0};
    for (int d = 0; d < 4; ++d) {
      const int nx = x + dx[d];
      const int ny = y + dy[d];
      if (nx < 0 || nx >= SIZE || ny < 0 || ny >= SIZE) continue;
      const uint8_t nextTail = static_cast<uint8_t>((qTail + 1) % Q_CAP);
      if (nextTail == qHead) break;
      queue[qTail] = static_cast<uint8_t>(ny * SIZE + nx);
      qTail = nextTail;
    }
  }

 private:
  static constexpr size_t Q_CAP = 32;
  uint32_t rng = 1;
  uint8_t queue[Q_CAP] = {0};
  uint8_t qHead = 0;
  uint8_t qTail = 0;
};

}  // namespace battleship
