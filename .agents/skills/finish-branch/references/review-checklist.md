# Review checklist

Findings that came up in this repo's reviews, beyond AGENTS.md's rules themselves.

## Diff size and comments

- A branch's total diff should average no more than 1000 lines of code. Exceeding this is acceptable only in exceptional cases.
- If a branch exceeds this limit, flag it immediately during code review. Branches of the station plans (`docs/station-primitives-plan.md`, `docs/station-systems-plan.md`) may exceed it when a stage can't be split meaningfully (user decision 2026-10-05): mention the size, don't treat it as a defect. The hub's grid chain (`docs/multi-grid-plan.md`, "Наклонный модуль": filter, body, mesh, blueprint, docking) is one branch by the same kind of decision (user, 2026-11-01).

- Every review also checks the comments the branch adds (`git diff main -U0 | grep '^+\s*//'`), moved ones included: each one that restates a name or the code, repeats another comment or a documented convention, or exceeds the repository's comment length guidance is deleted or shortened in the same review, without being asked.

See the [repository comment rules](../../../../AGENTS.md#comments) for when to keep a comment.

## Behaviour

- Player input: a new mechanism that can drop, delay or collapse an action (rate limits, queues, sampling once per frame) breaks AGENTS.md's "every action reaches the simulation". Check the stall and long-frame cases.
- Phase order: moving a system to another phase can add a frame of latency or race with an unordered phase (e.g. the platform's `ReadEvents` against `ClearActionFramePhase`). Independent phases are ordered by path, not intent; give a system its own phase with an explicit `depends_on` when order matters.
- Determinism: anything that reaches state must not depend on hash-map iteration, entity ids or float accumulation; results gathered from parallel or unordered work are sorted by a key.
- Incremental against full: an incremental path (rooms, openings, block events) needs a test comparing it with a full rebuild on random edits.
- Iterators and references into a container that the same code then grows (`push_back` after `find`).

## Code

- More than five parameters in a project-owned function. Group related inputs in a named struct if that clarifies the call site.
- Reset or copy of state field by field. Assign the complete value and preserve only values with a separate lifetime.
- Coordinate conversions with intermediate objects. Use a direct, explicitly typed conversion when it gives the same result.
- Choices repeated across validation, serialization, defaults, or UI. Define the canonical values once and derive each consumer's choices from them.
- Constants, keys and helpers defined twice (a struct built from settings in two places: give it one function).
- Extract an `if` condition with more than three boolean operands joined by `&&` or `||` into a named predicate function. Count operands inside parentheses toward the same limit.
- A comparison or equality written by hand where `operator== = default` would do.
- Tuning numbers as constants instead of settings; magic numbers; an epsilon or tolerance written as a literal (`1e-5f`) in code or in a test's `EXPECT_NEAR`/`isApprox`: name it or use `z13::math::kEpsilon`. Explain what a non-obvious coefficient controls and why its value is appropriate.
- The same element indexed two or three times in a row (`nodes_[i].a`, `nodes_[i].b`, `dirty_[i]` read and then written): one reference, or build the value and insert it whole.
- New headers: include what the file uses, and no more — a wide header pulled in for one type (measure with perf-measure's `header_width.py`).
- New `.cpp`/`.fbs` listed in its `CMakeLists.txt`.
- A helper the code already has, written again: grep `lib_core/utils` and the file's own anonymous namespace before adding a conversion, a sign, a clamp or a near-equality (`Sign` in `wall_seam.cpp` for `x < 0 ? -1 : 1` branches; `z13::math::ToRadians`/`ToDegrees` for degrees; `z13::math::kEpsilon`).
- Before writing a utility or helper, search the repository for an existing implementation, starting with the relevant module and shared utilities such as `lib_core/utils`. Reuse an existing function if its behavior matches, including edge cases. If the repository has no suitable function, check the standard library and dependencies already in use before writing one.
- Check every changed division. A division whose divisor can be 0 or NaN (a setting, a size, a norm, a count, `1.f / x`, `tan`): guarded at the division, not trusted to the schema's `min` ([numeric code](../../../../docs/cpp-and-flecs.md#numeric-code)).
- A floating-point value compared with zero or another float by `==`: test the integers it comes from (`isZero()` on an integer vector), or compare within a tolerance named once.
- A `switch` that only maps one enum to a value or a list (a panel per layer, a layout field per button): a `constexpr std::array` indexed by the enumerator (with a `static_assert` on its size) or a table of member pointers reads shorter and can't lose a case to `[[fallthrough]]`. Keep the `switch` when each case does different work.
- A list of every enumerator kept next to the enum (the layers to scan, the modes to cycle): derive it from the table instead, so a new enumerator is added in one place.

- Code that runs every frame for hundreds of objects (culling, picking, per-portal or per-prop math) is written with plain structs and arrays of `float`, not Eigen expressions: a Debug build (the one we develop and measure in) keeps every temporary, and the same loop costs 3-5 times as much (`Frustum::Intersects`, `Through`). Keep Eigen at the edges of such code, and leave a comment on each such place saying why it is not Eigen ([data and containers](../../../../docs/cpp-and-flecs.md#data-containers-and-names)).

## Tests

- New behaviour has a test that fails without the change (follow the test-on-request rule in AGENTS.md for any execution).
- Tests reach shipped assets through `z13_tests/shipped_station.h` and reuse the registration helpers.

## Docs

- The plan the branch implements says what was done and how it differs, with measurements (plan-and-debt skill).
- The [codebase map](../../../../docs/codebase-map.md) still names the right files after moves and splits.
