# Zodiac 13

## Local builds

- Use the existing checkout and run the project's scripts from its root. Use a separate checkout, worktree or build directory only on explicit request. Report a read-only checkout.
- For Debug, run `python make.py -b` and then `python z13.py` with `build/` and `bin/`. For Release, run `python make.py -br` and then `python z13.py --release` with `build-release/` and `bin-release/`. Use the matching runtime files. On Windows, launch the graphical client with the matching output directory as its working directory.
- Keep builds reproducible with these scripts and `VCPKG_ROOT` set for manifest mode. Use the [build-and-test skill](.agents/skills/build-and-test/SKILL.md) for flags, prerequisites and verification procedures.

## Build & test

- Run builds only when the user explicitly asks for a build. Implementation, review, `finish-branch`, a push, and a request to run tests do not authorize a build. A test request uses the existing binaries. If they are missing or stale, report the blocker and wait for a build request.
- Run tests only on request. Limit the run to newly added tests or tests involved in the problem being investigated, unless the user requests broader coverage. A build, code review or push does not trigger a test run.
- When the user asks to fix a CI build or test failure, commit and push the fix to the current branch without waiting for a separate push request. Local builds and tests still require an explicit request.
- Run long builds detached. Wait for builds, tests and other background jobs to finish using a background waiter. For a status request, check the expected artifact or short status summary first. Read relevant log lines only after a failure or if the summary cannot answer the question.
- Delegate raw build-log reading to the lightest available model, preferring `gpt-6-luna` at `low` when available. Have it return a short summary. Wait for completion and use the exit code or status summary first. Read only relevant lines after completion when the build fails or the summary is insufficient, or on an explicit status request when the short status cannot answer it. Avoid periodic log reads.
- In PRoot, cap builds at `-j3`. Run a full vcpkg rebuild detached with `VCPKG_MAX_CONCURRENCY=2` and `-j2`. Stop stale builds by their recorded process group, using the procedure in the build-and-test skill.
- List each new `.cpp` or `.fbs` explicitly in `CMakeLists.txt`. Keep dependencies with process-wide state shared across plugins.

## Codebase map

- `src/lib_core` provides the shared runtime and state machinery. `src/lib_z13` contains gameplay plugins, shared components under `components/`, and stateless libraries. `src/lib_raylib_module` handles rendering, platform and GUI.
- `src/zodiac13` is the game entry point. `src/lib_z13/z13_launcher` loads plugins. `src/tests` contains the test runner.
- Use the [codebase map](docs/codebase-map.md) for module locations and responsibilities, [BUILDING.md](BUILDING.md) for developer setup, and the [plan index](docs/plans.md) for design plans and debt.

## Module ownership

- Keep types and algorithms private to the module that owns their behavior. Put data in shared components only when it represents game state or a contract consumed by multiple modules. Share a stable, stateless API only when there are independent consumers for the same behavior.
- For behavior that can apply to features owned by multiple modules, use a shared property, tag, or capability. Each feature owner declares it, and consumers check it through the shared contract. Keep feature names and concrete variant checks inside their owning module. For example, a feature that prevents construction declares the shared blocking property, so construction handles new blockers without changes.
- For stations, share the pieces the simulation uses, such as grids, blocks, walls, openings, docks, conduits and gravity zones. The building module owns placement, cutting, insertion, assembly, and the temporary data those operations need. Editors and other callers request work or consume the resulting data through the module boundary. A preview of a construction operation uses the same builder as placement.

## Flecs components

Read the relevant sections of the [C++ and Flecs reference](docs/cpp-and-flecs.md#flecs-components) before changing ECS state, registration, scheduling or plugin boundaries.

- Register components using `RegisterComponent` or `RegisterComponents`. Save and network state use flat data on `StateEntity` or a stateful singleton. Declare `State`, `Singleton`, `SessionScoped` and `PlayerBound` independently where applicable. Give enums held by components named namespaces, tests included.
- Store native per-entity objects in side tables keyed by entity ID and share shapes by shape. Runtime-only singleton pImpls use a `shared_ptr` named `state_` with backing type `State`. Other components carry no raw or owning pointer fields.
- Keep the shared snapshot fingerprint scheme and call `modified<T>()` after state writes through `get_mut` or `ensure`. Per-kind hashing, caches or watches need the user's decision.
- Update derived data in systems from current state. Observers handle external events and use `OnSet` when reading the assigned value. Station blocks change through `SpawnBlock` and `DestroyBlock`. Consumers use `BlockChangeReader`, declare their phase before `ClearBlockChangesPhase` and resync after restores.
- Register plugins in the lifecycle stages and declare their actual phase dependencies with phase types in named namespaces. Keep plugin headers private. Shared types or logic belong in components or shared libraries.
- Declare singleton query and observer terms directly. Declare `.read<...>()` for component checks in callbacks and `.write<...>()` for changes later systems need. Use `ImmediateScope` when a callback must read its own ECS mutations immediately. Verify the actual schedule before reasoning about phase order.
- Use `RequestRollback` or `DeferRollback` for replay between ticks. Keep other deltas off a world with a pending restore.

## Code style

Follow the [Google C++ Style Guide](https://google.github.io/styleguide/cppguide.html) and read the relevant [repository conventions](docs/cpp-and-flecs.md#code-style) for C++ changes.

- Keep each function focused on one responsibility and at one level of abstraction. Split functions that combine independently meaningful responsibilities into named functions that express those responsibilities.
- Prefer modern C++, RAII, standard containers and views. Keep components and plain data separate from calculations. Use one header/source pair per non-trivial class, named domain namespaces and brace initialization. Put braces around all control-flow bodies.
- Extract an `if` condition with more than three boolean operands joined by `&&` or `||` into a named predicate function. Count operands inside parentheses toward the same limit.
- Reuse existing types, components, data formats and APIs when adding a feature. Before introducing a new entity or abstraction, check what already serves that role. Add one only when existing options cannot preserve the required behavior, invariant or module boundary.
- Before writing a utility or helper, search the repository for an existing implementation, starting with the relevant module and shared utilities such as `lib_core/utils`. Reuse an existing function if its behavior matches, including edge cases. If the repository has no suitable function, check the standard library and dependencies already in use before writing one.
- Return `std::expected` or `z13::Status` for failures and `std::optional` for absence. Let the system, observer or launcher log a failure once.
- Branch on typed error codes, enums, or structured error data. Never compare diagnostic message text to decide control flow.
- Use Eigen for vectors and related scalar fields. Use `std::array` for fixed-size collections and serialized coordinate tuples. Convert coordinate tuples to Eigen for vector calculations. Measure hot-loop exceptions and explain them in the code. Use named enum values, shared field types and named map keys.
- Use named constants for paths, tolerances and other meaningful values. Reuse the owner's constants and shipped-asset helpers in tests. Put behavior tuning in validated settings and synchronize it with clients.
- Guard unsafe divisors at the operation and use a named tolerance for computed values near zero. Use `constexpr std::string_view` for string constants and follow the reference's lifetime and termination rules at C API boundaries.

## Working in this repo

- Some files are CRLF on purpose (e.g. `vcpkg.json`): preserve their line endings when editing them; a text-mode rewrite turns them into a whole-file diff.
- Gameplay mechanics follow Space Station 13, reworked and simplified (`docs/ss13-reference.md`): a gameplay decision says how SS13 does it and why ours differs, and each new difference gets a line there. Only mechanics are taken — never code, art, sounds or texts from SS13 codebases (AGPL / CC BY-SA).
- A fixed port of a local service (debug channel, tools) goes below 32768, outside the ephemeral range (32768-60999 on Linux and Android) the system hands to outgoing connections, so a connection of ours can't take it first; the port is a setting with a `cli`, and 0 means "any free one" for tests.
- The player's experience comes first: every action the player performs is registered and reaches the simulation, never dropped, held back or collapsed into its last value (a resync, rollback or lag included; input the pause menu swallows is not a gameplay action). When a network or performance mechanism would cost input, change the mechanism, not the input (see `AdoptCatchUp`, which merges own input a Resync lacks).
- Render-side mechanisms (smoothing, effects) work for every rendered entity with the relevant component, keyed per entity in a side table — not special-cased for today's brush or camera; more meshes and animations are coming.
- Pre-alpha: changing the save/snapshot format needs no migration of player data; only regenerate saves checked into the repo or tests.
- Tests reuse the project's registration helpers (`RegisterComponent`, `RegisterComponentMeta`) and say why when they can't.
- The user opens and merges pull requests; push the branch and give the link.

## Model delegation

- Use `gpt-6.2-sol` with `medium` reasoning as the lead model for task analysis, specification writing, and final review. Select the lead model when starting the session.
- Once a spec is ready, delegate its implementation to a `gpt-6-luna` subagent with `medium` reasoning when the session supports it. Include the relevant repository context, expected behavior, scope, acceptance criteria, and project verification commands.
- Run independent specs in parallel when their file ownership is disjoint. The lead resolves scope changes and reviews the combined diff against the specs and verification results.
- If the implementation model or delegation is unavailable, the lead implements the spec directly. Follow any model or delegation override the user requests for the task.

## Comments

Write self-documenting code. Comments explain non-obvious decisions, usually in one or two sentences. For a non-obvious formula, name it when it has a standard name and explain the property used. Refer to existing explanations for shared conventions. Keep commit messages short and omit session IDs and tooling metadata.

## Branch size

Aim for at most 1,000 changed lines of code per branch. Flag larger branches during review and apply the documented station-plan exceptions in the [review checklist](.agents/skills/finish-branch/references/review-checklist.md#diff-size-and-comments).

## Code review

Use the [review checklist](.agents/skills/finish-branch/references/review-checklist.md). Every review checks added and moved comments and trims redundant or overly long ones in the same pass.

## Skills

Open the relevant skill before starting its task. The links below also work in agents that require manual skill loading.

- [`build-and-test`](.agents/skills/build-and-test/SKILL.md) — building and testing, detached builds and their status in PRoot, stopping a stale build, CI checks before a push.
- [`finish-branch`](.agents/skills/finish-branch/SKILL.md) — use only for the final push of completed code changes. For changes limited to documentation or repository rules, review the diff, commit and push. Use ordinary Git operations to update main after a merge.
- [`perf-measure`](.agents/skills/perf-measure/SKILL.md) — benchmarks, trustworthy measurements on the dev box, prototyping in a benchmark, header width.
- [`plan-and-debt`](.agents/skills/plan-and-debt/SKILL.md) — where plans and debts are, what's next, recording a finished stage or resolved debt.
- [`station-geometry`](.agents/skills/station-geometry/SKILL.md) — drawing walls, floors and ceilings in station blueprints (generate_hub.py): joints, panel limits, the wall-joint checker, what to do about chamfers, burrs and teeth.
- [`github-pr`](.agents/skills/github-pr/SKILL.md) — reading PR state and review comments through the GitHub API.
