# Contributing

This is a small project maintained by one person: a2picoMb with the data port added. Bug reports,
questions and pull requests are welcome.

## Reporting a problem

- **Bugs and questions:** open an issue here (the forms ask for the firmware version, the card, the
  slot and what else is in the Apple II). Problems with the combined firmware belong here, not in
  a2picoMb's tracker, even when they look like a Mockingboard problem: we'll pass on anything that
  turns out to be a2picoMb's.
- **Security problems:** privately, as `SECURITY.md` says.

## Changes

- **Tests come with changes.** New behaviour or a bug fix gets a test in `tests/host` where it can run
  on a computer, and the change is checked on a real Apple II before it is merged (say in the pull
  request what you ran and on which machine). `tests/README.md` describes the tests.
- **CI must pass:** host tests (also under AddressSanitizer and UndefinedBehaviorSanitizer, and with no
  source file below its floor in `tests/host/coverage-floors.txt`), the clip
  format tests, the 6502 programs' assembly, all
  firmware variants with no new compiler warnings in this project's code, and actionlint on the
  workflows.
- **Keep Core 1's bus path fast.** Anything `board()` runs on a read must fit the Apple II's read
  deadline. CI runs `tests/timing/read_latency.py` on every build but doesn't fail on it (its cycle
  counts are estimates, so upstream made it advisory): for a change to `board.c`,
  `dataport/dataport.h` or `mb_core`, compare its report with `main`'s and say so in the pull request.
- **Style:** follow the code around the change; there is no formatter.
- **Upstream code:** files that come from a2picoMb stay as close to upstream as possible, so its new
  releases merge cleanly. Fixes to a2picoMb's own code are best sent to
  [shunkita/a2picoMb](https://github.com/shunkita/a2picoMb) first and merged in from there.
- **Pinned versions:** the a2pico library (`CMakeLists.txt`), the Pico SDK and the GitHub Actions
  (`.github/workflows/ci.yml`) are pinned to commits. Dependabot proposes action updates; the
  library and SDK are updated by hand, with a hardware check. For what Dependabot can't see,
  `.github/workflows/third-party.yml` opens an issue once a week if there is something newer.
- **Monocypher** (`third_party/monocypher`) is a copy of a release, unchanged. CI checks it against `SHA256SUMS` there. To update it, check the
  release's `.tar.gz` against the `.sha512` on monocypher.org, replace the files, write
  `SHA256SUMS` anew (`sha256sum LICENCE.md monocypher*.[ch] > SHA256SUMS`), run the host tests, and try an update over Wi-Fi on the card.

## Branches, commits and merging

- Work on a branch and open a pull request to `main`; pull requests are merged with **Rebase and
  merge**, so each commit should build and make sense on its own.
- Commit messages: a short summary line, then what changed and why.
- Commits written with an AI tool say so with a trailer, for example
  `Co-Authored-By: Claude <noreply@anthropic.com>`.

## Merging upstream

New a2picoMb releases are merged into `main` (`git fetch upstream && git merge upstream/main`), then
built, tested on the Apple II, and released as the next `<a2picoMb version>-dp<N>`.

## License

Contributions are accepted under the project's MIT license (`LICENSE`).
