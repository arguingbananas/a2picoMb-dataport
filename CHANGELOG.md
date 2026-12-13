# Changelog

Releases are numbered `<a2picoMb version>-dp<N>`: the a2picoMb release they are built on, and the
data port revision. a2picoMb's own changes are in its
[releases](https://github.com/shunkita/a2picoMb/releases).

## Unreleased

## 2026-12-11-dp1

- First release, built on a2picoMb 2026-12-11 (with its VIA `$FFFF` timer fix, #16, from `main`).
- The data port alongside the Mockingboard (build option `A2PICOMB_DATAPORT`, file
  `a2picoMb-USB-DEV-DP_<version>.uf2`): clip uploads checked by CRC, the `$C800` block window for
  players where the card decodes, and the `$C0nE` byte stream for players where the Apple II decodes.
- An upload begun while the card is finishing its check of the last one is no longer lost (the old
  verdict used to overwrite the new upload's state).
- The a2pico library is pinned to a commit with the Lite W warm-restart fix (oliverschmidt/a2pico#4),
  so the card keeps working after an update in place.
- A new upload starts the `$C800` window at block 0 of the new clip, even for a player that doesn't
  restart it first (it used to carry on from the old clip's position).
