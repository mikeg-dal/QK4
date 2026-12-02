# Workflows

Every branch carries the same set of files. A workflow does not belong to a branch; it declares
which events start it. The file name therefore says **when it runs**, and the run title says
**which branch or PR it ran on**.

## Naming

GitHub allows no subdirectories here, so the prefix is the grouping. The display `name:` repeats it,
because the Actions sidebar sorts by display name, not by file.

| Prefix | Runs when | Display name |
|---|---|---|
| `ci-` | PRs to `development` / `main`, and pushes to them (`ci-packaging.yml`: pushes to `development` only; `ci-codeql.yml` also weekly and skips Markdown/`docs/` changes) | `CI · …` |
| `build-` | on demand, and on push to `main` | `Build · …` |
| `release.yml` | a `v*` tag (dispatch is a rehearsal that publishes nothing) | `Release` |
| `scheduled-` | a cron schedule | `Scheduled · …` |
| `repo-` | issue and comment events; never builds code | `Repo · …` |
| `_build-` | only when another workflow calls it (`workflow_call`) | `Reusable · …` |

Workflows started by a PR or a push set `run-name` so the run list reads `PR #153 → development: …`
or `development: <commit subject>`.

## Inventory

| File | What it does |
|---|---|
| `ci-checks.yml` | clang-format gate, Qt version drift check (`scripts/check-qt-version.sh`), unit tests, ASAN + UBSAN, and RealtimeSanitizer (Clang from apt.llvm.org, `-DQK4_TESTS_RTSAN=ON`: every `QK4_NONBLOCKING` function a test reaches must not allocate, lock, sleep or do I/O), all on the pinned official Qt |
| `ci-codeql.yml` | CodeQL static analysis → Security tab; also weekly |
| `ci-packaging.yml` | Builds and packages all four platforms, unsigned, through the same `_build-*.yml` builders a release uses. Skips docs-only changes. Its `Packaging result` job is the one to require |
| `build-signed.yml` | Signed, notarized artifacts for every platform, one run page, kept 90 days. Dispatch it on `development` for a tester build (see Tester builds). No Release, no gh-pages |
| `release.yml` | The same builders, then the GitHub Release and gh-pages. Refuses a tag unless an on-demand `build-signed.yml` run succeeded on the same shipped code, so what testers approved is what ships |
| `scheduled-sanitizers.yml` | ThreadSanitizer over every ctest suite (no list to keep up to date), Monday and Thursday — weekly raced the cache eviction window, see Build time; failures go to a sticky issue. Builds and caches its own TSan-instrumented qtbase (`scripts/build-qtbase-tsan.sh`) and configures the tests with `-DQK4_TESTS_ONLY=ON`: a distro Qt hides its locking from TSan (#172) |
| `scheduled-qt611-canary.yml` | Monthly: is there an aqtinstall release newer than 3.3.0, and does it install Qt 6.11 for Windows (red if not)? A control job installs 6.11 with aqtinstall from its fix commit, so a broken probe is red too. Delete once the 6.11 bump lands |
| `repo-issue-triage.yml` | First-pass triage of new issues |
| `repo-comment-guard.yml` | Hides disguised-download spam from non-maintainers |
| `_build-macos.yml` `_build-windows.yml` `_build-pi.yml` `_build-flatpak.yml` | The one definition of each platform's build, packaging and packaged-artifact verification |

## Tester builds

A tester build (an RC) is `build-signed.yml` dispatched on `development` with `version_suffix` set
to `<next version>-rcN`: `0.8.1-rc1`, `0.8.1-rc2`, … and then the tag `v0.8.1`. N counts up from 1
for each new version and is never reused.

```bash
gh workflow run build-signed.yml --ref development -f version_suffix=0.8.1-rc1
```

- The suffix is required on `development` and must match `<major>.<minor>.<patch>-rcN`; the run
  fails in its first job otherwise. Other branches may leave it blank.
- Every platform carries the same name, `QK4-<platform>-development-<sha7>-0.8.1-rc1`, and the app
  shows `V0.8.1-rc1 <sha7>`. A package without `-rcN` is a `ci-packaging.yml` build (macOS ad-hoc
  signed, kept 1 day) and never goes to testers.
- macOS fails the run unless the packaged app and DMG carry a Developer ID signature, the app has
  the hardened runtime, and the DMG has a stapled notarization ticket.
- Hand testers one direct link per platform, `…/actions/runs/<run>/artifacts/<artifact id>`, never
  the run page: after `gh run rerun --failed` the run page lists only the re-run job's artifact,
  so a tester sees macOS and nothing else. List them with
  `gh api repos/mikeg-dal/QK4/actions/runs/<run>/artifacts --jq '.artifacts[] | "\(.name) \(.id)"'`.
- Post the four links in Discussions → Announcements (discussion #196 is the layout to follow).
  Downloading an Actions artifact needs a GitHub login.

## macOS packaging

`_build-macos.yml` builds against the Qt Company's binary Qt (`install-qt-action`, version from
`.github/qt-version`), not Homebrew's; Homebrew supplies only OpenSSL, Opus, hidapi and libusb. The
app is arm64 only, because those libraries are. Bundling and the release gate are scripts, so a
local run does exactly what CI does:

- `scripts/macos-bundle.sh <QK4.app> <qt-prefix> [openssl-prefix]` runs macdeployqt, thins Qt's
  universal binaries to arm64 and copies OpenSSL into `Contents/Frameworks`, which macdeployqt
  cannot see because Qt's TLS plugin loads it at run time. `cmake --build build --target deploy`
  calls the same script.
- `scripts/macos-verify-bundle.sh <QK4.app>` runs on the app inside the mounted DMG: framework
  symlinks intact, strict codesign, no library or run path outside the bundle except the OS's own,
  and `QK4 --tls-self-check` passing with libssl loaded from inside the bundle.

## Windows packaging

`_build-windows.yml` builds with vcpkg (`vcpkg.json`) and the same official Qt. Two gates run on the
packaged output, and both exist because the failure they catch ships silently:

- The Qt OpenSSL TLS backend plugin is copied in and then asserted present. windeployqt omits it
  when it cannot find OpenSSL, and Qt falls back to Schannel, which has no TLS-PSK ciphersuites at
  all, so the K4's port-9204 handshake can never complete.
- `scripts/check-shader-precompile.ps1 -BuildDir build` asserts every baked `.qsb` holds DirectX
  bytecode (`DXBC 50`), not HLSL source. `qsb` reports a failed `fxc` compile, stores the source
  instead, and exits 0; the DirectX backend then fails the same compile at run time and the widget
  draws nothing. A blank panadapter waterfall shipped that way for three weeks with every job green
  (#210). Windows only — Qt passes qsb's `-c` flag only when the build host is Windows, so HLSL
  source in a `.qsb` is correct on macOS and Linux.

## Qt version

Every runner builds with the one exact Qt in `.github/qt-version`. A workflow reads it after checkout:

```yaml
- name: Read Qt version
  run: echo "QT_VERSION=$(tr -d '[:space:]' < .github/qt-version)" >> "$GITHUB_ENV"   # shell: bash on Windows
- uses: jurplel/install-qt-action@b344308e4483fc892e0d27b3cd1b173ebdd95f06 # v4.5.0
  with:
    version: ${{ env.QT_VERSION }}
```

| Runner | Qt |
|---|---|
| macOS, Windows, CodeQL, unit tests, ASAN/UBSAN, RTSan | official Qt from install-qt-action |
| Raspberry Pi | official `linux_arm64` Qt, installed on `ubuntu-24.04-arm` and mounted into a `debian:trixie` build container; `check-pi-deps.sh` then runs `ldd` on the tarball in a clean Trixie container |
| TSan | qtbase built from source by `scripts/build-qtbase-tsan.sh`, checked against its per-version sha256 table |
| Flatpak | the KDE runtime branch with the same major.minor (`kde-X.Y` image, `runtime-version`); the runtime decides the patch |

Places that cannot read the file (the container image tag, the Flatpak manifest, the TSan checksum
table, the documented `~/Qt/<version>/macos` paths) are checked by `scripts/check-qt-version.sh` in
`ci-checks.yml`. To move Qt: change `.github/qt-version`, then fix whatever the script reports.
A step that deliberately installs another version (the 6.11 canary) marks its `version:` line
`# qt-version: probe`.

## RealtimeSanitizer

The `rtsan-tests` job in `ci-checks.yml` builds the tests with `-DQK4_TESTS_RTSAN=ON` and runs all
of them; only functions marked `QK4_NONBLOCKING` (`src/utils/rtsan.h`) are checked, so the rest run
at full speed. The RtSanSelfTest cases fail if the build checks nothing. Clang comes from
apt.llvm.org, pinned to one major (`LLVM_MAJOR` in the job) with the signing key checked by
fingerprint; apt.llvm.org keeps two releases, so bump the major when the install step fails. The
same check runs on macOS with Homebrew's LLVM (Apple Clang has no RTSan runtime):

```bash
cmake -B build-rtsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DQK4_TESTS_ONLY=ON -DQK4_TESTS_RTSAN=ON \
  -DCMAKE_C_COMPILER=/opt/homebrew/opt/llvm@22/bin/clang -DCMAKE_CXX_COMPILER=/opt/homebrew/opt/llvm@22/bin/clang++ \
  -DCMAKE_PREFIX_PATH="$HOME/Qt/6.10.3/macos"
cmake --build build-rtsan --target qk4_tests && ctest --test-dir build-rtsan --output-on-failure
```

`RTSAN_OPTIONS=halt_on_error=0` lists every violation in a run instead of stopping at the first.

## ThreadSanitizer

`scheduled-sanitizers.yml` runs Monday and Thursday against a TSan-instrumented qtbase it builds
and caches itself. Two things about reading its failures:

**Suppressions live in `tests/tsan.supp`.** TSan's deadlock detector is order-based: it reports a
cycle in the lock graph whether or not the cycle can ever close. Qt 6.10.3 has one such cycle
between `QSslSocketPrivate`'s TLS-backend mutex and the `QApplicationStatic` guard around the TLS
plugin's `QFactoryLoader`, taken in one order when any `QSslSocket` is constructed and in the other
during `~QCoreApplication` — on the main thread both times, so nothing can hold either mutex
against the other. That made every run red from 2026-11-02 (when `tests/test_tcpclient.cpp` first
put a `QSslSocket` and a destroyed `QCoreApplication` in the same process) and is suppressed with
its reasoning in that file. Nothing from `src/` belongs there; re-read the file at every Qt bump.

**The sticky issue carries the stacks and a stable fingerprint.** A sanitizer report runs from its
`WARNING:`/`ERROR:` banner *to* its `SUMMARY:` line, so the extract step reads forwards from the
banner. The fingerprint is the first `SUMMARY:` line with the `mktemp -d` path that
`scripts/build-qtbase-tsan.sh` builds Qt in normalised away — that random path is baked into Qt's
debug info, so hashing the line raw gave one identical failure a different fingerprint every week.

Reproducing a finding locally means a TSan-instrumented Qt; a distro or official Qt is not
instrumented and reports every queued cross-thread call as a race (#172):

```bash
scripts/build-qtbase-tsan.sh "$HOME/qt-tsan"
CXXFLAGS='-fsanitize=thread -g -fno-omit-frame-pointer' LDFLAGS='-fsanitize=thread' \
  cmake -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DQK4_TESTS_ONLY=ON \
  -DCMAKE_PREFIX_PATH="$HOME/qt-tsan"
cmake --build build-tsan --target qk4_tests
TSAN_OPTIONS="halt_on_error=1:second_deadlock_stack=1:suppressions=$PWD/tests/tsan.supp" \
  ctest --test-dir build-tsan --output-on-failure
```

Drop the `suppressions=` to see what is being suppressed.

## Renaming a workflow

A rename starts a new entry in the Actions sidebar; the old file's runs stay under the old name.
Update the README badge, any `gh run list --workflow <file>` in docs, and any required status check
in branch protection. CodeQL's results survive a rename only because `ci-codeql.yml` pins its
`category`; keep that line.

## Build time

The Linux jobs build with `--parallel 4`, the hosted runner's core count, never a bare
`--parallel`: under Makefiles that is an unlimited `make -j`, which ran the RTSan runner out of
memory. Built serially, the CodeQL job's build reached 46 min and then passed its 60-min limit
(2026-11-01), and the unit and ASAN builds took 12 and 15 min. CodeQL builds only the `QK4`
target: with 4 jobs the full build still took 31 min, because the test executables recompile
the app sources they test and CodeQL extracts each of those compiles again.

`scheduled-sanitizers.yml` runs twice a week rather than weekly because of its cache, not because
of its coverage. GitHub evicts a cache that has gone 7 days without being accessed, so a weekly
cron and a 7-day window cancelled out exactly: the TSan-instrumented qtbase was saved at the end of
every run, expired before the next one touched it, and was rebuilt from source every time. The runs
on 2026-11-09, 11-16 and 11-23 each logged `Cache not found` for a byte-identical key, so the cache
had never been used once since the compiler bump. Rebuilding Qt was ~50 minutes of the 53-minute
2026-11-23 run; two warm runs cost less than one cold one, so the second run is free coverage.
Keep the gap between crons under 7 days if either one moves.

The unit, ASAN + UBSAN and RTSan jobs keep a ccache per job (`hendrikmuhs/ccache-action`, saved
in its post step), so a push recompiles only what changed. `ci-codeql.yml` does not: CodeQL
extracts each file while it compiles, and a cache hit would leave that file out of the analysis.

App sources that several test suites use are compiled once, as static libraries in
`tests/CMakeLists.txt` (`qk4_test_*`), instead of once per suite: 324 objects instead of 476 for
the whole test build.
