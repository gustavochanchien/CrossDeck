#!/usr/bin/env python3
"""Input contract for CrossDeck Hub apps (issue #37).

Every app reads buttons through the mapping layer and acts on releases, like
the core screens, and the activity manager quarantines keys held across a
screen change so a launch press cannot reach the new screen.
"""

from pathlib import Path
import re
import sys

REPO = Path(__file__).resolve().parents[2]
APPS = REPO / "src" / "apps"

# Apps not yet on the release contract, with the reason. Shrink this list;
# never grow it without one.
PRESS_ALLOWLIST: dict[str, str] = {
    "NekoLiteActivity.cpp": "streaming screens; migrate with their own device test",
    "XtAppActivity.cpp": "full-screen Lua XTApp VM canvas; tracks Confirm press for 500ms cursor-mode hold",
}
FULLSCREEN_CANVAS_ALLOWLIST: dict[str, str] = {
    "XtAppActivity.cpp": "Lua XTApp VM owns the full framebuffer; draws its own exit/cursor toast overlay",
}

PRESS_CONFIRM_BACK = re.compile(r"wasPressed\(\s*(?:MappedInputManager::)?Button::(?:Confirm|Back)\s*\)")
RAW_DIRECTION = re.compile(
    r"\b(?:wasPressed|wasReleased|isPressed|wasLongPressed)\(\s*(?:MappedInputManager::)?Button::(?:Up|Down|Left|Right)\b"
)
MAPPED_HINTS = re.compile(r"\bmap(?:Labels|MenuHints|DirectionalMenuHints|DirectionalLabels)\(")


def main() -> int:
    failures: list[str] = []
    apps = sorted(p for p in APPS.glob("*Activity.cpp"))
    assert apps, "no app activities found"

    for path in apps:
        name = path.name
        src = path.read_text(encoding="utf-8")
        if name not in PRESS_ALLOWLIST:
            for m in PRESS_CONFIRM_BACK.finditer(src):
                line = src.count("\n", 0, m.start()) + 1
                failures.append(f"{name}:{line}: act on wasReleased(Confirm/Back), not wasPressed")
            if "finishAfterBackPress()" in src:
                failures.append(f"{name}: finishAfterBackPress() after a Back release swallows the next Back; use finish()")
        for m in RAW_DIRECTION.finditer(src):
            line = src.count("\n", 0, m.start()) + 1
            failures.append(f"{name}:{line}: read directions via menuButton() or Button::Screen*, not raw keys")
        if "drawButtonHints" in src and not MAPPED_HINTS.search(src):
            failures.append(f"{name}: button hints must come from mappedInput.map*Labels/Hints()")
        if (
            name not in FULLSCREEN_CANVAS_ALLOWLIST
            and "void render(" in (APPS / name.replace(".cpp", ".h")).read_text(encoding="utf-8")
            and "drawButtonHints" not in src
        ):
            failures.append(f"{name}: renders without a button hint bar")

    stale = [n for n in PRESS_ALLOWLIST if not (APPS / n).exists()]
    for n in stale:
        failures.append(f"PRESS_ALLOWLIST names {n}, which no longer exists; remove it")

    manager = (REPO / "src" / "activities" / "ActivityManager.cpp").read_text(encoding="utf-8")
    if manager.count("mappedInput.quarantineHeldButtons();") < 2:
        failures.append("ActivityManager.cpp: quarantineHeldButtons() must run on both push/replace and pop")

    if failures:
        print("Input contract violations:")
        for f in failures:
            print("  " + f)
        return 1
    print(f"InputContractTest PASSED ({len(apps)} apps, {len(PRESS_ALLOWLIST)} allowlisted for press handling)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
