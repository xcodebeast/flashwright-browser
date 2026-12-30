# Do pages look as in Chromium?

Playwright tests compare screenshots with `toHaveScreenshot()`. These scripts draw about 160 pages and elements in Playwright's headless Chromium and in Flashwright Browser, and compare them with Playwright's own comparator at its default settings.

```bash
node build.mjs OUT FLASHWRIGHT                       # once: builds the pages (needs bun)
node run.mjs OUT FLASHWRIGHT --browsers BROWSERS     # everything in the real browser, about 5 minutes
```

`FLASHWRIGHT` is a built checkout of Flashwright, `BROWSERS` a `PLAYWRIGHT_BROWSERS_PATH` with both browsers. The pages are listed in `cases.mjs`. Pictures depend on the fonts installed, so set `FONTCONFIG_FILE` to a set of fonts like the one of the machine that tests run on. Try a second set too, with another OUT: Ubuntu's fonts hide mistakes in choosing a font that show on a machine with few of them.

For work on layout, text and painting there is a quick way without the whole browser:

```bash
node freeze.mjs OUT FLASHWRIGHT                      # once: keeps the pages as they are after their scripts ran
blood build looks.probe.main -o PROBE                # a program that only lays out and draws
node quick.mjs OUT FLASHWRIGHT PROBE --only text     # also --dsf 2, --mobile
node crop.mjs OUT quick NAME X Y W H                 # Chromium, ours and the difference side by side
```

`snippets.mjs` has small pages that each show one rule. Add one there for a rule you change. `fit.py` compares the fitted letters with FreeType's.
