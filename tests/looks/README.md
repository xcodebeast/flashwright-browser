# Do pages look as in Chromium?

Playwright tests compare screenshots with `toHaveScreenshot()`. These scripts draw about 230 pages and elements in Playwright's headless Chromium and in Flashwright Browser, and compare them with Playwright's own comparator at its default settings.

```bash
node build.mjs OUT FLASHWRIGHT                       # once: builds the pages (needs bun)
node run.mjs OUT FLASHWRIGHT --browsers BROWSERS     # everything in the real browser, about 8 minutes
```

`FLASHWRIGHT` is a built checkout of Flashwright, `BROWSERS` a `PLAYWRIGHT_BROWSERS_PATH` with both browsers. The pages are listed in `cases.mjs`. Pictures depend on the fonts installed, so set `FONTCONFIG_FILE` to a set of fonts like the one of the machine that tests run on. Try a second set too, with another OUT: Ubuntu's fonts hide mistakes in choosing a font that show on a machine with few of them.

For work on layout, text and painting there is a quick way without the whole browser:

```bash
node freeze.mjs OUT FLASHWRIGHT                      # once: keeps the pages as they are after their scripts ran
blood build looks.probe.main -o PROBE                # a program that only lays out and draws
node quick.mjs OUT FLASHWRIGHT PROBE --only text     # also --dsf 2, --mobile
node crop.mjs OUT quick NAME X Y W H                 # Chromium, ours and the difference side by side
```

Some differences aren't ours to remove:

- At a scale of 2, a page with date or time fields, or with the controls of a loaded sound, isn't drawn the same twice in Chromium itself. Laying out their icons resets the scale its font cache works with, and every font used for the first time after that is hinted as on a screen with few pixels.
- A page is compared where its animations stop. One that never ends, like a turning wheel, can differ.

`snippets.mjs` has small pages that each show one rule. Add one there for a rule you change. `fit.py` compares the fitted letters with FreeType's.
