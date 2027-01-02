#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "XtAppHost.h"
#include "XtAppStore.h"
#include "activities/Activity.h"

namespace apps {

// Interactive activity that runs an installed Lua XTApp on CrossDeck with full
// touch forwarding (S3 touch boards) and a D-Pad/Swipe + Virtual Cursor adapter
// for button-only boards (X3 / X4 / X4C).
class XtAppActivity final : public Activity {
 public:
  XtAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, xtapp::XtAppManifest manifest);
  ~XtAppActivity() override;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

  bool preventAutoSleep() override { return true; }

 private:
  class Esp32Platform;

  xtapp::XtAppManifest manifest_;
  std::unique_ptr<Esp32Platform> platform_;
  std::unique_ptr<xtapp::XtAppHost> host_;

  int viewW_ = 480;
  int viewH_ = 800;
  int offsetX_ = 0;
  int offsetY_ = 0;

  // Virtual cursor & button-to-touch adapter state (X3/X4)
  bool cursorMode_ = false;
  int cursorX_ = 240;
  int cursorY_ = 400;
  int drawnCursorX_ = 240;
  int drawnCursorY_ = 400;
  int8_t heldDir_ = 0;  // 0=none, 1=up, 2=down, 3=left, 4=right
  unsigned long dirHoldStartMs_ = 0;
  unsigned long lastDirStepMs_ = 0;
  bool cursorOnlyRedraw_ = false;
  bool cursorPatchValid_ = false;
  int cursorPatchX_ = 0;
  int cursorPatchY_ = 0;
  int cursorPatchW_ = 0;
  int cursorPatchH_ = 0;
  std::unique_ptr<uint8_t[]> cursorPatchBuf_;
  size_t cursorPatchSize_ = 0;
  unsigned long backHeldSinceMs_ = 0;
  bool backLongTriggered_ = false;
  bool confirmPressed_ = false;
  bool confirmLongHandled_ = false;
  unsigned long confirmDownMs_ = 0;

  // Touch drag tracking
  int touchDownX_ = 0;
  int touchDownY_ = 0;
  int lastMoveX_ = -1;
  int lastMoveY_ = -1;
  bool touchActive_ = false;

  // Pending native dialog/keyboard prompts requested by Lua
  struct PendingTextPrompt {
    bool active = false;
    int token = 0;
    std::string title;
    std::string initial;
    size_t maxBytes = 256;
  } pendingText_;

  struct PendingConfirmPrompt {
    bool active = false;
    int token = 0;
    std::string title;
    std::string text;
  } pendingConfirm_;

  // Transient toast, fatal error, and pending reader handoff (ctx.library:open)
  std::string toastMsg_;
  unsigned long toastUntilMs_ = 0;
  std::string fatalError_;
  std::string pendingOpenBookPath_;

  bool supportsVirtualCursor() const;
  void launchPendingPrompts();
  bool handleTouchInput();
  bool handleButtonInput();
  void dispatchDirectionKey(const char* keyName, const char* swipeGesture);
  void saveCursorPatch(int logicalX, int logicalY);
  void restoreCursorPatch();
  void drawCursorGlyphAt(int logicalX, int logicalY) const;
  void drawPowerModeHint() const;
  void drawControlHints() const;
  void drawToastBanner() const;
};

// Renders the active XTApp lockscreen (if configured in /.crosspoint/xtapp_lockscreen.json)
// directly onto `renderer` inside a short-lived scoped XtAppHost.
// `isTimerWake` sets ctx.lock.reason ("timer" vs "sleep"); `outNextIntervalSec` receives
// the script-requested ctx.lock:set_interval() or manifest interval_sec.
// Returns true if the XTApp lockscreen rendered cleanly; returns false to fall back to the
// built-in minimal dashboard.
bool renderActiveXtAppLockscreen(GfxRenderer& renderer, bool isTimerWake = false,
                                 uint32_t* outNextIntervalSec = nullptr);

// Returns the active lockscreen widget's wake refresh interval in seconds (or 0 if no
// Licorice XTApp lockscreen is currently configured).
uint32_t activeXtAppLockscreenIntervalSec();

}  // namespace apps
