# Maintaining the fork

## Merge the original's changes

```sh
packaging/flashwright/merge-upstream.sh
```

It merges `main` of [Blood Browser](https://github.com/context-dot-dev/blood-browser) and keeps the fork's own decisions: the parts listed in `removed.txt` stay out and `README.md` stays ours. It stops when another file conflicts. Changes of ours are small and carry a `Flashwright:` comment, so they're easy to find: `git grep Flashwright: pkg`.

The website's brand pictures aren't covered by the MIT licence, which is why they must stay out.

## Release

Releases are numbered 1, 2, 3 and so on. Pushing the tag `r<number>` builds and tests all five systems and creates the GitHub release:

```sh
git tag r2 && git push origin r2
```

Then set the revision of `flashwright-browser` in Flashwright's `packages/playwright-core/browsers.json` to the same number. Never move a tag: Flashwright versions already published download from it.

## Compiler

`compiler.sh` builds the pinned release of Blood with `compiler.patch` and installs it. The released compiler refuses the browser's code since the state of a page reaches more than 4,096 types ([anomalyco/blood#12246](https://github.com/anomalyco/blood/issues/12246)). It also has two later fixes that programs for Intel Macs need, and a function for sockets on Windows. Its library has the files of `std/` in addition: memory that threads share (`std.sync`), and a value in memory of its own that is used as if it were in place (`std.Kept`), which `compiler.kept.patch` makes possible, and a way to run code that isn't Blood on the same thread (`std.mem.enter_code`, for the interpreter's quick loop: `pkg/engine/js/quick_loop.blood`). `compiler.memory.patch`, `compiler.time.patch` and `compiler.cycles.patch` halve the memory it needs for the browser and the time it takes to check it; the program that comes out is the same. Run it before `./install.sh build`. CI keeps the result in its cache.

On GitHub `compiler.yml` also makes a fast build of the compiler, optimized across its parts and with a profile. The program is the same, and compiling takes a tenth to a fifth less. After a change of the compiler the other jobs use the plain one for the half hour that takes.

## Tests on GitHub

`branch.yml` compiles every pushed branch and runs the unit tests in the files it changes; with `[all tests]` in the commit message it runs all, which `build.yml` always does. Both use `unit-tests.yml`: `packaging/ci/unit_tests.py` splits the tests into groups, each group has a job, and the job `Count` fails unless every test of the workspace ran once and passed.

- A test of `pkg/engine/web` or `pkg/app` compiles the whole engine, however few run. That sets the number of groups: more of them make the longest job hardly shorter.
- The program's job keeps the parts that Clang compiled (`.objects`) for the next push of the branch. Releases compile all of them.
- `packaging/ci/limited.sh` gives the compiler its part of a runner's memory, and tells it how many Clangs to start: it would count by what is free in that part, which is nothing.
- One test that doesn't compile makes the compiler link every other one by itself, which takes hours. A job that takes too long therefore stops, and checks its files to name the one.
