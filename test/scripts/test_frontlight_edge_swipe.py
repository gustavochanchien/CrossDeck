#!/usr/bin/env python3
"""Host ASan/UBSan tests for #103 Touch Edge-Swipes for Frontlight Brightness & Warmth."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def compile_and_run(src_text: str, include_dirs: list[Path], extra_flags: list[str], tmp: Path, name: str) -> None:
    src = tmp / f"{name}.cpp"
    exe = tmp / name
    src.write_text(src_text, encoding="utf-8")
    cmd = [
        os.environ.get("CXX", "c++"),
        "-std=c++20",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fsanitize=address,undefined",
        "-fno-omit-frame-pointer",
        *extra_flags,
        *[f"-I{d}" for d in include_dirs],
        str(src),
        "-o",
        str(exe),
    ]
    build = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if build.returncode != 0:
        sys.stderr.write(f"Build failed for {name}:\n" + build.stdout + build.stderr)
        sys.exit(build.returncode)
    run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
    if run.returncode != 0:
        sys.stderr.write(f"Test failed for {name}:\n" + run.stdout + run.stderr)
        sys.exit(run.returncode)
    print(run.stdout.strip())


def run_core_cpp_harness() -> None:
    harness = r"""
#include <cassert>
#include <cstdio>

#include "activities/reader/FrontlightEdgeSwipe.h"

using namespace frontlightedge;

static Sample makeSample(bool held, int x, int y, int w, int h, bool hasWarmth, uint8_t br, uint8_t warm, bool on,
                         bool allowTurnOff = true) {
  Sample s;
  s.isHeld = held;
  s.x = x;
  s.y = y;
  s.screenWidth = w;
  s.screenHeight = h;
  s.hasWarmth = hasWarmth;
  s.allowTurnOff = allowTurnOff;
  s.currentBrightness = br;
  s.currentWarmth = warm;
  s.currentOn = on;
  return s;
}

int main() {
  // 1. Edge strip geometry (12% strip, min 40 px) in portrait (480x800) & landscape (800x480)
  assert(edgeStripWidth(480) == 57);
  assert(edgeStripWidth(800) == 96);
  assert(edgeStripWidth(200) == 40);
  assert(edgeStripWidth(0) == 0);

  assert(classifyEdge(0, 400, 480, 800, false) == Edge::Left);
  assert(classifyEdge(56, 400, 480, 800, false) == Edge::Left);
  assert(classifyEdge(57, 400, 480, 800, false) == Edge::None);
  assert(classifyEdge(470, 400, 480, 800, false) == Edge::None);  // no warmth -> right edge ignored
  assert(classifyEdge(423, 400, 480, 800, true) == Edge::Right);
  assert(classifyEdge(422, 400, 480, 800, true) == Edge::None);

  // 2. Left-edge brightness drag up & down, live apply during drag, single persist on release
  {
    Controller ctrl;
    uint8_t br = 40;
    bool on = true;
    int liveUpdates = 0;
    int persistCalls = 0;

    // Touch down inside left strip (x=20, y=500) -> armed, not active yet
    auto r = ctrl.update(makeSample(true, 20, 500, 480, 800, true, br, 50, on));
    assert(!r.active && !r.applyLive && !r.persist && !r.consumedRelease);

    // Small movement (< 28 px) -> still armed
    r = ctrl.update(makeSample(true, 22, 480, 480, 800, true, br, 50, on));
    assert(!r.active && !r.applyLive && !r.persist);

    // Deliberate vertical drag up (dy = -48 px on 480 px travel span -> +10% => 50%)
    r = ctrl.update(makeSample(true, 24, 452, 480, 800, true, br, 50, on));
    assert(r.active && r.edge == Edge::Left && r.applyLive && !r.persist);
    assert(r.level == 50 && r.lightOn);
    br = r.level;
    on = r.lightOn;
    ++liveUpdates;

    // Continue dragging up (dy = -144 px -> +30% => 70%)
    r = ctrl.update(makeSample(true, 30, 356, 480, 800, true, br, 50, on));
    assert(r.active && r.applyLive && !r.persist);
    assert(r.level == 70 && r.lightOn);
    br = r.level;
    ++liveUpdates;

    // Stationary frame at same y -> still active, no redundant live update
    r = ctrl.update(makeSample(true, 30, 356, 480, 800, true, br, 50, on));
    assert(r.active && !r.applyLive && !r.persist);

    // Release -> consumedRelease + persist ONCE + feedback pill
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, true, br, 50, on));
    assert(!r.active && r.consumedRelease && r.persist && r.showFeedback);
    assert(r.edge == Edge::Left && r.level == 70 && r.lightOn);
    ++persistCalls;

    // Next idle frame -> clean idle, no repeat persist
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, true, br, 50, on));
    assert(!r.active && !r.consumedRelease && !r.persist && !r.showFeedback);
    assert(liveUpdates == 2 && persistCalls == 1);
  }

  // 3. Right-edge warmth drag on dual-tone board, ignored on single-tone board
  {
    Controller ctrl;
    uint8_t warm = 50;
    auto r = ctrl.update(makeSample(true, 460, 500, 480, 800, true, 60, warm, true));
    assert(!r.active);
    // Drag up 96 px (20% of 480 px span) -> 70% warmth
    r = ctrl.update(makeSample(true, 458, 404, 480, 800, true, 60, warm, true));
    assert(r.active && r.edge == Edge::Right && r.applyLive && r.level == 70);
    warm = r.level;
    // Drag down 192 px below anchor (+40% down from 50 -> 10% warmth)
    r = ctrl.update(makeSample(true, 456, 692, 480, 800, true, 60, warm, true));
    assert(r.active && r.edge == Edge::Right && r.applyLive && r.level == 10);
    warm = r.level;
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, true, 60, warm, true));
    assert(r.consumedRelease && r.persist && r.showFeedback && r.edge == Edge::Right && r.level == 10);

    // Single-tone board (hasWarmth = false): right edge drag must never trigger
    r = ctrl.update(makeSample(true, 460, 500, 480, 800, false, 60, 50, true));
    assert(!r.active);
    r = ctrl.update(makeSample(true, 460, 300, 480, 800, false, 60, 50, true));
    assert(!r.active && !r.applyLive);
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, false, 60, 50, true));
    assert(!r.consumedRelease && !r.persist && !r.showFeedback);
  }

  // 4. All 4 screen orientations via normalizedToLogical() -> left brightness & right warmth
  {
    const Orientation orientations[4] = {
        Orientation::Portrait,
        Orientation::LandscapeClockwise,
        Orientation::PortraitInverted,
        Orientation::LandscapeCounterClockwise,
    };
    const int panelW = 800;
    const int panelH = 480;

    for (Orientation ori : orientations) {
      // Find normalized coordinates that land on logical left edge (x~20) & logical right edge (x~w-20)
      // and drag logically upward (decreasing logical y).
      const auto findNormalized = [&](float targetLxFrac, float targetLyFrac, float& outNx, float& outNy) {
        switch (ori) {
          case Orientation::Portrait:
            // lx = 1 - ny, ly = nx
            outNx = targetLyFrac;
            outNy = 1.0f - targetLxFrac;
            break;
          case Orientation::PortraitInverted:
            // lx = ny, ly = 1 - nx
            outNx = 1.0f - targetLyFrac;
            outNy = targetLxFrac;
            break;
          case Orientation::LandscapeClockwise:
            // lx = 1 - nx, ly = 1 - ny
            outNx = 1.0f - targetLxFrac;
            outNy = 1.0f - targetLyFrac;
            break;
          case Orientation::LandscapeCounterClockwise:
            // lx = nx, ly = ny
            outNx = targetLxFrac;
            outNy = targetLyFrac;
            break;
        }
      };

      // Left edge brightness up
      {
        Controller ctrl;
        float nx0 = 0, ny0 = 0, nx1 = 0, ny1 = 0;
        findNormalized(0.05f, 0.75f, nx0, ny0);
        findNormalized(0.05f, 0.45f, nx1, ny1);
        const auto p0 = normalizedToLogical(nx0, ny0, panelW, panelH, ori);
        const auto p1 = normalizedToLogical(nx1, ny1, panelW, panelH, ori);
        assert(p1.y < p0.y);
        auto r = ctrl.update(makeSample(true, p0.x, p0.y, p0.width, p0.height, true, 30, 50, true));
        assert(!r.active);
        r = ctrl.update(makeSample(true, p1.x, p1.y, p1.width, p1.height, true, 30, 50, true));
        assert(r.active && r.edge == Edge::Left && r.applyLive && r.level > 70 && r.level <= 85);
        r = ctrl.update(makeSample(false, 0, 0, p1.width, p1.height, true, r.level, 50, true));
        assert(r.consumedRelease && r.persist && r.edge == Edge::Left);
      }

      // Right edge warmth down
      {
        Controller ctrl;
        float nx0 = 0, ny0 = 0, nx1 = 0, ny1 = 0;
        findNormalized(0.95f, 0.25f, nx0, ny0);
        findNormalized(0.95f, 0.55f, nx1, ny1);
        const auto p0 = normalizedToLogical(nx0, ny0, panelW, panelH, ori);
        const auto p1 = normalizedToLogical(nx1, ny1, panelW, panelH, ori);
        assert(p1.y > p0.y);
        auto r = ctrl.update(makeSample(true, p0.x, p0.y, p0.width, p0.height, true, 50, 70, true));
        assert(!r.active);
        r = ctrl.update(makeSample(true, p1.x, p1.y, p1.width, p1.height, true, 50, 70, true));
        assert(r.active && r.edge == Edge::Right && r.applyLive && r.level < 30);
        r = ctrl.update(makeSample(false, 0, 0, p1.width, p1.height, true, 50, r.level, true));
        assert(r.consumedRelease && r.persist && r.edge == Edge::Right);
      }
    }
  }

  // 5. Palm / stationary thumb rejection (#64)
  {
    Controller ctrl;
    for (int i = 0; i < 30; ++i) {
      const int jitterX = (i % 3) * 3;
      const int jitterY = (i % 5) * 4;  // max 16 px < 28 px activation threshold
      auto r = ctrl.update(makeSample(true, 10 + jitterX, 400 + jitterY, 480, 800, true, 50, 50, true));
      assert(!r.active && !r.applyLive && !r.persist);
    }
    auto r = ctrl.update(makeSample(false, 0, 0, 480, 800, true, 50, 50, true));
    assert(!r.consumedRelease && !r.persist && !r.showFeedback);
  }

  // 6. Horizontal page-turn swipe & shallow diagonal rejection
  {
    Controller ctrl;
    // Left-to-right page swipe starting inside the left strip
    auto r = ctrl.update(makeSample(true, 20, 400, 480, 800, true, 50, 50, true));
    assert(!r.active);
    r = ctrl.update(makeSample(true, 45, 405, 480, 800, true, 50, 50, true));  // dx=25, dy=5 -> rejected
    assert(!r.active);
    // Even if user later curves vertically, contact stays rejected
    r = ctrl.update(makeSample(true, 45, 250, 480, 800, true, 50, 50, true));
    assert(!r.active && !r.applyLive);
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, true, 50, 50, true));
    assert(!r.consumedRelease && !r.persist);

    // Shallow diagonal (|dy| = 30, |dx| = 25 -> |dy| <= 1.5*|dx|) must also reject
    r = ctrl.update(makeSample(true, 15, 400, 480, 800, true, 50, 50, true));
    r = ctrl.update(makeSample(true, 40, 370, 480, 800, true, 50, 50, true));  // 30*2=60 <= 25*3=75
    assert(!r.active && !r.applyLive);
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, true, 50, 50, true));
    assert(!r.consumedRelease && !r.persist);
  }

  // 7. Mid-screen touch drifting into edge strip must never hijack
  {
    Controller ctrl;
    auto r = ctrl.update(makeSample(true, 200, 500, 480, 800, true, 50, 50, true));
    assert(!r.active);
    r = ctrl.update(makeSample(true, 20, 300, 480, 800, true, 50, 50, true));
    assert(!r.active && !r.applyLive);
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, true, 50, 50, true));
    assert(!r.consumedRelease && !r.persist);
  }

  // 8. Zero turn-on (dragging up from Off) & zero turn-off (dragging down to 0)
  {
    Controller ctrl;
    // Start OFF (remembered brightness 60, currentOn = false)
    auto r = ctrl.update(makeSample(true, 18, 600, 480, 800, false, 60, 50, false));
    assert(!r.active);
    // Drag up 96 px (20% of 480 px span) -> turns ON at 20%
    r = ctrl.update(makeSample(true, 18, 504, 480, 800, false, 60, 50, false));
    assert(r.active && r.applyLive && r.lightOn && r.level == 20);
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, false, 20, 50, true));
    assert(r.consumedRelease && r.persist && r.lightOn && r.level == 20);

    // Now start ON at 20%, drag down 144 px (-30%) -> clamps to 0% and turns OFF
    r = ctrl.update(makeSample(true, 18, 300, 480, 800, false, 20, 50, true));
    r = ctrl.update(makeSample(true, 18, 444, 480, 800, false, 20, 50, true));
    assert(r.active && r.applyLive && !r.lightOn && r.level == 0);
    // Rail re-anchor check: pull back up 48 px (+10%) -> turns back ON immediately to 10%
    r = ctrl.update(makeSample(true, 18, 396, 480, 800, false, 20, 50, false));
    assert(r.active && r.applyLive && r.lightOn && r.level == 10);
    // Pull down 96 px -> back OFF at 0%
    r = ctrl.update(makeSample(true, 18, 492, 480, 800, false, 10, 50, true));
    assert(r.active && r.applyLive && !r.lightOn && r.level == 0);
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, false, 10, 50, false));
    assert(r.consumedRelease && r.persist && !r.lightOn && r.level == 0);
  }

  // 9. Slide-switch owns light (allowTurnOff = false): floor is 1%, lightOn unchanged
  {
    Controller ctrl;
    auto r = ctrl.update(makeSample(true, 18, 300, 480, 800, false, 15, 50, true, /*allowTurnOff=*/false));
    r = ctrl.update(makeSample(true, 18, 500, 480, 800, false, 15, 50, true, /*allowTurnOff=*/false));
    assert(r.active && r.applyLive && r.level == 1 && r.lightOn);
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, false, 1, 50, true, /*allowTurnOff=*/false));
    assert(r.consumedRelease && r.persist && r.level == 1 && r.lightOn);
  }

  // 10. Round-trip back to initial value -> consumes release & shows pill, skips redundant persist
  {
    Controller ctrl;
    auto r = ctrl.update(makeSample(true, 20, 500, 480, 800, false, 40, 50, true));
    r = ctrl.update(makeSample(true, 20, 404, 480, 800, false, 40, 50, true));  // 60%
    assert(r.active && r.level == 60);
    r = ctrl.update(makeSample(true, 20, 500, 480, 800, false, 60, 50, true));  // back to 40%
    assert(r.active && r.level == 40);
    r = ctrl.update(makeSample(false, 0, 0, 480, 800, false, 40, 50, true));
    assert(r.consumedRelease && r.showFeedback && !r.persist && r.level == 40);
  }

  // 11. FeedbackState timer + unsigned wrap-around safety
  {
    FeedbackState fb;
    assert(!fb.snapshot().visible);
    const unsigned long t0 = static_cast<unsigned long>(-500UL);
    fb.show(Edge::Right, 82, t0);
    auto snap = fb.snapshot();
    assert(snap.visible && snap.edge == Edge::Right && snap.level == 82);
    assert(!fb.tick(t0 + PILL_DURATION_MS - 1UL));
    assert(fb.snapshot().visible);
    assert(fb.tick(t0 + PILL_DURATION_MS));
    assert(!fb.snapshot().visible);
    assert(!fb.tick(t0 + PILL_DURATION_MS + 100UL));
  }

  std::printf("FrontlightEdgeSwipe core C++ tests PASSED (11/11 suites under ASan/UBSan)\n");
  return 0;
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        compile_and_run(harness, [ROOT / "src"], [], Path(tmp), "test_frontlight_edge_core")


def run_helper_integration_harness() -> None:
    """Compile and run FrontlightEdgeSwipeHelper.h with -DFREEINK_CAP_FRONTLIGHT=1 against mock HAL/UI stubs."""
    with tempfile.TemporaryDirectory() as tmp_str:
        tmp = Path(tmp_str)
        stubs = tmp / "stubs"
        (stubs / "components").mkdir(parents=True)
        (stubs / "util").mkdir(parents=True)

        (stubs / "BoardConfig.h").write_text("#pragma once\n#ifndef FREEINK_CAP_FRONTLIGHT\n#define FREEINK_CAP_FRONTLIGHT 1\n#endif\n", encoding="utf-8")
        (stubs / "GfxRenderer.h").write_text(
            """#pragma once
class GfxRenderer {
 public:
  int width = 480;
  int height = 800;
  int getScreenWidth() const { return width; }
  int getScreenHeight() const { return height; }
};
""",
            encoding="utf-8",
        )
        (stubs / "HalFrontlight.h").write_text(
            """#pragma once
#include <cstdint>
struct MockFrontlight {
  bool isPresent = true;
  bool hasWarm = true;
  uint8_t br = 50;
  uint8_t warm = 40;
  bool on = false;
  int setBrightnessCalls = 0;
  int setWarmthCalls = 0;
  int setOnCalls = 0;

  bool present() const { return isPresent; }
  bool hasColorTemperature() const { return hasWarm; }
  uint8_t brightness() const { return br; }
  uint8_t warmth() const { return warm; }
  bool isOn() const { return on; }
  void setBrightness(uint8_t v) { br = v > 100 ? 100 : v; ++setBrightnessCalls; }
  void setWarmth(uint8_t v) { warm = v > 100 ? 100 : v; ++setWarmthCalls; }
  void setOn(bool v) { on = v; ++setOnCalls; }
};
inline MockFrontlight gMockFrontlight;
#define Frontlight gMockFrontlight
""",
            encoding="utf-8",
        )
        (stubs / "HalGPIO.h").write_text(
            """#pragma once
struct MockGPIO {
  int suppressCalls = 0;
  void suppressTouchContact() { ++suppressCalls; }
};
inline MockGPIO gpio;
""",
            encoding="utf-8",
        )
        (stubs / "I18n.h").write_text(
            """#pragma once
enum class StrId { STR_BRIGHTNESS, STR_WARMTH, STR_STATE_OFF };
inline const char* tr(StrId id) {
  switch (id) {
    case StrId::STR_BRIGHTNESS: return "Brightness";
    case StrId::STR_WARMTH: return "Warmth";
    case StrId::STR_STATE_OFF: return "Off";
  }
  return "";
}
#define STR_BRIGHTNESS StrId::STR_BRIGHTNESS
#define STR_WARMTH StrId::STR_WARMTH
#define STR_STATE_OFF StrId::STR_STATE_OFF
""",
            encoding="utf-8",
        )
        (stubs / "CrossPointSettings.h").write_text(
            """#pragma once
#include <cstdint>
struct MockSettings {
  uint8_t frontlightEdgeSwipe = 1;
  uint8_t frontlightBrightness = 50;
  uint8_t frontlightWarmth = 40;
  uint8_t frontlightOn = 0;
  int saveCalls = 0;
  void saveToFile() { ++saveCalls; }
};
inline MockSettings SETTINGS;
""",
            encoding="utf-8",
        )
        (stubs / "MappedInputManager.h").write_text(
            """#pragma once
class MappedInputManager {
 public:
  bool touchCap = true;
  bool held = false;
  int heldX = 0;
  int heldY = 0;
  bool hasTouch() const { return touchCap; }
  bool isScreenTouchHeld(int& x, int& y) const {
    if (!held) return false;
    x = heldX;
    y = heldY;
    return true;
  }
};
""",
            encoding="utf-8",
        )
        (stubs / "components" / "UITheme.h").write_text(
            """#pragma once
#include <string>
class GfxRenderer;
struct MockGui {
  std::string lastPopup;
  int popupCalls = 0;
  void drawPopup(const GfxRenderer&, const char* text) {
    lastPopup = text ? text : "";
    ++popupCalls;
  }
};
inline MockGui GUI;
""",
            encoding="utf-8",
        )
        (stubs / "util" / "SlideSwitch.h").write_text(
            """#pragma once
inline bool gSlideSwitchOwnsLight = false;
inline bool slideSwitchOwnsLight() { return gSlideSwitchOwnsLight; }
""",
            encoding="utf-8",
        )

        harness = r"""
#include <cassert>
#include <cstdio>
#include <string>

#include "activities/reader/FrontlightEdgeSwipeHelper.h"

int main() {
  using namespace frontlightedge;
  GfxRenderer renderer;
  MappedInputManager input;
  Controller ctrl;
  FeedbackState fb;

  // 1. Drag up from Off on left edge: live HAL updates during drag, 0 saves during drag, 1 save on release
  {
    gMockFrontlight = MockFrontlight{};
    SETTINGS = MockSettings{};
    gpio = MockGPIO{};
    GUI = MockGui{};
    gSlideSwitchOwnsLight = false;
    bool reqUpdate = false;

    input.held = true;
    input.heldX = 16;
    input.heldY = 600;
    assert(!handleReaderLoop(ctrl, fb, renderer, input, true, 1000, reqUpdate));
    assert(!reqUpdate && SETTINGS.saveCalls == 0);

    input.heldY = 480;  // dy = -120 px on 480 px span -> +25% => 25%, turns light ON
    assert(handleReaderLoop(ctrl, fb, renderer, input, true, 1050, reqUpdate));
    assert(gMockFrontlight.on && gMockFrontlight.br == 25);
    assert(SETTINGS.saveCalls == 0 && !reqUpdate);

    input.heldY = 360;  // dy = -240 px -> +50% => 50%
    assert(handleReaderLoop(ctrl, fb, renderer, input, true, 1100, reqUpdate));
    assert(gMockFrontlight.on && gMockFrontlight.br == 50);
    assert(SETTINGS.saveCalls == 0 && !reqUpdate);

    // Release -> persists ONCE, suppresses touch contact, shows Brightness pill
    input.held = false;
    assert(handleReaderLoop(ctrl, fb, renderer, input, true, 1150, reqUpdate));
    assert(reqUpdate && SETTINGS.saveCalls == 1 && gpio.suppressCalls == 1);
    assert(SETTINGS.frontlightOn == 1 && SETTINGS.frontlightBrightness == 50);

    drawReaderFeedback(renderer, fb);
    assert(GUI.popupCalls == 1 && GUI.lastPopup == "Brightness: 50%");

    // Pill auto-dismisses cleanly after PILL_DURATION_MS
    reqUpdate = false;
    assert(!handleReaderLoop(ctrl, fb, renderer, input, true, 1150 + PILL_DURATION_MS, reqUpdate));
    assert(reqUpdate);
    drawReaderFeedback(renderer, fb);
    assert(GUI.popupCalls == 1);  // not drawn once dismissed
  }

  // 2. Drag down to 0% turns frontlight OFF and shows "Brightness: Off"
  {
    gMockFrontlight = MockFrontlight{};
    gMockFrontlight.on = true;
    gMockFrontlight.br = 20;
    SETTINGS = MockSettings{};
    SETTINGS.frontlightOn = 1;
    SETTINGS.frontlightBrightness = 20;
    GUI = MockGui{};
    bool reqUpdate = false;

    input.held = true;
    input.heldX = 20;
    input.heldY = 300;
    assert(!handleReaderLoop(ctrl, fb, renderer, input, true, 3000, reqUpdate));
    input.heldY = 500;  // down > 20% -> 0% (Off)
    assert(handleReaderLoop(ctrl, fb, renderer, input, true, 3050, reqUpdate));
    assert(!gMockFrontlight.on && SETTINGS.saveCalls == 0);
    input.held = false;
    assert(handleReaderLoop(ctrl, fb, renderer, input, true, 3100, reqUpdate));
    assert(reqUpdate && SETTINGS.saveCalls == 1 && SETTINGS.frontlightOn == 0);
    // Remembered brightness stays >= 1 (20%) for future toggle-on
    assert(SETTINGS.frontlightBrightness == 20);
    drawReaderFeedback(renderer, fb);
    assert(GUI.lastPopup == "Brightness: Off");
    fb.clear();
  }

  // 3. Right edge warmth drag updates warmth live & saves once on release
  {
    gMockFrontlight = MockFrontlight{};
    gMockFrontlight.on = true;
    gMockFrontlight.warm = 40;
    SETTINGS = MockSettings{};
    SETTINGS.frontlightWarmth = 40;
    GUI = MockGui{};
    bool reqUpdate = false;

    input.held = true;
    input.heldX = 460;
    input.heldY = 500;
    assert(!handleReaderLoop(ctrl, fb, renderer, input, true, 4000, reqUpdate));
    input.heldY = 308;  // dy = -192 px -> +40% => 80%
    assert(handleReaderLoop(ctrl, fb, renderer, input, true, 4050, reqUpdate));
    assert(gMockFrontlight.warm == 80 && SETTINGS.saveCalls == 0);
    input.held = false;
    assert(handleReaderLoop(ctrl, fb, renderer, input, true, 4100, reqUpdate));
    assert(reqUpdate && SETTINGS.saveCalls == 1 && SETTINGS.frontlightWarmth == 80);
    drawReaderFeedback(renderer, fb);
    assert(GUI.lastPopup == "Warmth: 80%");
    fb.clear();
  }

  // 4. Disabled via setting toggle -> completely inert
  {
    SETTINGS.frontlightEdgeSwipe = 0;
    SETTINGS.saveCalls = 0;
    bool reqUpdate = false;
    input.held = true;
    input.heldX = 16;
    input.heldY = 500;
    assert(!handleReaderLoop(ctrl, fb, renderer, input, true, 5000, reqUpdate));
    input.heldY = 300;
    assert(!handleReaderLoop(ctrl, fb, renderer, input, true, 5050, reqUpdate));
    input.held = false;
    assert(!handleReaderLoop(ctrl, fb, renderer, input, true, 5100, reqUpdate));
    assert(SETTINGS.saveCalls == 0 && !reqUpdate);
  }

  // 5. Slide-switch owns light -> never calls setOn, clamps brightness to 1%
  {
    gMockFrontlight = MockFrontlight{};
    gMockFrontlight.on = true;
    gMockFrontlight.br = 10;
    SETTINGS = MockSettings{};
    SETTINGS.frontlightOn = 1;
    SETTINGS.frontlightBrightness = 10;
    gSlideSwitchOwnsLight = true;
    bool reqUpdate = false;

    input.held = true;
    input.heldX = 16;
    input.heldY = 300;
    handleReaderLoop(ctrl, fb, renderer, input, true, 6000, reqUpdate);
    input.heldY = 550;
    assert(handleReaderLoop(ctrl, fb, renderer, input, true, 6050, reqUpdate));
    assert(gMockFrontlight.br == 1 && gMockFrontlight.setOnCalls == 0);
    input.held = false;
    assert(handleReaderLoop(ctrl, fb, renderer, input, true, 6100, reqUpdate));
    assert(SETTINGS.saveCalls == 1 && SETTINGS.frontlightBrightness == 1 && SETTINGS.frontlightOn == 1);
  }

  std::printf("FrontlightEdgeSwipeHelper (-DFREEINK_CAP_FRONTLIGHT=1) tests PASSED (5/5 suites under ASan/UBSan)\n");
  return 0;
}
"""
        compile_and_run(
            harness,
            [stubs, ROOT / "src"],
            ["-DFREEINK_CAP_FRONTLIGHT=1"],
            tmp,
            "test_frontlight_edge_helper",
        )


def assert_gated_by_frontlight_cap(path: Path, needle: str) -> None:
    text = path.read_text(encoding="utf-8")
    idx = text.find(needle)
    assert idx != -1, f"{path}: missing expected symbol {needle!r}"
    # Verify an active #if FREEINK_CAP_FRONTLIGHT guards every occurrence.
    pos = 0
    while True:
        idx = text.find(needle, pos)
        if idx == -1:
            break
        prefix = text[:idx]
        last_if = prefix.rfind("#if FREEINK_CAP_FRONTLIGHT")
        last_endif = prefix.rfind("#endif")
        assert last_if != -1 and last_if > last_endif, (
            f"{path}: {needle!r} at offset {idx} is NOT gated inside #if FREEINK_CAP_FRONTLIGHT"
        )
        pos = idx + len(needle)


def run_source_invariants() -> None:
    # Verify C3 zero-cost #if FREEINK_CAP_FRONTLIGHT gating across all touched files
    assert_gated_by_frontlight_cap(ROOT / "src/CrossPointSettings.h", "frontlightEdgeSwipe")
    assert_gated_by_frontlight_cap(ROOT / "src/SettingsList.cpp", "frontlightEdgeSwipe")
    assert_gated_by_frontlight_cap(ROOT / "src/SettingsList.h", "STR_EDGE_LIGHT_SWIPE")
    assert_gated_by_frontlight_cap(ROOT / "src/activities/settings/SettingsActivity.cpp", "frontlightEdgeSwipe")
    assert_gated_by_frontlight_cap(ROOT / "src/activities/reader/EpubReaderActivity.h", "frontlightEdgeSwipe")
    assert_gated_by_frontlight_cap(ROOT / "src/activities/reader/EpubReaderActivity.cpp", "handleReaderLoop")
    assert_gated_by_frontlight_cap(ROOT / "src/activities/reader/EpubReaderActivity.cpp", "drawReaderFeedback")
    assert_gated_by_frontlight_cap(ROOT / "src/activities/reader/XtcReaderActivity.h", "frontlightEdgeSwipe")
    assert_gated_by_frontlight_cap(ROOT / "src/activities/reader/XtcReaderActivity.cpp", "handleReaderLoop")
    assert_gated_by_frontlight_cap(ROOT / "src/activities/reader/XtcReaderActivity.cpp", "drawReaderFeedback")

    # Verify BoardConfig.h is included before #if FREEINK_CAP_FRONTLIGHT in reader headers
    for rel in (
        "src/activities/reader/EpubReaderActivity.h",
        "src/activities/reader/XtcReaderActivity.h",
        "src/activities/reader/FrontlightEdgeSwipeHelper.h",
    ):
        text = (ROOT / rel).read_text(encoding="utf-8")
        bc = text.find("#include <BoardConfig.h>")
        cap = text.find("#if FREEINK_CAP_FRONTLIGHT")
        assert bc != -1 and cap != -1 and bc < cap, f"{rel} must include <BoardConfig.h> before #if FREEINK_CAP_FRONTLIGHT"

    # Verify SettingsList.cpp emits frontlightEdgeSwipe inside if (BoardConfig::hasTouch()) { ... }
    settings_list_cpp = (ROOT / "src/SettingsList.cpp").read_text(encoding="utf-8")
    touch_idx = settings_list_cpp.find("if (BoardConfig::hasTouch()) {")
    assert touch_idx != -1
    brace_open = settings_list_cpp.find("{", touch_idx)
    depth = 0
    brace_close = -1
    for i in range(brace_open, len(settings_list_cpp)):
        if settings_list_cpp[i] == "{":
            depth += 1
        elif settings_list_cpp[i] == "}":
            depth -= 1
            if depth == 0:
                brace_close = i
                break
    assert brace_close != -1
    touch_block = settings_list_cpp[brace_open : brace_close + 1]
    assert '"frontlightEdgeSwipe"' in touch_block, "frontlightEdgeSwipe must be inside if (BoardConfig::hasTouch())"

    # Verify isHiddenOnDevice() hides it when !Frontlight.present() || !BoardConfig::hasTouch()
    settings_list_h = (ROOT / "src/SettingsList.h").read_text(encoding="utf-8")
    edge_case_idx = settings_list_h.find("case StrId::STR_EDGE_LIGHT_SWIPE:")
    assert edge_case_idx != -1
    edge_case_snippet = settings_list_h[edge_case_idx : edge_case_idx + 120]
    assert "!Frontlight.present()" in edge_case_snippet and "!BoardConfig::hasTouch()" in edge_case_snippet

    print("Source gating invariants for #103 PASSED")


if __name__ == "__main__":
    run_core_cpp_harness()
    run_helper_integration_harness()
    run_source_invariants()
