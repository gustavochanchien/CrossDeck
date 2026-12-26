#pragma once
#include <BoardConfig.h>
#include <FreeInkUIGfxRenderer.h>

#include <algorithm>

#include "UITheme.h"

// Merges the active UITheme's shape (row gaps, radii, insets, selection
// style) with the uiScale-derived sizes into FreeInkUI theme tokens: the
// theme says what lists look like, the scale says how big they are.
// Everything read here is plain data from ThemeMetrics — the same values an
// SD-card theme file will eventually supply.
inline freeink::ui::ThemeTokens uiThemeTokens(const freeink::ui::GfxRendererTarget& target) {
  namespace fui = freeink::ui;
  const ThemeMetrics& metrics = UITheme::getInstance().getMetrics();

  fui::ThemeTokens tokens = fui::themeTokensForLineHeight(target.lineHeight(fui::GfxRendererTarget::FONT_BODY));
  // Button-device lists retain the theme's preferred density. The SDK still
  // grows individual rows for wrapping, subtitles and icons.
  if (!BoardConfig::hasTouch()) tokens.listMinRowHeight = static_cast<int16_t>(metrics.listRowHeight);
  tokens.listRowGap = static_cast<int16_t>(metrics.listRowGap);
  tokens.listRowRadius = static_cast<uint8_t>(metrics.listRowRadius);
  tokens.listInset = static_cast<int16_t>(metrics.listInset);
  tokens.listSidePadding = static_cast<int16_t>(metrics.listSidePadding);
  tokens.listSelectionStyle = static_cast<fui::SelectionStyle>(metrics.listSelectionStyle);
  tokens.listScrollWidth = static_cast<int16_t>(metrics.listScrollWidth);
  tokens.listScrollSide = static_cast<uint8_t>(metrics.listScrollSide);
  // No extra scroll-track inset: the bezel is already compensated once at the
  // frame level (GfxRendererTarget::deviceContext() feeds the board's
  // viewable insets into the fui safe area, and every list band derives from
  // safeRect()). Adding the same inset here doubled the compensation and
  // floated the track a full bezel-width inside the visible edge.
  tokens.listScrollInset = 0;
  // Screen::header()/status() band height. Without this the SDK's
  // line-height-derived default applies and fui-drawn headers (OPDS) come out
  // a different height than every GUI.drawHeader band.
  tokens.headerHeight = static_cast<int16_t>(metrics.headerHeight);
  tokens.headerSidePadding = static_cast<int16_t>(metrics.headerSidePadding);
  tokens.headerUnderline = static_cast<uint8_t>(metrics.headerUnderlineSize);
  tokens.headerTitleAlign = static_cast<fui::TextAlign>(metrics.headerTitleAlign);
  // Control-panel shape (sheet corners, tiles, step buttons, capsule slider),
  // so the control center follows the theme like every list and header does.
  tokens.controlRadius = static_cast<uint8_t>(metrics.controlRadius);
  tokens.sheetRadius = static_cast<uint8_t>(metrics.sheetRadius);
  tokens.capsuleRadius = static_cast<uint8_t>(metrics.capsuleRadius);
  tokens.bodyText.bold = metrics.listTitleBold;

  if (SETTINGS.efficientMode != 0) {
    // Low-ink e-ink list navigation: a crisp 12x18 triangle cursor (~108 px)
    // instead of a full-width black invert or dithered gray pill (~8,800-35,000 px),
    // plus square corners to skip rounded-arc scan loops.
    tokens.listSelectionStyle = fui::SelectionStyle::Triangle;
    tokens.listInset = std::min<int16_t>(tokens.listInset, 12);
    tokens.listSidePadding = std::max<int16_t>(tokens.listSidePadding, 18);
    tokens.listRowRadius = 0;
    tokens.controlRadius = 0;
    tokens.sheetRadius = 0;
    tokens.capsuleRadius = 0;
  }

  // Keep list rows, Efficient Mode selection triangles, and scroll tracks clear
  // of edge side-button hint pills on non-touch edge-button boards (X3, X4 Classic).
  const bool edgeSideHints =
      !BoardConfig::hasTouch() && BoardConfig::hasHorizontalKeys() &&
      (BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3 ||
       BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3Uc8279 ||
       BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4Classic);
  if (edgeSideHints) {
    const int16_t sideClearance = static_cast<int16_t>(metrics.sideButtonHintsWidth + 4);
    tokens.listInset = std::max<int16_t>(tokens.listInset, sideClearance);
    tokens.listScrollInset = std::max<int16_t>(tokens.listScrollInset, sideClearance);
  }
  return tokens;
}
