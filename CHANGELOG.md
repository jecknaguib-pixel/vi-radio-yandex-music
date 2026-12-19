# Changelog

## 0.1.5-r4 — 2026-12-19

- Base patch (`yandex_radio.asi`): the hook now calls the base's own `inject`
  lowering routine (`0x1800132B0`) with the same arguments the link loop
  passes later in the tick, **before** the background play command is sent.
  Yandex Music's own output is lowered before playback resumes, removing the
  loud start while the game picks the captured audio up. Patched SHA-256 is
  now `44FEC5A1D85885FC3CC77FC47E26071A69D62B519754000A7D62197AAC9C10FB`.
- Added `yandex_radio_autostart.asi` (source `source/autostart/autostart.cpp`):
  - starts the official Yandex Music app minimized when the game starts and
    the app is not running; returns focus to the game if the app takes it;
  - bridges the base mod's `background: Yandex window Play/Pause/Next/Previous`
    log lines to the Yandex Music Windows media session (SMTC) directly
    (`TryPlayAsync` / `TryPauseAsync` / `TrySkipNextAsync` /
    `TrySkipPreviousAsync`), so Spotify/YouTube sessions no longer receive the
    command when Windows considers them the current player;
  - when Yandex Music has no media session yet (fresh app start), briefly
    focuses its window, presses its `K` play/pause hotkey once and returns
    focus to the game, creating the session; every later command uses SMTC;
  - once SMTC is ready, neutralizes the base's unhandled `WM_APPCOMMAND`
    `SendMessageTimeoutW` call (`base+0x49946`) so the command cannot leak to
    another player. If the plugin is not loaded, the base keeps its previous
    behavior.
- `yandex_radio_orderfix.asi`: the wait for `yandex_radio_state.json` is now
  bounded (3 minutes instead of an endless loop) and the station order
  arithmetic is guarded against overflow.
- `yandex_radio_pad.asi`: CapsLock now opens the radio menu gate in a car,
  as documented (Q or CapsLock).
- Rebuilt release as `VI-Radio-Yandex-Music-0.1.5-r4-RU.zip`.
- Verification: static disassembly checks and live component tests of the
  autostart / SMTC bridge (with a Spotify session present); the in-game run
  is still pending.

## 0.1.5-r3 — 2026-12-18

- Patched the base `yandex_radio.asi` 0.1.5: before the link thread waits for
  the Windows media session, the patch sends the base's own background
  play/pause command once per state transition. This replaces the external
  resume watchdog and targets the hang after the radio has been idle.
- Removed `yandex_radio_resume.asi` from the release archive and repository.
  The plugin and its source remain available in tag `v0.1.5-r2`.
- Added `source/basepatch/patch_base.py` (portable generator with SHA-256
  checks) and `docs/BASE-PATCH.md`.
- Added an upgrade note: remove the old `yandex_radio_resume.asi` from
  `plugins` when updating from r2.
- Rebuilt the release as `VI-Radio-Yandex-Music-0.1.5-r3-RU.zip`.
- Verification is static (PE, disassembly, pad-plugin signatures); the in-game
  test is still pending.

## 0.1.5-r2 — 2026-12-18

- Added `yandex_radio_resume.asi`: when the base mod stays in
  `ours=true radio_on=true game_paused=false yandex=paused`, it briefly
  focuses Yandex Music, sends its default K Play/Pause hotkey, and returns
  focus to the game.
- The watchdog ignores radio-off, paused-game, and missing-media-session
  states, waits 2.5 seconds before acting, and retries up to three times.
- Added the resume plugin to the release archive and updated the README and
  developer documentation.

## 0.1.5-r1 — 2026-12-17

- Base: GTA-VI-Yandex-Music-Radio v0.1.5.
- Restored The Vault's own radio label after the base mod renamed it.
- Gave Yandex Music its own text object, UI tile, and station sort order.
- Added a VISE-loaded custom tile; the base icon/album-art/overlay options are
  disabled so The Vault's icon slot is not touched.
- Added controller volume on LT/RT (L2/R2), only while the radio menu is held.
- Packaged the result for Windows x64 + Vodka + VISE.
