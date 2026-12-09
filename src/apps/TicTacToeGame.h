#pragma once

#include <cstdint>

namespace tictactoe {

struct WinLine {
  bool won = false;
  uint8_t winner = 0;  // 1=X, 2=O
  uint8_t cells[3] = {0, 0, 0};
};

class Game {
 public:
  void reset() {
    for (int i = 0; i < 9; ++i) board[i] = 0;
    turn = 1;  // X starts
    status = 0;  // 0=playing, 1=X won, 2=O won, 3=draw
    winLine = WinLine{};
  }

  bool play(const int idx) {
    if (status != 0 || idx < 0 || idx >= 9 || board[idx] != 0) return false;
    board[idx] = turn;
    updateStatus();
    if (status == 0) turn = (turn == 1) ? 2 : 1;
    return true;
  }

  uint8_t at(const int idx) const { return (idx >= 0 && idx < 9) ? board[idx] : 0; }
  uint8_t currentTurn() const { return turn; }
  uint8_t getStatus() const { return status; }  // 0=playing, 1=X, 2=O, 3=draw
  const WinLine& getWinLine() const { return winLine; }

  // Unbeatable Minimax best move for `aiPlayer` (1=X or 2=O). Returns 0..8 or -1.
  int bestMove(const uint8_t aiPlayer) const {
    if (status != 0) return -1;
    int bestIdx = -1;
    int bestScore = -1000;
    uint8_t copy[9];
    for (int i = 0; i < 9; ++i) copy[i] = board[i];

    // Fast opening optimization: take center if completely empty
    int filled = 0;
    for (int i = 0; i < 9; ++i) {
      if (copy[i] != 0) filled++;
    }
    if (filled == 0) return 4;

    for (int i = 0; i < 9; ++i) {
      if (copy[i] != 0) continue;
      copy[i] = aiPlayer;
      const int sc = minimax(copy, false, aiPlayer, 0, -1000, 1000);
      copy[i] = 0;
      if (sc > bestScore) {
        bestScore = sc;
        bestIdx = i;
      }
    }
    return bestIdx;
  }

 private:
  static constexpr uint8_t kLines[8][3] = {
      {0, 1, 2}, {3, 4, 5}, {6, 7, 8},  // rows
      {0, 3, 6}, {1, 4, 7}, {2, 5, 8},  // cols
      {0, 4, 8}, {2, 4, 6},             // diagonals
  };

  static uint8_t checkWinner(const uint8_t b[9], uint8_t* lineOut = nullptr) {
    for (int i = 0; i < 8; ++i) {
      const uint8_t a = b[kLines[i][0]];
      if (a != 0 && a == b[kLines[i][1]] && a == b[kLines[i][2]]) {
        if (lineOut) {
          lineOut[0] = kLines[i][0];
          lineOut[1] = kLines[i][1];
          lineOut[2] = kLines[i][2];
        }
        return a;
      }
    }
    return 0;
  }

  static bool isFull(const uint8_t b[9]) {
    for (int i = 0; i < 9; ++i) {
      if (b[i] == 0) return false;
    }
    return true;
  }

  static int minimax(uint8_t b[9], const bool maximizing, const uint8_t ai, const int depth, int alpha, int beta) {
    const uint8_t opp = (ai == 1) ? 2 : 1;
    const uint8_t w = checkWinner(b);
    if (w == ai) return 10 - depth;
    if (w == opp) return depth - 10;
    if (isFull(b)) return 0;

    if (maximizing) {
      int best = -1000;
      for (int i = 0; i < 9; ++i) {
        if (b[i] != 0) continue;
        b[i] = ai;
        const int v = minimax(b, false, ai, depth + 1, alpha, beta);
        b[i] = 0;
        if (v > best) best = v;
        if (best > alpha) alpha = best;
        if (beta <= alpha) break;
      }
      return best;
    } else {
      int best = 1000;
      for (int i = 0; i < 9; ++i) {
        if (b[i] != 0) continue;
        b[i] = opp;
        const int v = minimax(b, true, ai, depth + 1, alpha, beta);
        b[i] = 0;
        if (v < best) best = v;
        if (best < beta) beta = best;
        if (beta <= alpha) break;
      }
      return best;
    }
  }

  void updateStatus() {
    uint8_t ln[3] = {0, 0, 0};
    const uint8_t w = checkWinner(board, ln);
    if (w != 0) {
      status = w;
      winLine.won = true;
      winLine.winner = w;
      winLine.cells[0] = ln[0];
      winLine.cells[1] = ln[1];
      winLine.cells[2] = ln[2];
    } else if (isFull(board)) {
      status = 3;
    }
  }

  uint8_t board[9] = {0};
  uint8_t turn = 1;
  uint8_t status = 0;
  WinLine winLine{};
};

}  // namespace tictactoe
