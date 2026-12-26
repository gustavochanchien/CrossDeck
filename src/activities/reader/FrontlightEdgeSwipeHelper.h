#pragma once

#include <BoardConfig.h>

#if FREEINK_CAP_FRONTLIGHT

#include <GfxRenderer.h>
#include <HalFrontlight.h>
#include <HalGPIO.h>
#include <I18n.h>

#include <cstdio>

#include "CrossPointSettings.h"
#include "FrontlightEdgeSwipe.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "util/SlideSwitch.h"

namespace frontlightedge {

// Runs one reader loop tick of vertical edge-swipe frontlight control.
// Returns true while dragging or on the release frame after an active drag,
// instructing the caller to suppress page turns, taps, and word selection.
inline bool handleReaderLoop(Controller& controller, FeedbackState& feedback, const GfxRenderer& renderer,
                             const MappedInputManager& input, const bool allowInput, const unsigned long nowMs,
                             bool& outRequestUpdate) {
  if (feedback.tick(nowMs)) {
    outRequestUpdate = true;
  }

  if (!allowInput || !SETTINGS.frontlightEdgeSwipe || !input.hasTouch() || !Frontlight.present()) {
    controller.reset();
    return false;
  }

  int heldX = 0;
  int heldY = 0;
  const bool isHeld = input.isScreenTouchHeld(heldX, heldY);

  Sample sample;
  sample.isHeld = isHeld;
  sample.x = heldX;
  sample.y = heldY;
  sample.screenWidth = renderer.getScreenWidth();
  sample.screenHeight = renderer.getScreenHeight();
  sample.hasWarmth = Frontlight.hasColorTemperature();
  sample.allowTurnOff = !slideSwitchOwnsLight();
  sample.currentBrightness = Frontlight.brightness();
  sample.currentWarmth = Frontlight.warmth();
  sample.currentOn = Frontlight.isOn();

  const UpdateResult res = controller.update(sample);

  if (res.applyLive) {
    if (res.edge == Edge::Left) {
      if (res.level == 0 && sample.allowTurnOff) {
        Frontlight.setOn(false);
      } else {
        Frontlight.setBrightness(res.level);
        if (!Frontlight.isOn() && sample.allowTurnOff) {
          Frontlight.setOn(true);
        }
      }
    } else if (res.edge == Edge::Right) {
      Frontlight.setWarmth(res.level);
    }
  }

  if (res.consumedRelease) {
    gpio.suppressTouchContact();
    if (res.persist) {
      if (res.edge == Edge::Left) {
        if (res.level > 0) {
          SETTINGS.frontlightBrightness = res.level;
          if (sample.allowTurnOff) SETTINGS.frontlightOn = 1;
        } else if (sample.allowTurnOff) {
          SETTINGS.frontlightOn = 0;
        }
      } else if (res.edge == Edge::Right) {
        SETTINGS.frontlightWarmth = res.level;
      }
      SETTINGS.saveToFile();
    } else if (res.edge == Edge::Left && res.level == 0 && sample.allowTurnOff) {
      // Started off, dragged up, then returned to 0%: restore remembered brightness level.
      Frontlight.setBrightness(SETTINGS.frontlightBrightness);
    }

    if (res.showFeedback) {
      feedback.show(res.edge, res.level, nowMs);
      outRequestUpdate = true;
    }
    return true;
  }

  return res.active;
}

inline void drawReaderFeedback(const GfxRenderer& renderer, const FeedbackState& feedback) {
  const auto snap = feedback.snapshot();
  if (!snap.visible) return;
  char label[32];
  if (snap.edge == Edge::Right) {
    snprintf(label, sizeof(label), "%s: %u%%", tr(STR_WARMTH), static_cast<unsigned>(snap.level));
  } else if (snap.level == 0) {
    snprintf(label, sizeof(label), "%s: %s", tr(STR_BRIGHTNESS), tr(STR_STATE_OFF));
  } else {
    snprintf(label, sizeof(label), "%s: %u%%", tr(STR_BRIGHTNESS), static_cast<unsigned>(snap.level));
  }
  GUI.drawPopup(renderer, label);
}

}  // namespace frontlightedge

#endif  // FREEINK_CAP_FRONTLIGHT
