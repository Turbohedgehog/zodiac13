# Plans in docs/

| Document | Covers | Where to look |
|---|---|---|
| [`client-server-plan.md`](client-server-plan.md) | ENet client-server: sync model, protocol, lifecycle; its six stages are merged | "Технический долг" — the project-wide debt list |
| [`net-core.md`](net-core.md) | the net core's model (tick function and inputs), invariants И1–И8, audit findings Н1–Н11 | "Порядок работ" (`f/net-convergence-test`, `f/net-final-horizon` done → `f/net-clock-jump` …), "Ревизия избыточного кода" |
| [`net-scenarios.md`](net-scenarios.md) | the net's scenarios step by step (start, join, play, clock, resync, hitches, loss, leave, late join): who sends what, settings, failures | reference, no stages; update with the code it describes |
| [`code-revision-plan.md`](code-revision-plan.md) | revising every module for redundant mechanisms against its core logic | "Порядок работ" (net first, then one branch per module), "Кандидаты" |
| [`net-simplification-plan.md`](net-simplification-plan.md) | simplifying the network session code | "Порядок работ" (stages 1-4 done), "Отложено до замеров" |
| [`action-delivery-plan.md`](action-delivery-plan.md) | delivering look/actions and smoothing remote players | stage 2 `f/look-hints` open; "Открытые вопросы" |
| [`remote-sync-research.md`](remote-sync-research.md) | measurements behind remote smoothing | research, no stages |
| [`network-sync-plan.md`](network-sync-plan.md), [`state-restore-plan.md`](state-restore-plan.md), [`serialization-plan.md`](serialization-plan.md) | action log + snapshot history, save/restore, one snapshot format | done; background for the code |
| [`network-scaling-plan.md`](network-scaling-plan.md) | scaling the network to ~200 players (sectors, interest) | "Порядок работ", "Открытые вопросы" |
| [`interest-design.md`](interest-design.md) | the client's partial world for stage 4б: enter/leave events, per-sector hashes, order of the three branches | "Порядок работ", "Открытые вопросы" |
| [`chat-plan.md`](chat-plan.md) | text chat like SS13: local speech by range, radio frequencies with encryption keys; the server picks the recipients | "Порядок работ", "Открытые вопросы" |
| [`server-plan.md`](server-plan.md) | dedicated server: session phases, lobby, finalizer, admin console, mods, Docker | "Порядок работ", "Риски и открытые вопросы" |
| [`console-plan.md`](console-plan.md) | quake-like console | stage 1 done |
| [`main-menu-plan.md`](main-menu-plan.md) | main menu | — |
| [`base-building-plan.md`](base-building-plan.md) | base building overall; stations parts superseded by the two station plans | stages `f/build-tools`, `f/build-undo`, `f/base-save`, `f/base-net` |
| [`station-primitives-plan.md`](station-primitives-plan.md) | block primitives, palette, test stations, load measurements | stages 0-7 done; "Замеры нагрузки", snapshot step (в) open |
| [`station-systems-plan.md`](station-systems-plan.md) | rooms, render culling, lights, gas, power, doors, gravity, thread pool | "Порядок работ" (20 stages, many done), dependency line, "Открытые вопросы" |
| [`performance-research-plan.md`](performance-research-plan.md) | long operations, profiling tools, load agents | table "Долгие операции", "Решения под вопросом", stages `f/profiling-tools` → `f/perf-baseline` |
| [`frame-time-plan.md`](frame-time-plan.md) | why a frame is slow (19 fps at one spot on Windows Release) and how to see it: frame breakdown in the overlay, toggles, a headless simulation bench for PRoot | "Порядок работ", "Замеры" |
| [`multi-grid-plan.md`](multi-grid-plan.md) | several grids (asteroids, rotated builds) | stages `f/grid-model` ... `f/grid-docking`; planned before `f/utility-contract` |
| [`oblique-walls-plan.md`](oblique-walls-plan.md) | oblique walls and space partition | stages 0-1 done (partition bench, incremental rooms) |
| [`skew-station-plan.md`](skew-station-plan.md) | the `shard` station: a small fragment of the future big station, with walls at different angles; grows with the oblique-walls stages | zones table, "Порядок работ" |
| [`station-import-plan.md`](station-import-plan.md) | importing the Blender-built station into the game: the map export contract and the map-to-blueprint converter | "Порядок работ", "Открытые вопросы" |
| [`dynamic-objects-plan.md`](dynamic-objects-plan.md) | items, kinematics, debris, asteroids | stage 0 `f/dynamic-bench` first |
| [`android-plan.md`](android-plan.md) | Android build and touch controls: joysticks, on-screen inventory, the building tool as an item, context actions | "Порядок работ" (`f/android-build` first), "Открытые вопросы" |
| [`android-local-build-plan.md`](android-local-build-plan.md) | building the APK on the phone itself (NDK, `aapt2`, Gradle under PRoot) and installing and running the game by script | "Порядок работ" (`f/android-local-toolchain` first), "Открытые вопросы" |
| [`asset-pack-plan.md`](asset-pack-plan.md) | packing assets/ and config/ into one archive read on every platform (release packages, APK without unpacking) | stages `f/asset-source` → `f/asset-pack`, "Открытые вопросы" |
| [`ss13-reference.md`](ss13-reference.md) | Space Station 13 as the gameplay reference: what is repeated, and each difference with its reason | table "Отличия", grows with every gameplay decision |
| [`station-editor-plan.md`](station-editor-plan.md) | the in-game station editor and the station graph pipeline: graph with properties (rooms, corridors, atria, shafts, ramps) → walls, networks, hull; frames with blended gravity | "Порядок работ" (`f/station-editor-prototype` first), "Открытые вопросы" |
| [`codebase-map.md`](codebase-map.md) | the per-module description of the codebase (AGENTS.md keeps one line per group) | update when a module is added, moved or split |
| `station-layout/` | generators of the shipped station blueprints (`generate_layout.py`, `generate_spire.py`, `generate_shard.py`, `generate_octant.py` — the Blender station `octant` from `blender/export/station_map.json`) | scripts, deck plans |
