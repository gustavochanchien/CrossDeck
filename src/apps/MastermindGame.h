#pragma once

#include <array>
#include <cstdint>

namespace mastermind {

static constexpr int CODE_LEN = 4;
static constexpr int NUM_SYMBOLS = 6;
static constexpr int MAX_GUESSES = 10;

using Code = std::array<uint8_t, CODE_LEN>;

struct Feedback {
  uint8_t exact = 0;    // Right symbol in right slot (black peg)
  uint8_t partial = 0;  // Right symbol in wrong slot (white peg)
};

struct GuessRow {
  Code code = {0, 0, 0, 0};
  Feedback fb{};
};

inline Feedback evaluateGuess(const Code& secret, const Code& guess) {
  Feedback fb{};
  uint8_t secCount[NUM_SYMBOLS] = {0};
  uint8_t gueCount[NUM_SYMBOLS] = {0};

  for (int i = 0; i < CODE_LEN; ++i) {
    if (guess[i] == secret[i]) {
      fb.exact++;
    } else {
      if (secret[i] < NUM_SYMBOLS) secCount[secret[i]]++;
      if (guess[i] < NUM_SYMBOLS) gueCount[guess[i]]++;
    }
  }
  for (int s = 0; s < NUM_SYMBOLS; ++s) {
    fb.partial = static_cast<uint8_t>(fb.partial + (secCount[s] < gueCount[s] ? secCount[s] : gueCount[s]));
  }
  return fb;
}

class Game {
 public:
  enum class Status : uint8_t {
    Playing = 0,
    Won = 1,
    Lost = 2,
  };

  void startWithSecret(const Code& sec) {
    secret = sec;
    for (int i = 0; i < CODE_LEN; ++i) {
      if (secret[i] >= NUM_SYMBOLS) secret[i] = static_cast<uint8_t>(secret[i] % NUM_SYMBOLS);
    }
    guessCount = 0;
    status = Status::Playing;
  }

  void startRandom(uint32_t seed) {
    if (seed == 0) seed = 0x4D415354u;
    Code sec{};
    for (int i = 0; i < CODE_LEN; ++i) {
      seed = seed * 1664525u + 1013904223u;
      sec[i] = static_cast<uint8_t>((seed >> 16) % NUM_SYMBOLS);
    }
    startWithSecret(sec);
  }

  bool submitGuess(const Code& guess) {
    if (status != Status::Playing || guessCount >= MAX_GUESSES) return false;
    GuessRow& row = history[guessCount++];
    row.code = guess;
    row.fb = evaluateGuess(secret, guess);
    if (row.fb.exact == CODE_LEN) {
      status = Status::Won;
    } else if (guessCount >= MAX_GUESSES) {
      status = Status::Lost;
    }
    return true;
  }

  Status getStatus() const { return status; }
  int count() const { return guessCount; }
  const GuessRow& row(const int idx) const { return history[idx]; }
  const Code& getSecret() const { return secret; }

 private:
  Code secret = {0, 1, 2, 3};
  GuessRow history[MAX_GUESSES];
  int guessCount = 0;
  Status status = Status::Playing;
};

}  // namespace mastermind
