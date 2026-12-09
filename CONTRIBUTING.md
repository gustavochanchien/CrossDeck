# Contributing to CrossDeck

Thank you for your interest in contributing to **CrossDeck**! Whether you want to build a WebAssembly app, improve hardware support, refine the Companion PWA, or fix a bug, contributions are warmly welcome.

## Ways to Contribute

1. **Build a WASM App:** The fastest way to add a new tool or game without touching firmware C++ is via the [WASM App SDK](./docs/WASM_APP_SDK.md). Check out [`examples/wasm-hello-counter/`](./examples/wasm-hello-counter) to get started.
2. **Fix Bugs or Improve Performance:** Especially memory safety, ESP32-C3 DRAM headroom, e-ink refresh hygiene, and Companion PWA polish.
3. **Improve Documentation & Starter Packs:** Clear guides, diagrams, and device-specific notes help everyone.
4. **Report Issues:** Use the structured issue templates under `.github/ISSUE_TEMPLATE/` and include your device model, firmware version, and logs/screenshots where helpful.

## Upstream Relationship (CrossInk / CrossPoint / FreeInk SDK)

CrossDeck builds on top of **CrossInk**, **CrossPoint Reader**, and **FreeInk SDK**:

- **CrossDeck-specific features** (Hub, Anki, Weather, WASM App Platform, P2P games, Companion PWA) belong right here in `CrossDeck`.
- **General low-level fixes** (EPUB parsing, panel drivers, C3 OOM fixes, battery efficiency) should be kept cleanly separated whenever possible so they can also benefit upstream projects.

## Local Development Workflow

1. **Clone with submodules:**
   ```bash
   git clone --recursive https://github.com/gustavochanchien/CrossDeck.git
   cd CrossDeck
   ```
2. **Create a feature branch from `main`:**
   ```bash
   git checkout -b feat/my-feature
   ```
3. **Test on Desktop Simulator & Native Tests:**
   ```bash
   # Build and launch the X3 SDL2 simulator
   pio run -e simulator-X3 -t run_simulator

   # Build ESP32-C3 firmware targets
   pio run -e x3
   pio run -e default

   # Run Python & Companion App tests
   python3 scripts/test_build_identity.py
   python3 firebase/prepare_hosting.py
   node test/scripts/test_companion_anki_weather.mjs
   ```
4. **Regenerate Derived Assets Only via Scripts:**
   - Web portal headers (`src/network/html/*.generated.h`): run `python3 scripts/build_web.py`
   - I18n string tables (`lib/I18n/I18n*.{h,cpp}`): run `python3 scripts/gen_i18n.py lib/I18n/translations lib/I18n`
   - Firebase PWA staging (`firebase/public/`): run `python3 firebase/prepare_hosting.py`
5. **Formatting & Resource Discipline:**
   - Follow `.clang-format` (`./bin/clang-format-fix`) for C/C++ changes.
   - Respect ESP32-C3 constraints (~380 KB usable SRAM, no PSRAM): avoid unnecessary heap allocations in hot loops and keep large constant tables `static const`.
   - Read [`AGENTS.md`](./AGENTS.md) for architecture boundaries and resource guidelines.

## Pull Request Checklist

- [ ] Clearly describe what changed and why.
- [ ] List which target(s) you verified (`simulator-X3`, `x3`, `default`, `x4-pro`, Companion PWA, etc.).
- [ ] Note any RAM/Flash impact if adding code or assets to ESP32-C3 builds.
- [ ] Confirm generated files were updated using their generator scripts rather than hand-edited.
