---
name: finish-branch
description: Use only for the final push of completed code changes. For changes limited to documentation or repository rules, review the diff, commit and push. This skill covers the final review, comment trimming, CRLF and size checks, verification, commit, push and PR link.
---

# Finish a branch

Review against [AGENTS.md](../../../AGENTS.md), the [review checklist](references/review-checklist.md) and the [C++ and Flecs reference](../../../docs/cpp-and-flecs.md).

## Code review

Run all of it on every review, before any build (a wide rebuild takes about an hour in PRoot):

1. `git diff main --stat` — size against the ~1000-line rule; flag an overrun (station-plan branches may exceed it: mention, don't treat as a defect). Look for unexpected whole-file diffs: usually a CRLF file rewritten with LF (step 4).
2. Read the whole diff for bugs and AGENTS.md rule violations. Common findings in this repo are listed in references/review-checklist.md — go through it.
3. Comments — **always fixed in the same pass, without being asked** (user decision 2026-10-13): `git diff main -U0 | grep -E '^(\+\+\+ |\+\s*//)'` lists every comment line the branch adds under its file. Delete each one that restates a name or the code, repeats another comment or a AGENTS.md convention, or is commented-out code. Shorten comments that exceed the [comment rules](../../../AGENTS.md#comments). Moved code counts as added: review moved comments too. Keep the ones that say why, or what the code can't.
4. `python3 .agents/skills/finish-branch/scripts/crlf_restore.py --check [BASE]` lists files whose CRLF line endings the branch lost; run it without `--check` to restore them.
5. Fix what the review found, then report the findings and what was changed.

A review of an already-built branch whose fixes touch only comments needs no rebuild.

## Verify, commit, push

1. Run a build or tests only when explicitly requested, per AGENTS.md. Run the source-list check and check duplicated state using existing binaries that match the change set. Report any binary checks that could not be verified.
2. Commit with a short message (a subject plus a sentence or two of why) ending in the attribution lines the session gives. Never put session or tooling ids in it.
3. `git push -u origin <branch>`; give the user the `https://github.com/Turbohedgehog/zodiac13/pull/new/<branch>` link — the user opens PRs and merges them.
4. Update the plan the branch implements (plan-and-debt skill) in the same branch, before the build.

## Edits across many files

For a sweep (renames, include changes, comment trimming) take the whole diff or grep once, read the targets together, then edit straight through the list. When a script rewrites files, read and write them as bytes so CRLF files stay CRLF.
