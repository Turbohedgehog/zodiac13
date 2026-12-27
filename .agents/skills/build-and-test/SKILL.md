---
name: build-and-test
description: Builds zodiac13 and runs its tests, including the detached build-and-wait workflow PRoot needs, stopping a stale build and the CI checks to run before a push. Use when asked to build, rebuild, run the tests or ctest, or check how a running build is going ("собери", "пересобери", "прогони тесты", "запусти ctest", "какой статус", "проверь, что собирается").
---

# Build and test

Follow the build, checkout and test-on-request rules in [AGENTS.md](../../../AGENTS.md#build--test).

## Commands

- Build and launch: `python3 make.py -b` (Debug: `build/`, `bin/`, installs to `install/`) / `-br` (Release: `build-release/`, `bin-release/`, no install), `--bench` adds the benchmarks, `--profile` the Tracy zones; run what was built with `python3 z13.py` (`--game`, `--server [PORT]`, `--tests [--filter]`, `--bench [--filter]`, `--release` for the Release build). The output directory is the CMake cache variable `Z13_BIN_DIR`.
- `ccache` is picked up automatically when installed (`apt install ccache`). Give it room for several trees (`ccache -M 20G`; set on the PRoot box 2026-10-16): one Debug build is ~2.2 GB of objects, and 5 GB held about two, so switching branches, `--render` and back, or reverting a fix to check a test evicted what the next build needed (51 % hits).
- With GCC a target precompiles the headers its `PRECOMPILE` list names (`Z13_PRECOMPILE_HEADERS`; the CMake launcher passes ccache the sloppiness it needs for them). A source that forgot `#include <flecs.h>` or Eigen still compiles here; the clang CI job, built without them, catches it, or locally `-DZ13_PRECOMPILE_HEADERS=OFF`.

- Run builds and tests only on explicit request, following AGENTS.md. A test-only request uses the existing binaries without rebuilding. Use `python z13.py --tests --filter 'Suite.*'` for selected Google Tests or pass CTest filters after `--`.

## Test conventions

- Label in `src/tests/CMakeLists.txt` as `heavy` any new test that takes over 10 s in Debug.
- For GoogleTest suites parameterized over shipped scenes, use indices from `testing::Range(std::size_t{0}, scenes.size())` and resolve them against one cached scene list in both the fixture and the parameter name callback. In `test_station_test.cpp`, `ValuesIn` with a vector of strings triggered an internal compiler error in GCC 14.2 on ARM64. Use that file as the example.

## Build configuration

- Debug builds compile the math libraries and the plugins that tick them (`rooms`, `primitives`, `grid`, `cell_light`, `touch`, `outline`, `bullet_module`, `atmos_module`, `net_module`: `OPTIMIZE_IN_DEBUG` in `z13_add_library` and `z13_add_plugin`) with `-O1` on GCC and Clang and `/O2` without runtime checks on MSVC, since Eigen (and Boost.Graph, which `rooms` no longer uses) run 8-70 times as slowly at `-O0`; `-DZ13_DEBUG_OPTIMIZE=OFF` turns it off for debugging one of them. A new library of heavy math gets the same flag.
- Sources and schemas are listed explicitly in each `CMakeLists.txt` (no globs): add a new `.cpp`/`.fbs` there; CI's `.github/scripts/check_listed_sources.py` fails on an unlisted one.
- See [shared libraries and plugin state](references/triplets.md) when changing dependency linkage.

## Detached builds (PRoot, or any build longer than a few minutes)

Let the background waiter report completion. For a status request, check the expected artifact or short status summary first. Read only the relevant log lines after a failure or if the summary cannot answer the question.

A foreground build hung the session before. The scripts below are Python and work on Linux and Windows; logs go to `<temp>/z13-build` unless `--log-dir` says otherwise. Always:

1. Start it detached: `python3 .agents/skills/build-and-test/scripts/build.py [--tests] [--keep-going] [--target T] [--config C] [--build-dir build-release]`. It picks `-j3` in PRoot and there builds without the renderer (`Z13_BUILD_RENDER=OFF`: no `raylib_module`, CI builds it; `--render` puts it back, reconfiguring only when the option changes, with `VCPKG_MAX_CONCURRENCY=1`), writes `build.log` (and `ctest.log` when tests are requested and `--tests` is used after a successful build) ending in an `EXIT <code>` line, and the PID for `stop_build.py`. `--config` is for multi-config generators (Visual Studio).
2. Wait in a background tool call: `python3 .agents/skills/build-and-test/scripts/wait_build.py`. It prints the unique compiler errors, or the test summary and the failed tests.
3. For "какой статус?": `python3 .agents/skills/build-and-test/scripts/wait_build.py --status` prints `[n/N]`, the errors so far and how many tests ran, without waiting. Answer with the step count, errors, and a time estimate from the pace of the last check.

## One build per change set

- Finish every edit, the review and the comment trimming required by AGENTS.md before starting the build: a build that touches a wide header takes about an hour in PRoot, and the user objected to running it twice.
- If new edits make a running build stale, stop it rather than let it finish: `python3 .agents/skills/build-and-test/scripts/stop_build.py` (stops the whole process group build.py recorded, never by matching command lines).
- A refactor that touches many files (header splits, renames): build with `--keep-going` (`ninja -k 0`) so all errors arrive in one pass, fix them together, then rebuild incrementally.
- Comment-only edits after a green run need no rebuild.
- While iterating, `build.py --target <module>` finds compile errors without the whole tree, and `python z13.py --tests --filter 'Suite.*'` runs just the branch's tests; the test runner itself links every module, so it rebuilds nearly everything once a widely included header (schemas' `*_generated.h`, `building_tuning_generated.h`) changes. Before a push, run the checks below. Verify a fresh build only when the user requests one.

## Before a push

Run the source-list check and use matching existing binaries for the duplicated-state check. Report any binary check that could not be verified:

- `python3 .github/scripts/check_listed_sources.py` — every `.cpp`/`.fbs` listed in its `CMakeLists.txt`.
- `python3 .github/scripts/check_duplicated_state.py bin/zodiac13 bin/libz13_core.so bin/modules/*/*.so` (on Windows the `.exe` and `.dll` files) — data defined in more than one binary, see references/triplets.md.

## References

- references/proot.md — why the caps exist, the full vcpkg rebuild procedure, flaky GitHub downloads, why Claude Code itself freezes in PRoot and the `ulimit -n` workaround.
- references/triplets.md — shared flecs/spdlog/z13_core, what `PluginSmoke` and the duplicated-state check guard.
