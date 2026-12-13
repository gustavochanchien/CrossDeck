#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"
#include "util/AnkiStore.h"

class AnkiActivity final : public Activity {
 public:
  explicit AnkiActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Anki", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void prepareForSleep() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool handleHomeGesture() override {
    if (mode != Mode::DeckList) {
      flushPendingReviews();
      reloadDecks();
      mode = Mode::DeckList;
      partialFlipPending = false;
      requestUpdate();
      return true;
    }
    return false;
  }

 private:
  enum class Mode : uint8_t {
    DeckList = 0,
    Study = 1,
    SessionDone = 2,
  };

  Mode mode = Mode::DeckList;
  std::vector<anki::DeckInfo> decks;
  anki::Stats stats;
  int selectedDeck = 0;

  // Active study session
  anki::DeckInfo activeDeck;
  std::vector<anki::Card> queue;
  std::vector<anki::ReviewUpdate> pendingReviews;
  size_t currentIndex = 0;
  bool answerRevealed = false;
  uint16_t sessionReviewed = 0;
  bool partialFlipPending = false;
  Rect lastCardAndHintsRect{0, 0, 0, 0};

  void reloadDecks();
  void startDeck(int index);
  void flushPendingReviews();
  void applyRating(anki::Rating rating);
  void renderDeckList();
  void renderStudyCard();
  void renderSessionDone();
  void drawWrappedCenteredText(const std::string& text, int fontId, int x, int y, int w, int maxH, bool bold = false);
};
