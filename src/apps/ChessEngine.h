#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace chess {

enum Piece : int8_t {
  EMPTY = 0,
  W_PAWN = 1,
  W_KNIGHT = 2,
  W_BISHOP = 3,
  W_ROOK = 4,
  W_QUEEN = 5,
  W_KING = 6,
  B_PAWN = -1,
  B_KNIGHT = -2,
  B_BISHOP = -3,
  B_ROOK = -4,
  B_QUEEN = -5,
  B_KING = -6,
};

struct Move {
  uint8_t from = 0;
  uint8_t to = 0;
  uint8_t promo = 0;  // 0=none, 2..5=N/B/R/Q (sign matches mover)
  bool operator==(const Move& o) const { return from == o.from && to == o.to && promo == o.promo; }
};

enum class Status : uint8_t {
  Playing = 0,
  Check = 1,
  Checkmate = 2,
  Stalemate = 3,
  Draw50Move = 4,
  DrawInsufficient = 5,
};

inline bool isDraw(const Status s) {
  return s == Status::Stalemate || s == Status::Draw50Move || s == Status::DrawInsufficient;
}

inline bool isGameOver(const Status s) { return s == Status::Checkmate || isDraw(s); }

struct Position {
  int8_t sq[64] = {0};  // r=0 is rank 8 (Black), r=7 is rank 1 (White)
  bool whiteToMove = true;
  uint8_t castleRights = 0x0F;  // bit0=WK, bit1=WQ, bit2=BK, bit3=BQ
  int8_t epSq = -1;
  uint8_t halfmoveClock = 0;
  uint16_t ply = 0;

  void resetStart() {
    static constexpr int8_t back[8] = {W_ROOK, W_KNIGHT, W_BISHOP, W_QUEEN, W_KING, W_BISHOP, W_KNIGHT, W_ROOK};
    std::memset(sq, 0, sizeof(sq));
    for (int c = 0; c < 8; ++c) {
      sq[0 * 8 + c] = static_cast<int8_t>(-back[c]);
      sq[1 * 8 + c] = B_PAWN;
      sq[6 * 8 + c] = W_PAWN;
      sq[7 * 8 + c] = back[c];
    }
    whiteToMove = true;
    castleRights = 0x0F;
    epSq = -1;
    halfmoveClock = 0;
    ply = 0;
  }

  static bool isWhite(const int8_t p) { return p > 0; }
  static bool isBlack(const int8_t p) { return p < 0; }
  static int absType(const int8_t p) { return p < 0 ? -p : p; }

  int findKing(const bool white) const {
    const int8_t target = white ? W_KING : B_KING;
    for (int i = 0; i < 64; ++i) {
      if (sq[i] == target) return i;
    }
    return -1;
  }

  bool isSquareAttacked(const int idx, const bool byWhite) const {
    const int r = idx / 8;
    const int c = idx % 8;

    // Pawn attacks
    const int pr = byWhite ? (r + 1) : (r - 1);
    const int8_t pawn = byWhite ? W_PAWN : B_PAWN;
    if (pr >= 0 && pr < 8) {
      if (c > 0 && sq[pr * 8 + (c - 1)] == pawn) return true;
      if (c < 7 && sq[pr * 8 + (c + 1)] == pawn) return true;
    }

    // Knight attacks
    static constexpr int knDr[8] = {-2, -2, -1, -1, 1, 1, 2, 2};
    static constexpr int knDc[8] = {-1, 1, -2, 2, -2, 2, -1, 1};
    const int8_t knight = byWhite ? W_KNIGHT : B_KNIGHT;
    for (int i = 0; i < 8; ++i) {
      const int nr = r + knDr[i];
      const int nc = c + knDc[i];
      if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && sq[nr * 8 + nc] == knight) return true;
    }

    // King attacks
    const int8_t king = byWhite ? W_KING : B_KING;
    for (int dr = -1; dr <= 1; ++dr) {
      for (int dc = -1; dc <= 1; ++dc) {
        if (dr == 0 && dc == 0) continue;
        const int nr = r + dr;
        const int nc = c + dc;
        if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && sq[nr * 8 + nc] == king) return true;
      }
    }

    // Sliding rays: 0..3 orthogonal (R/Q), 4..7 diagonal (B/Q)
    static constexpr int dr[8] = {-1, 1, 0, 0, -1, -1, 1, 1};
    static constexpr int dc[8] = {0, 0, -1, 1, -1, 1, -1, 1};
    const int8_t rook = byWhite ? W_ROOK : B_ROOK;
    const int8_t bishop = byWhite ? W_BISHOP : B_BISHOP;
    const int8_t queen = byWhite ? W_QUEEN : B_QUEEN;
    for (int d = 0; d < 8; ++d) {
      int nr = r + dr[d];
      int nc = c + dc[d];
      while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
        const int8_t p = sq[nr * 8 + nc];
        if (p != EMPTY) {
          if (p == queen || (d < 4 ? (p == rook) : (p == bishop))) return true;
          break;
        }
        nr += dr[d];
        nc += dc[d];
      }
    }
    return false;
  }

  bool isKingInCheck(const bool white) const {
    const int k = findKing(white);
    if (k < 0) return true;
    return isSquareAttacked(k, !white);
  }

  void applyUnchecked(const Move& m) {
    const int8_t p = sq[m.from];
    const int pt = absType(p);
    const bool w = isWhite(p);
    const bool isEpCapture = (pt == 1 && static_cast<int>(m.to) == epSq && (m.from % 8) != (m.to % 8));
    const bool isCapture = (sq[m.to] != EMPTY) || isEpCapture;

    // En passant capture removes the passed pawn
    if (isEpCapture) {
      const int capSq = w ? (m.to + 8) : (m.to - 8);
      sq[capSq] = EMPTY;
    }

    // Move piece (with optional promotion)
    sq[m.from] = EMPTY;
    if (pt == 1 && (m.to / 8 == 0 || m.to / 8 == 7)) {
      const uint8_t pr = (m.promo >= 2 && m.promo <= 5) ? m.promo : 5;
      sq[m.to] = w ? static_cast<int8_t>(pr) : static_cast<int8_t>(-pr);
    } else {
      sq[m.to] = p;
    }

    // Castling rook shift
    if (pt == 6) {
      if (m.from == 60 && m.to == 62) { sq[63] = EMPTY; sq[61] = W_ROOK; }
      else if (m.from == 60 && m.to == 58) { sq[56] = EMPTY; sq[59] = W_ROOK; }
      else if (m.from == 4 && m.to == 6) { sq[7] = EMPTY; sq[5] = B_ROOK; }
      else if (m.from == 4 && m.to == 2) { sq[0] = EMPTY; sq[3] = B_ROOK; }
    }

    // Update castling rights when king or rook moves/captured
    if (m.from == 60 || m.to == 60) castleRights &= static_cast<uint8_t>(~0x03u);
    if (m.from == 63 || m.to == 63) castleRights &= static_cast<uint8_t>(~0x01u);
    if (m.from == 56 || m.to == 56) castleRights &= static_cast<uint8_t>(~0x02u);
    if (m.from == 4 || m.to == 4) castleRights &= static_cast<uint8_t>(~0x0Cu);
    if (m.from == 7 || m.to == 7) castleRights &= static_cast<uint8_t>(~0x04u);
    if (m.from == 0 || m.to == 0) castleRights &= static_cast<uint8_t>(~0x08u);

    // Update en passant square on pawn double push
    if (pt == 1 && (m.from - m.to == 16 || m.to - m.from == 16)) {
      epSq = static_cast<int8_t>((m.from + m.to) / 2);
    } else {
      epSq = -1;
    }

    if (pt == 1 || isCapture) {
      halfmoveClock = 0;
    } else if (halfmoveClock < 200) {
      halfmoveClock++;
    }

    whiteToMove = !whiteToMove;
    ply++;
  }

  int generateLegalMoves(Move out[128]) const {
    int count = 0;
    const bool w = whiteToMove;

    auto tryAdd = [&](const int from, const int to, const uint8_t promo = 0) {
      if (count >= 128) return;
      Move m{static_cast<uint8_t>(from), static_cast<uint8_t>(to), promo};
      Position next = *this;
      next.applyUnchecked(m);
      if (!next.isKingInCheck(w)) {
        out[count++] = m;
      }
    };

    for (int i = 0; i < 64; ++i) {
      const int8_t p = sq[i];
      if (p == EMPTY || isWhite(p) != w) continue;
      const int r = i / 8;
      const int c = i % 8;
      const int pt = absType(p);

      if (pt == 1) {
        // Pawn
        const int dir = w ? -1 : 1;
        const int startR = w ? 6 : 1;
        const int promoR = w ? 0 : 7;
        const int r1 = r + dir;
        if (r1 >= 0 && r1 < 8) {
          auto addPawn = [&](const int to) {
            if (r1 == promoR) {
              for (uint8_t pr = 5; pr >= 2; --pr) tryAdd(i, to, pr);
            } else {
              tryAdd(i, to, 0);
            }
          };
          const int fwd = r1 * 8 + c;
          if (sq[fwd] == EMPTY) {
            addPawn(fwd);
            if (r == startR) {
              const int fwd2 = (r + 2 * dir) * 8 + c;
              if (sq[fwd2] == EMPTY) tryAdd(i, fwd2);
            }
          }
          for (int dc : {-1, 1}) {
            const int nc = c + dc;
            if (nc < 0 || nc >= 8) continue;
            const int cap = r1 * 8 + nc;
            const int8_t target = sq[cap];
            if ((target != EMPTY && isWhite(target) != w) || cap == epSq) {
              addPawn(cap);
            }
          }
        }
      } else if (pt == 2) {
        // Knight
        static constexpr int dr[8] = {-2, -2, -1, -1, 1, 1, 2, 2};
        static constexpr int dc[8] = {-1, 1, -2, 2, -2, 2, -1, 1};
        for (int k = 0; k < 8; ++k) {
          const int nr = r + dr[k];
          const int nc = c + dc[k];
          if (nr < 0 || nr >= 8 || nc < 0 || nc >= 8) continue;
          const int8_t t = sq[nr * 8 + nc];
          if (t == EMPTY || isWhite(t) != w) tryAdd(i, nr * 8 + nc);
        }
      } else if (pt == 3 || pt == 4 || pt == 5) {
        // Bishop / Rook / Queen
        static constexpr int dr[8] = {-1, 1, 0, 0, -1, -1, 1, 1};
        static constexpr int dc[8] = {0, 0, -1, 1, -1, 1, -1, 1};
        const int dStart = (pt == 3) ? 4 : 0;
        const int dEnd = (pt == 4) ? 4 : 8;
        for (int d = dStart; d < dEnd; ++d) {
          int nr = r + dr[d];
          int nc = c + dc[d];
          while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
            const int to = nr * 8 + nc;
            const int8_t t = sq[to];
            if (t == EMPTY) {
              tryAdd(i, to);
            } else {
              if (isWhite(t) != w) tryAdd(i, to);
              break;
            }
            nr += dr[d];
            nc += dc[d];
          }
        }
      } else if (pt == 6) {
        // King normal moves
        for (int dr = -1; dr <= 1; ++dr) {
          for (int dc = -1; dc <= 1; ++dc) {
            if (dr == 0 && dc == 0) continue;
            const int nr = r + dr;
            const int nc = c + dc;
            if (nr < 0 || nr >= 8 || nc < 0 || nc >= 8) continue;
            const int to = nr * 8 + nc;
            const int8_t t = sq[to];
            if (t == EMPTY || isWhite(t) != w) tryAdd(i, to);
          }
        }
        // Castling
        if (w && i == 60 && !isSquareAttacked(60, false)) {
          if ((castleRights & 0x01u) && sq[61] == EMPTY && sq[62] == EMPTY && sq[63] == W_ROOK &&
              !isSquareAttacked(61, false) && !isSquareAttacked(62, false)) {
            tryAdd(60, 62);
          }
          if ((castleRights & 0x02u) && sq[59] == EMPTY && sq[58] == EMPTY && sq[57] == EMPTY && sq[56] == W_ROOK &&
              !isSquareAttacked(59, false) && !isSquareAttacked(58, false)) {
            tryAdd(60, 58);
          }
        } else if (!w && i == 4 && !isSquareAttacked(4, true)) {
          if ((castleRights & 0x04u) && sq[5] == EMPTY && sq[6] == EMPTY && sq[7] == B_ROOK &&
              !isSquareAttacked(5, true) && !isSquareAttacked(6, true)) {
            tryAdd(4, 6);
          }
          if ((castleRights & 0x08u) && sq[3] == EMPTY && sq[2] == EMPTY && sq[1] == EMPTY && sq[0] == B_ROOK &&
              !isSquareAttacked(3, true) && !isSquareAttacked(2, true)) {
            tryAdd(4, 2);
          }
        }
      }
    }
    return count;
  }

  bool isInsufficientMaterial() const {
    int wn = 0, wb = 0, bn = 0, bb = 0;
    int wBCol = -1, bBCol = -1;
    for (int i = 0; i < 64; ++i) {
      const int8_t p = sq[i];
      if (p == EMPTY) continue;
      const int pt = absType(p);
      if (pt == 1 || pt == 4 || pt == 5) return false;
      if (pt == 2) {
        if (isWhite(p)) ++wn;
        else ++bn;
      } else if (pt == 3) {
        const int col = ((i / 8) + (i % 8)) & 1;
        if (isWhite(p)) {
          ++wb;
          wBCol = col;
        } else {
          ++bb;
          bBCol = col;
        }
      }
    }
    const int minors = wn + wb + bn + bb;
    if (minors <= 1) return true;
    return minors == 2 && wb == 1 && bb == 1 && wBCol == bBCol;
  }

  bool makeMove(const Move& m) {
    Move legal[128];
    const int n = generateLegalMoves(legal);
    for (int i = 0; i < n; ++i) {
      if (legal[i].from == m.from && legal[i].to == m.to) {
        if (legal[i].promo == 0) {
          applyUnchecked(legal[i]);
          return true;
        }
        const uint8_t wantPromo = (m.promo == 0) ? 5 : m.promo;
        if (legal[i].promo == wantPromo) {
          applyUnchecked(legal[i]);
          return true;
        }
      }
    }
    return false;
  }

  Status getStatus() const {
    Move legal[128];
    const int n = generateLegalMoves(legal);
    const bool inCheck = isKingInCheck(whiteToMove);
    if (n == 0) return inCheck ? Status::Checkmate : Status::Stalemate;
    if (halfmoveClock >= 100) return Status::Draw50Move;
    if (isInsufficientMaterial()) return Status::DrawInsufficient;
    return inCheck ? Status::Check : Status::Playing;
  }

  // Static evaluation from side-to-move's perspective (centipawns).
  int evaluate() const {
    static constexpr int vals[7] = {0, 100, 320, 330, 500, 900, 20000};
    static constexpr int centerBonus[8] = {0, 6, 12, 18, 18, 12, 6, 0};
    int score = 0;
    for (int i = 0; i < 64; ++i) {
      const int8_t p = sq[i];
      if (p == EMPTY) continue;
      const int pt = absType(p);
      const int r = i / 8;
      const int c = i % 8;
      int v = vals[pt];
      if (pt >= 1 && pt <= 5) {
        v += centerBonus[r] + centerBonus[c];
        if (pt == 1) {
          // Encourage pawn advancement
          v += isWhite(p) ? (6 - r) * 8 : (r - 1) * 8;
        }
      }
      score += isWhite(p) ? v : -v;
    }
    return whiteToMove ? score : -score;
  }

  int negamax(const int depth, int alpha, int beta) const {
    Move moves[128];
    const int n = generateLegalMoves(moves);
    if (n == 0) {
      return isKingInCheck(whiteToMove) ? (-18000 - depth * 100) : 0;
    }
    if (halfmoveClock >= 100 || isInsufficientMaterial()) return 0;
    if (depth <= 0) return evaluate();

    // Order captures and queen promotions first for fast alpha-beta pruning
    int capEnd = 0;
    for (int i = 0; i < n; ++i) {
      if (sq[moves[i].to] != EMPTY || moves[i].promo == 5) {
        std::swap(moves[i], moves[capEnd++]);
      }
    }

    int best = -30000;
    for (int i = 0; i < n; ++i) {
      Position next = *this;
      next.applyUnchecked(moves[i]);
      const int sc = -next.negamax(depth - 1, -beta, -alpha);
      if (sc > best) best = sc;
      if (best > alpha) alpha = best;
      if (alpha >= beta) break;
    }
    return best;
  }

  bool findBestMove(Move& out, const int depth = 2) const {
    Move moves[128];
    const int n = generateLegalMoves(moves);
    if (n == 0 || halfmoveClock >= 100 || isInsufficientMaterial()) return false;
    int capEnd = 0;
    for (int i = 0; i < n; ++i) {
      if (sq[moves[i].to] != EMPTY || moves[i].promo == 5) std::swap(moves[i], moves[capEnd++]);
    }
    int bestScore = -30000;
    int alpha = -30000;
    const int beta = 30000;
    out = moves[0];
    for (int i = 0; i < n; ++i) {
      Position next = *this;
      next.applyUnchecked(moves[i]);
      const int sc = -next.negamax(depth - 1, -beta, -alpha);
      if (sc > bestScore) {
        bestScore = sc;
        out = moves[i];
      }
      if (bestScore > alpha) alpha = bestScore;
    }
    return true;
  }
};

inline void formatSquare(const uint8_t sqIdx, char out[3]) {
  out[0] = static_cast<char>('a' + (sqIdx % 8));
  out[1] = static_cast<char>('8' - (sqIdx / 8));
  out[2] = '\0';
}

inline char pieceLetter(const int8_t p) {
  switch (Position::absType(p)) {
    case 1: return 'P';
    case 2: return 'N';
    case 3: return 'B';
    case 4: return 'R';
    case 5: return 'Q';
    case 6: return 'K';
    default: return ' ';
  }
}

}  // namespace chess
