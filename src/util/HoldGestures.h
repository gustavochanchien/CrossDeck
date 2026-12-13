#pragma once

// Two muscle-memory hold durations for button gestures (issue #37, after
// InkPointX's HoldGestures.h). New hold actions should use one of these
// rather than a one-off number, so "hold" means the same thing on every
// screen.
//
// Some screens still use their own tuned thresholds (Minesweeper flag 320 ms,
// WASM force-exit 1200 ms, Neko labels 600 ms, keyboard, reader panel and
// skip holds). Moving those changes how they feel, so it is left for a
// deliberate per-screen decision.
namespace hold_gestures {

// Secondary action on a key: bookmark, flag, labels.
constexpr unsigned long SHORT_MS = 400;
// Deliberate or destructive action: uninstall, delete, long menus.
constexpr unsigned long LONG_MS = 1000;

}  // namespace hold_gestures
