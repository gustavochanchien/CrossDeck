#!/usr/bin/env python3
"""Regression test for issue #56: Deck home replaces instant Hotspot with File Transfer."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(rel: str) -> str:
  return (ROOT / rel).read_text(encoding="utf-8")


def main() -> None:
  hub_h = read("src/components/HubHomeUi.h")
  hub_cpp = read("src/components/HubHomeUi.cpp")
  home_cpp = read("src/activities/home/HomeActivity.cpp")
  net_mode_cpp = read("src/activities/network/NetworkModeSelectionActivity.cpp")

  assert "FileTransfer = 2" in hub_h, "HubHomeUi must expose TileAction::FileTransfer"
  assert "Hotspot = 2" not in hub_h, "Old instant Hotspot tile action must be replaced"
  assert "TileAction::FileTransfer" in hub_cpp, "HubHomeUi must render TileAction::FileTransfer"
  assert "tr(STR_FILE_TRANSFER)" in hub_cpp, "Deck tile must display File Transfer label"
  assert "STR_HUB_HOTSPOT" not in hub_cpp, "Deck tile must not label File Transfer as Hotspot"

  assert "case HubHomeUi::TileAction::FileTransfer:" in home_cpp, "HomeActivity must dispatch Deck File Transfer tile"
  idx = home_cpp.index("case HubHomeUi::TileAction::FileTransfer:")
  snippet = home_cpp[idx : idx + 120]
  assert "onFileTransferOpen();" in snippet, "Deck File Transfer tile must open File Transfer mode menu"
  assert "goToHotspot();" not in snippet, "Deck File Transfer tile must not bypass mode menu to instant hotspot"
  assert "initialMenuItem == HomeMenuItem::FILE_TRANSFER) selectorIndex = 3;" in home_cpp

  # Classic / Lyra / CoverGrid still reach onFileTransferOpen() via HomeMenuItem::FILE_TRANSFER
  assert "case HomeMenuItem::FILE_TRANSFER:" in home_cpp
  assert "void HomeActivity::onFileTransferOpen() { activityManager.goToFileTransfer(); }" in home_cpp

  # OPDS Browser must remain listed in File Transfer on Deck theme (which has no Home OPDS slot)
  assert "!UITheme::hasHubHome()" in net_mode_cpp, "NetworkModeSelectionActivity must show OPDS Browser on Deck theme"

  print("DeckHomeFileTransferTest PASSED")


if __name__ == "__main__":
  main()
