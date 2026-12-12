# Zodiac 13

## Local builds

- Use the repository's scripts for builds and launches. For Debug, run `python make.py -b` and then `python z13.py`. For Release, run `python make.py -br` and then `python z13.py --release`.
- Run the scripts from the project root. Use the build and launch commands provided by the project without substituting custom CMake, compiler, or launcher commands.
- Keep the build reproducible from the current checkout with the same project scripts a developer runs locally.
- Build from the user's existing Zodiac 13 checkout. Use `build/` and `bin/` for Debug, `build-release/` and `bin-release/` for Release.
- Use the game's runtime files from the matching output directory. On Windows, launch the graphical client with that directory as its working directory.
- Use the existing checkout for the task. Create a separate checkout, worktree, or alternative build directory only if the user explicitly requests it. If the checkout is read-only, report the access issue.
- See `CLAUDE.md` for the rest of the project's build and test conventions.
