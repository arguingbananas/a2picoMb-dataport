# a2picoMb-dataport

a2picoMb (Shunichi Kitahara's Mockingboard firmware for the A2Pico2, an RP2350 Apple II card) with
a data port added: one card plays Mockingboard music and streams hi-res
video to the Apple II. Inputs: Apple II bus accesses (Mockingboard registers, clip uploads, player
reads); outputs: bus reads, and audio over USB (USB-DEV variants) or Bluetooth (BT). Users are
Apple II hobbyists with an A2Pico2. The data port's host tools and 6502 players are in `tools/`
(`tools/README.md`); they run from an a2kit checkout.
Maintained here, not upstream: see README.md and CONTRIBUTING.md.

## Environment

- C11 for the RP2350 (Cortex-M33), Raspberry Pi Pico SDK 2.2.0 (`PICO_SDK_PATH`), CMake 3.13 or
  newer, Arm GNU toolchain with newlib (CI: Ubuntu 24.04 packages). The a2pico library is fetched
  by CMake at the commit pinned in `CMakeLists.txt`.
- Python 3.12 or newer for the test tools (`tests/timing`, `tests/hardware`; requirements files
  there). Host C compiler for `tests/host`.

- The Wi-Fi variant (`-DA2PICOMB_WIFI=ON`: `infra/net`, `dataport/dp_net.c`) is experimental and off by
  default. So are signed firmware updates over it (`-DA2PICOMB_OTA=ON`: `infra/ota`, `third_party/monocypher`, kept
  unchanged). Private signing keys never go into the repository, logs or CI
  (which makes a throwaway one for each run). Never put a real network's name or password in code, logs, docs or commits.

## Commands

    cmake -B build -DA2PICOMB_AUDIO_BACKEND=USB_DEVICE -DA2PICOMB_DATAPORT=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build build                     # build/a2picoMb-USB-DEV-DP_<VERSION>.uf2
    make -C tests/host                      # smoke + unit tests (mb_core, data port) + replay, seconds
    make -C tests/host coverage             # the same tests with a coverage gate (gcov)
    make -C tests/clips                     # clip formats, Python and the card's C decoder
    make -C tools                           # 6502 players and upload relay (cc65), SLOT=5
    python3 tests/timing/read_latency.py build/<variant>.elf   # Core 1 read deadline, per build
    python3 tests/timing/ram_check.py build/<variant>.elf      # Core 1 never touches flash, per build
    rm -rf build-warn && CFLAGS="-Wall -Wextra -Wno-unused-parameter" cmake -B build-warn ... \
      && cmake --build build-warn 2>&1 | tee build.log   # a fresh dir: CMake reads CFLAGS only once
    python3 tests/check_warnings.py build.log                    # no new compiler warnings

CI (`.github/workflows/ci.yml`) runs the host tests (also under ASan/UBSan, and the coverage gate), the clip
tests, the 6502 programs' assembly, all the variants
with the warnings check, read latency, and actionlint. There is no formatter. Python lint:
`ruff check --select E9,F tests/ tools/ demo/` if ruff is available (not enforced in CI).

## Files

Required and kept current: README.md, LICENSE (keeps a2picoMb's copyright lines),
THIRD_PARTY_NOTICES.md (everything in the .uf2), SECURITY.md, CONTRIBUTING.md, CHANGELOG.md,
tests/README.md, tools/README.md, tests/warnings-baseline.txt, .github/ (workflows, dependabot.yml, templates).
Files from upstream a2picoMb change as little as possible, so its releases merge cleanly.

## Rules

- Never put secrets, credentials or personal data in code, logs, docs or commits.
- Host tests need no card, Apple II or network. Tests in `tests/hardware`, and the tools in
  `tools/` that take `--port`, talk to real hardware
  (an Apple II through an a2kit receiver, the card's USB): run them only when asked.
- Core 1's bus path must keep its read deadline: compare `read_latency.py` before and after any
  change to `board.c`, `dataport/dataport.h` or `mb_core`.
- No paid APIs or online services. Pinned versions (a2pico, Pico SDK, actions) change only with a
  hardware check.
- Releases (`<a2picoMb version>-dp<N>`) come only from the release workflow on a tag; it makes a
  draft that a person publishes. Branches, commits (AI trailer) and Rebase and merge: CONTRIBUTING.md.

## Definition of done

- `make -C tests/host` passes, also under the sanitizers, and `make -C tests/clips`; all firmware variants build; read latency
  unchanged; `tests/check_warnings.py` reports no new warnings; actionlint clean.
- Checked on a real Apple II before merging (firmware changes).
- No new high-severity Dependabot alerts.
- README, tests/README.md, tools/README.md and THIRD_PARTY_NOTICES.md updated if behaviour or contents changed, and a
  line under *Unreleased* in CHANGELOG.md for anything users would notice.
