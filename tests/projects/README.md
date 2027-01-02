# Other projects' suites

The Playwright suites of other open source projects, in Chromium's headless shell and in this browser. They show what no suite of ours knows: what breaks for people who replace the browser.

- `projects.json` lists them: the repository, a pinned commit, how to install and build it, and the arguments for `playwright test`. `cwd` is the folder with its Playwright, `rounds` how often both browsers take turns (each goes first as often as the other), `server` what starts the site if their Playwright config doesn't, `shards` how many machines share the suite.
- `.github/workflows/projects.yml` runs them on GitHub when a commit on the branch `projects` has `[projects]` or `[projects: NAME NAME]` in its message. Never run them on a machine of your own: it is other people's code.
- `[projects: NAME] [trace: FILE:LINE FILE:LINE]` (`x60` among them: 60 times each, keeping only failures) runs only these tests in both browsers and keeps their traces in the artifact, with `events-*.txt`: the key, input, focus and selection events of each page (`events.cjs`), to compare line by line.
- Each project keeps its own version of Playwright. The browser takes the place of the headless shell in a copy of its browsers, and the full Chromium isn't there, so a test that asks for it by name fails instead of passing in the wrong browser.
- Tests don't get retries. Those that fail in one browser only run five more times in both. `summary.md` in the artifact `project-NAME` has the result.

Nothing goes back to these projects.
