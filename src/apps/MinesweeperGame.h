#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace minesweeper {

enum class Difficulty : uint8_t {
  Easy = 0,    // 9x9, 10 mines
  Medium = 1,  // 12x12, 22 mines
  Hard = 2,    // 12x16, 38 mines
};

enum class Status : uint8_t {
  Ready = 0,
  Playing = 1,
  Won = 2,
  Lost = 3,
};

struct Cell {
  bool mine = false;
  bool revealed = false;
  bool flagged = false;
  uint8_t adj = 0;
};

class Game {
 public:
  static constexpr int MAX_W = 12;
  static constexpr int MAX_H = 16;

  void reset(const Difficulty diff) {
    difficulty = diff;
    switch (diff) {
      case Difficulty::Medium:
        w = 12;
        h = 12;
        mineCount = 22;
        break;
      case Difficulty::Hard:
        w = 12;
        h = 16;
        mineCount = 38;
        break;
      case Difficulty::Easy:
      default:
        w = 9;
        h = 9;
        mineCount = 10;
        break;
    }
    status = Status::Ready;
    flagCount = 0;
    revealedCount = 0;
    boomX = -1;
    boomY = -1;
    for (int i = 0; i < MAX_W * MAX_H; ++i) cells[i] = Cell{};
  }

  int width() const { return w; }
  int height() const { return h; }
  int mines() const { return mineCount; }
  int flags() const { return flagCount; }
  int minesRemaining() const { return mineCount - flagCount; }
  Difficulty getDifficulty() const { return difficulty; }
  Status getStatus() const { return status; }
  int explodedX() const { return boomX; }
  int explodedY() const { return boomY; }

  const Cell& at(const int x, const int y) const { return cells[y * w + x]; }

  bool toggleFlag(const int x, const int y) {
    if (!inBounds(x, y) || status == Status::Won || status == Status::Lost) return false;
    Cell& c = cells[y * w + x];
    if (c.revealed) return false;
    c.flagged = !c.flagged;
    flagCount += c.flagged ? 1 : -1;
    return true;
  }

  bool reveal(const int x, const int y, uint32_t seed) {
    if (!inBounds(x, y) || status == Status::Won || status == Status::Lost) return false;
    if (status == Status::Ready) {
      placeMinesAvoiding(x, y, seed);
      status = Status::Playing;
    }

    Cell& c = cells[y * w + x];
    if (c.flagged) return false;
    if (c.revealed) {
      return chord(x, y);
    }
    return revealInternal(x, y);
  }

  static const char* difficultyLabel(const Difficulty d) {
    switch (d) {
      case Difficulty::Medium:
        return "12x12";
      case Difficulty::Hard:
        return "12x16";
      case Difficulty::Easy:
      default:
        return "9x9";
    }
  }

 private:
  bool inBounds(const int x, const int y) const { return x >= 0 && x < w && y >= 0 && y < h; }

  static uint32_t lcgNext(uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    return s;
  }

  void placeMinesAvoiding(const int safeX, const int safeY, uint32_t seed) {
    if (seed == 0) seed = 0x5A17C0DEu;
    const int total = w * h;
    int placed = 0;
    int guard = 0;
    while (placed < mineCount && guard < total * 16) {
      guard++;
      const int idx = static_cast<int>((lcgNext(seed) >> 8) % static_cast<uint32_t>(total));
      const int mx = idx % w;
      const int my = idx / w;
      if (cells[idx].mine) continue;
      if (std::abs(mx - safeX) <= 1 && std::abs(my - safeY) <= 1) continue;
      cells[idx].mine = true;
      placed++;
    }
    // Compute adjacent mine counts
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        if (cells[y * w + x].mine) continue;
        uint8_t cnt = 0;
        for (int dy = -1; dy <= 1; ++dy) {
          for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            const int nx = x + dx;
            const int ny = y + dy;
            if (inBounds(nx, ny) && cells[ny * w + nx].mine) cnt++;
          }
        }
        cells[y * w + x].adj = cnt;
      }
    }
  }

  bool revealInternal(const int startX, const int startY) {
    Cell& start = cells[startY * w + startX];
    if (start.revealed || start.flagged) return false;
    if (start.mine) {
      start.revealed = true;
      boomX = startX;
      boomY = startY;
      status = Status::Lost;
      for (int i = 0; i < w * h; ++i) {
        if (cells[i].mine) cells[i].revealed = true;
      }
      return true;
    }

    // Iterative BFS flood-fill for zero-adjacent regions (zero recursion stack overhead)
    uint8_t qx[MAX_W * MAX_H];
    uint8_t qy[MAX_W * MAX_H];
    int qHead = 0;
    int qTail = 0;
    start.revealed = true;
    revealedCount++;
    qx[qTail] = static_cast<uint8_t>(startX);
    qy[qTail] = static_cast<uint8_t>(startY);
    qTail++;

    while (qHead < qTail) {
      const int cx = qx[qHead];
      const int cy = qy[qHead];
      qHead++;
      if (cells[cy * w + cx].adj != 0) continue;

      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) continue;
          const int nx = cx + dx;
          const int ny = cy + dy;
          if (!inBounds(nx, ny)) continue;
          Cell& nb = cells[ny * w + nx];
          if (nb.revealed || nb.flagged || nb.mine) continue;
          nb.revealed = true;
          revealedCount++;
          if (nb.adj == 0 && qTail < MAX_W * MAX_H) {
            qx[qTail] = static_cast<uint8_t>(nx);
            qy[qTail] = static_cast<uint8_t>(ny);
            qTail++;
          }
        }
      }
    }

    if (revealedCount >= w * h - mineCount) {
      status = Status::Won;
      for (int i = 0; i < w * h; ++i) {
        if (cells[i].mine && !cells[i].flagged) {
          cells[i].flagged = true;
          flagCount++;
        }
      }
    }
    return true;
  }

  bool chord(const int x, const int y) {
    const Cell& c = cells[y * w + x];
    if (!c.revealed || c.adj == 0) return false;
    int adjFlags = 0;
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) continue;
        const int nx = x + dx;
        const int ny = y + dy;
        if (inBounds(nx, ny) && cells[ny * w + nx].flagged) adjFlags++;
      }
    }
    if (adjFlags != c.adj) return false;

    bool changed = false;
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) continue;
        const int nx = x + dx;
        const int ny = y + dy;
        if (inBounds(nx, ny) && !cells[ny * w + nx].revealed && !cells[ny * w + nx].flagged) {
          if (revealInternal(nx, ny)) changed = true;
          if (status == Status::Lost || status == Status::Won) break;
        }
      }
      if (status == Status::Lost || status == Status::Won) break;
    }
    return changed;
  }

  Difficulty difficulty = Difficulty::Easy;
  int w = 9;
  int h = 9;
  int mineCount = 10;
  int flagCount = 0;
  int revealedCount = 0;
  int boomX = -1;
  int boomY = -1;
  Status status = Status::Ready;
  Cell cells[MAX_W * MAX_H];
};

}  // namespace minesweeper
