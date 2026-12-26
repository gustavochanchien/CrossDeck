#include "Magic8BallActivity.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalTiltSensor.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "components/UITheme.h"
#include "fontIds.h"

namespace apps {
namespace {

constexpr int OUTER_X = 28;
constexpr unsigned long IMU_POLL_MS = 60;
constexpr unsigned long SHAKE_COOLDOWN_MS = 750;

constexpr const char* ANSWERS[20] = {
    "It is\ncertain.",          "It is\ndecidedly so.",      "Without\na doubt.",          "Yes,\ndefinitely.",
    "You may\nrely on it.",      "As I see it,\nyes.",        "Most\nlikely.",              "Outlook\ngood.",
    "Yes.",                      "Signs point\nto yes.",      "Reply hazy,\ntry again.",    "Ask again\nlater.",
    "Better not\ntell you now.", "Cannot\npredict now.",      "Concentrate\nand ask again.", "Don't count\non it.",
    "My reply\nis no.",          "My sources\nsay no.",       "Outlook not\nso good.",      "Very\ndoubtful.",
};

uint32_t nextRand() {
#ifndef SIMULATOR
  return esp_random();
#else
  return static_cast<uint32_t>(std::rand());
#endif
}

}  // namespace

void Magic8BallActivity::onEnter() {
  Activity::onEnter();
  answerIdx = -1;
  shakeCount = 0;
  hasPrevAccel = false;
  lastPollMs = millis();
  lastShakeMs = 0;
#ifndef SIMULATOR
  imuActive = halTiltSensor.acquireAppSensor();
#else
  imuActive = false;
#endif
  requestUpdate();
}

void Magic8BallActivity::onExit() {
#ifndef SIMULATOR
  if (imuActive) {
    halTiltSensor.releaseAppSensor();
    imuActive = false;
  }
#endif
  Activity::onExit();
}

void Magic8BallActivity::triggerShake() {
  {
    RenderLock lock(*this);
    int next = static_cast<int>(nextRand() % 20u);
    if (next == answerIdx) next = (next + 1) % 20;
    answerIdx = next;
    shakeCount++;
    lastShakeMs = millis();
  }
  requestUpdate();
}

void Magic8BallActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }

  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasPressed(navRight)) {
    triggerShake();
    return;
  }
  if (mappedInput.wasPressed(navLeft)) {
    {
      RenderLock lock(*this);
      answerIdx = -1;  // Reset to classic "8" face
    }
    requestUpdate();
    return;
  }

#ifndef SIMULATOR
  if (imuActive) {
    const unsigned long now = millis();
    if (now - lastPollMs >= IMU_POLL_MS) {
      lastPollMs = now;
      float ax = 0.0f, ay = 0.0f, az = -1.0f;
      if (halTiltSensor.readAccel(ax, ay, az)) {
        const float mag = std::sqrt(ax * ax + ay * ay + az * az);
        float delta = 0.0f;
        if (hasPrevAccel) {
          const float dx = ax - prevAx;
          const float dy = ay - prevAy;
          const float dz = az - prevAz;
          delta = std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        prevAx = ax;
        prevAy = ay;
        prevAz = az;
        hasPrevAccel = true;

        if ((mag > 1.72f || delta > 0.95f) && (now - lastShakeMs >= SHAKE_COOLDOWN_MS)) {
          triggerShake();
        }
      }
    }
  }
#endif
}

void Magic8BallActivity::render(RenderLock&&) {
  renderer.clearScreen(0xFF);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "Magic 8-Ball", true, EpdFontFamily::BOLD);
  const char* imuTag = imuActive ? "IMU Shake Ready" : "Tap Select to Shake";
  const int iw = renderer.getTextWidth(SMALL_FONT_ID, imuTag);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - iw, headerY + 6, imuTag, true);

  const int divY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  renderer.drawLine(safe.x + OUTER_X, divY, safe.x + safe.width - OUTER_X, divY, true);

  const int areaTop = divY + 18;
  const int areaBottom = safe.y + safe.height - metrics.buttonHintsHeight - 48;
  const int ballD = std::min(360, std::min(contentW - 12, areaBottom - areaTop - 24));
  const int ballR = ballD / 2;
  const int cx = safe.x + safe.width / 2;
  const int cy = areaTop + (areaBottom - areaTop) / 2;

  // Solid black 8-ball outer sphere
  renderer.fillRoundedRect(cx - ballR, cy - ballR, ballD, ballD, ballR, Color::Black);

  // Subtle specular highlight dot well inside the upper-left sphere rim
  renderer.fillRoundedRect(cx - (ballR * 52) / 100, cy - (ballR * 58) / 100, 26, 12, 6, Color::White);

  // Inner answer window circle
  const int winR = (ballR * 60) / 100;
  renderer.fillRoundedRect(cx - winR, cy - winR, winR * 2, winR * 2, winR, Color::White);
  renderer.drawRoundedRect(cx - winR + 4, cy - winR + 4, (winR - 4) * 2, (winR - 4) * 2, 2, winR - 4, true);

  if (answerIdx < 0) {
    // Classic bold "8" medallion drawn cleanly with stacked rings
    const int rTop = winR / 3;
    const int rBot = (winR * 40) / 100;
    const int topY = cy - rBot + 6;
    const int botY = cy + rTop - 2;
    renderer.fillRoundedRect(cx - rTop, topY - rTop, rTop * 2, rTop * 2, rTop, Color::Black);
    renderer.fillRoundedRect(cx - rTop + 10, topY - rTop + 10, (rTop - 10) * 2, (rTop - 10) * 2, rTop - 10,
                             Color::White);
    renderer.fillRoundedRect(cx - rBot, botY - rBot, rBot * 2, rBot * 2, rBot, Color::Black);
    renderer.fillRoundedRect(cx - rBot + 11, botY - rBot + 11, (rBot - 11) * 2, (rBot - 11) * 2, rBot - 11,
                             Color::White);
  } else {
    // Classic mystic triangle outline inside the white window + crisp answer text
    const int triHalf = (winR * 80) / 100;
    const int triTopY = cy - (winR * 44) / 100;
    const int triBotY = cy + (winR * 76) / 100;
    renderer.drawLine(cx - triHalf, triTopY, cx + triHalf, triTopY, 2, true);
    renderer.drawLine(cx - triHalf, triTopY, cx, triBotY, 2, true);
    renderer.drawLine(cx + triHalf, triTopY, cx, triBotY, 2, true);

    const std::string ans = ANSWERS[answerIdx];
    const size_t nl = ans.find('\n');
    const int lh = renderer.getLineHeight(SMALL_FONT_ID);
    if (nl == std::string::npos) {
      const int tw = renderer.getTextWidth(UI_10_FONT_ID, ans.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, cx - tw / 2, triTopY + 26, ans.c_str(), true, EpdFontFamily::BOLD);
    } else {
      const std::string l1 = ans.substr(0, nl);
      const std::string l2 = ans.substr(nl + 1);
      const int w1 = renderer.getTextWidth(SMALL_FONT_ID, l1.c_str(), EpdFontFamily::BOLD);
      const int w2 = renderer.getTextWidth(SMALL_FONT_ID, l2.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, cx - w1 / 2, triTopY + 14, l1.c_str(), true, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, cx - w2 / 2, triTopY + 18 + lh, l2.c_str(), true, EpdFontFamily::BOLD);
    }
  }

  char foot[64];
  if (answerIdx < 0) {
    std::snprintf(foot, sizeof(foot), "Ask a yes/no question, then shake or press Select");
  } else {
    std::snprintf(foot, sizeof(foot), "Shake #%lu · Shake again or press Select",
                  static_cast<unsigned long>(shakeCount));
  }
  const int fw = renderer.getTextWidth(SMALL_FONT_ID, foot);
  renderer.drawText(SMALL_FONT_ID, safe.x + std::max(OUTER_X, (safe.width - fw) / 2), areaBottom + 8, foot, true);

  const auto hints = mappedInput.mapMenuHints("Back", "Shake", "", "", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace apps
