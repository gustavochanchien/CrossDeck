#pragma once

#include <Epub.h>
#include <Epub/Page.h>
#include <Epub/PageLink.h>
#include <I18n.h>

#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"

// Footnote reference selection overlaid on the current reader page with an
// inline preview card. Direction buttons move between markers, updating both
// the highlight and inline preview; Confirm jumps to the full footnote, Back
// returns to the reader without reloading the chapter.
class EpubReaderFootnoteSelectActivity final : public Activity {
 public:
  explicit EpubReaderFootnoteSelectActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                            std::unique_ptr<Page> page, const Epub* epub, int currentSpineIndex,
                                            int marginLeft, int marginTop, std::string initialHref = {})
      : Activity("EpubReaderFootnoteSelect", renderer, mappedInput),
        page(std::move(page)),
        epub(epub),
        currentSpineIndex(currentSpineIndex),
        marginLeft(marginLeft),
        marginTop(marginTop),
        initialHref(std::move(initialHref)) {}

 private:
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  void buildFootnoteLinks();
  void loadSelectedPreview();
  void performJump();
  void cancelSelection();
  bool drawHighlightWithSnapshot();
  void drawPreviewCard(int cardX, int cardY, int cardW, int cardH, const std::vector<std::string>& lines,
                       bool showMoreHint) const;
  void drawHints() const;

  std::unique_ptr<Page> page;
  const Epub* epub = nullptr;
  const int currentSpineIndex = 0;
  const int marginLeft;
  const int marginTop;
  std::string initialHref;

  struct FootnoteLink {
    const PageLink* link;
    const FootnoteEntry* footnote;
  };
  std::vector<FootnoteLink> footnoteLinks;
  int selected = 0;

  // Bounded inline preview for the currently highlighted footnote.
  std::string previewText;
  bool previewTruncated = false;
  bool previewAvailable = false;
  int previewLoadedIdx = -1;

  // Differential highlight repaint: pixels under the current highlight box.
  static constexpr size_t SNAPSHOT_CAPACITY = 4096;
  std::unique_ptr<uint8_t[]> snapshot;
  int16_t snapshotX = 0;
  int16_t snapshotY = 0;
  int16_t snapshotW = 0;
  int16_t snapshotH = 0;
  int snapshotIdx = -1;

  // Last rendered preview card rectangle (used for touch hit-testing and
  // deciding when differential repaint is safe).
  int16_t prevCardX = 0;
  int16_t prevCardY = 0;
  int16_t prevCardW = 0;
  int16_t prevCardH = 0;
  bool hasCardRect = false;

  unsigned long lastHorizontalMoveTime = 0;
};
