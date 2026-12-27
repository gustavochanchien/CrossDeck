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

  // Transient toast & fatal error display
  std::string toastMsg_;
  unsigned long toastUntilMs_ = 0;
  std::string fatalError_;

  void launchPendingPrompts();
  bool handleTouchInput();
  bool handleButtonInput();
  void dispatchDirectionKey(const char* keyName, const char* swipeGesture);
  void drawVirtualCursor() const;
  void drawToastBanner() const;
};

// Renders the active XTApp lockscreen (if configured in /.crosspoint/xtapp_lockscreen.json)
// directly onto `renderer` inside a short-lived scoped XtAppHost.
// Returns true if the XTApp lockscreen rendered cleanly; returns false to fall back to the
// built-in minimal dashboard.
bool renderActiveXtAppLockscreen(GfxRenderer& renderer);

}  // namespace apps
