#include "CalculatorActivity.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cstdio>

#include "CalcEngine.h"
#include "GridNav.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace apps {
namespace {

constexpr int OUTER_X = 34;

struct KeyDef {
  const char* label;
  const char* insert;  // nullptr for special actions
};

constexpr KeyDef KEYPAD[6][4] = {
    {{"AC", nullptr}, {"DEL", nullptr}, {"(", "("}, {")", ")"}},
    {{"sqrt", "sqrt("}, {"^", "^"}, {"%", "%"}, {"/", "/"}},
    {{"7", "7"}, {"8", "8"}, {"9", "9"}, {"*", "*"}},
    {{"4", "4"}, {"5", "5"}, {"6", "6"}, {"-", "-"}},
    {{"1", "1"}, {"2", "2"}, {"3", "3"}, {"+", "+"}},
    {{"0", "0"}, {".", "."}, {"ANS", "ANS"}, {"=", nullptr}},
};

bool isOperatorChar(const char c) { return c == '+' || c == '-' || c == '*' || c == '/' || c == '^' || c == '%'; }

}  // namespace

void CalculatorActivity::onEnter() {
  Activity::onEnter();
  selRow = 2;
  selCol = 0;
  expr.clear();
  statusLine = "0";
  lastAns = 0.0;
  justEvaluated = false;
  tape.clear();
  requestUpdate();
}

void CalculatorActivity::pressCurrentKey() {
  const KeyDef& k = KEYPAD[selRow][selCol];
  if (std::strcmp(k.label, "AC") == 0) {
    expr.clear();
    statusLine = "0";
    justEvaluated = false;
    return;
  }
  if (std::strcmp(k.label, "DEL") == 0) {
    if (!expr.empty()) {
      if (expr.size() >= 5 && expr.compare(expr.size() - 5, 5, "sqrt(") == 0) {
        expr.erase(expr.size() - 5);
      } else if (expr.size() >= 3 && expr.compare(expr.size() - 3, 3, "ANS") == 0) {
        expr.erase(expr.size() - 3);
      } else {
        expr.pop_back();
      }
    }
    justEvaluated = false;
    return;
  }
  if (std::strcmp(k.label, "=") == 0) {
    if (expr.empty()) return;
    const calc::EvalResult r = calc::evaluate(expr, lastAns);
    if (r.ok) {
      tape.push_back(expr + " = " + r.formatted);
      if (tape.size() > 4) tape.erase(tape.begin());
      lastAns = r.value;
      statusLine = r.formatted;
      expr = r.formatted;
      justEvaluated = true;
    } else {
      statusLine = r.error;
      justEvaluated = false;
    }
    return;
  }

  // Insert token
  if (justEvaluated && k.insert && !isOperatorChar(k.insert[0])) {
    expr.clear();
  }
  justEvaluated = false;
  if (k.insert && expr.size() + std::strlen(k.insert) <= 48) {
    expr += k.insert;
  }
}

void CalculatorActivity::loop() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    finishAfterBackPress();
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (mappedInput.wasPressed(navUp)) {
    GridNav::stepUp(selCol, selRow, COLS, ROWS);
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(navDown)) {
    GridNav::stepDown(selCol, selRow, COLS, ROWS);
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(navLeft)) {
    GridNav::stepLeft(selCol, selRow, COLS, ROWS);
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(navRight)) {
    GridNav::stepRight(selCol, selRow, COLS, ROWS);
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    pressCurrentKey();
    requestUpdate();
    return;
  }
}

void CalculatorActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "Calculator", true, EpdFontFamily::BOLD);
  char ansBuf[32];
  std::snprintf(ansBuf, sizeof(ansBuf), "ANS: %s", calc::formatNumber(lastAns).c_str());
  const int aw = renderer.getTextWidth(SMALL_FONT_ID, ansBuf);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - aw, headerY + 6, ansBuf, true);

  // Display + Tape Box
  const int dispTop = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 12;
  const int dispH = 166;
  renderer.fillRoundedRect(safe.x + OUTER_X, dispTop, contentW, dispH, 12, Color::White);
  renderer.drawRoundedRect(safe.x + OUTER_X, dispTop, contentW, dispH, 2, 12, true);

  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  int ty = dispTop + 10;
  for (size_t i = 0; i < tape.size() && i < 3; ++i) {
    const std::string& line = tape[tape.size() > 3 ? (tape.size() - 3 + i) : i];
    const std::string clipped = renderer.truncatedText(SMALL_FONT_ID, line.c_str(), contentW - 24);
    const int lw = renderer.getTextWidth(SMALL_FONT_ID, clipped.c_str());
    renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + contentW - 12 - lw, ty, clipped.c_str(), true);
    ty += smallH + 4;
  }

  // Active expression + result line at bottom of display box
  const std::string exprShow = expr.empty() ? "0" : expr;
  const std::string clippedExpr =
      renderer.truncatedText(UI_12_FONT_ID, exprShow.c_str(), contentW - 24, EpdFontFamily::BOLD);
  const int ew = renderer.getTextWidth(UI_12_FONT_ID, clippedExpr.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X + contentW - 12 - ew,
                    dispTop + dispH - renderer.getLineHeight(UI_12_FONT_ID) - 34, clippedExpr.c_str(), true,
                    EpdFontFamily::BOLD);

  const std::string clippedStat = renderer.truncatedText(UI_10_FONT_ID, statusLine.c_str(), contentW - 24);
  const int sw = renderer.getTextWidth(UI_10_FONT_ID, clippedStat.c_str());
  renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + contentW - 12 - sw,
                    dispTop + dispH - renderer.getLineHeight(UI_10_FONT_ID) - 8, clippedStat.c_str(), true);

  // 6x4 Keypad Grid
  const int gridTop = dispTop + dispH + 14;
  const int gridBottom = safe.y + safe.height - metrics.buttonHintsHeight - 14;
  const int gap = 8;
  const int keyW = (contentW - gap * (COLS - 1)) / COLS;
  const int keyH = std::max(44, (gridBottom - gridTop - gap * (ROWS - 1)) / ROWS);

  for (int r = 0; r < ROWS; ++r) {
    for (int c = 0; c < COLS; ++c) {
      const int kx = safe.x + OUTER_X + c * (keyW + gap);
      const int ky = gridTop + r * (keyH + gap);
      const bool sel = (r == selRow && c == selCol);
      const bool isEq = (r == 5 && c == 3);
      if (sel) {
        renderer.fillRoundedRect(kx, ky, keyW, keyH, 10, Color::Black);
      } else {
        renderer.fillRoundedRect(kx, ky, keyW, keyH, 10, Color::White);
        renderer.drawRoundedRect(kx, ky, keyW, keyH, isEq ? 3 : 1, 10, true);
      }
      const char* lbl = KEYPAD[r][c].label;
      const int fid = (std::strlen(lbl) > 2) ? UI_10_FONT_ID : UI_12_FONT_ID;
      const int tw = renderer.getTextWidth(fid, lbl, EpdFontFamily::BOLD);
      const int th = renderer.getLineHeight(fid);
      renderer.drawText(fid, kx + (keyW - tw) / 2, ky + (keyH - th) / 2, lbl, !sel, EpdFontFamily::BOLD);
    }
  }

  const auto hints = mappedInput.mapDirectionalMenuHints("Back", "Press", "Up", "Down", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace apps
