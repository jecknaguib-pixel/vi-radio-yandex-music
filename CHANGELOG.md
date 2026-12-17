# Changelog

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
