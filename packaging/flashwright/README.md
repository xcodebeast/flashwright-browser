# Maintaining the fork

## Merge the original's changes

```sh
packaging/flashwright/merge-upstream.sh
```

It merges `main` of [Blood Browser](https://github.com/context-dot-dev/blood-browser) and keeps the fork's own decisions: the parts listed in `removed.txt` stay out and `README.md` stays ours. It stops when another file conflicts. Changes of ours are small and carry a `Flashwright:` comment, so they're easy to find: `git grep Flashwright: pkg`.

The website's brand pictures aren't covered by the MIT licence, which is why they must stay out.

## Release

Releases are numbered 1, 2, 3 and so on. Pushing the tag `r<number>` builds and tests all three systems and creates the GitHub release:

```sh
git tag r2 && git push origin r2
```

Then set the revision of `flashwright-browser` in Flashwright's `packages/playwright-core/browsers.json` to the same number. Never move a tag: Flashwright versions already published download from it.

## Compiler

`compiler.sh` builds the pinned release of Blood with `compiler.patch` and installs it. Its library has the files of `std/` in addition: memory that threads share (`std.sync`), and a value in memory of its own that is used as if it were in place (`std.Kept`). The released compiler refuses the browser's code since the state of a page reaches more than 4,096 types ([anomalyco/blood#12246](https://github.com/anomalyco/blood/issues/12246)). Run it before `./install.sh build`. CI keeps the result in its cache.
