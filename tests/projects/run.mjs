// run.mjs NAME SHARD DIR PROGRAM OUT: a project's Playwright suite in Chromium's headless shell and in PROGRAM, and what differs.
// Both run with the project's own Playwright: PROGRAM takes the place of the headless shell in a copy of its browsers.
// TRACE="FILE:LINE …" runs only these tests, with traces. With x60 among them, 60 times each, and only failures leave a trace.
import { spawn, spawnSync } from 'node:child_process';
import { createRequire } from 'node:module';
import { fileURLToPath } from 'node:url';
import fs from 'node:fs';
import path from 'node:path';

const [name, shard, dirArgument, program, outArgument] = process.argv.slice(2);
const project = JSON.parse(fs.readFileSync(new URL('projects.json', import.meta.url))).find(p => p.name === name);
const dir = path.resolve(dirArgument), cwd = path.join(dir, project.cwd ?? ''), out = path.resolve(outArgument), temp = process.env.RUNNER_TEMP ?? '/tmp';
const REPEATS = 5, MOST_REPEATED = 60, LONGEST_RUN_MS = (project.minutes ?? 50) * 60_000;
const browsers = { chromium: path.join(temp, 'browsers-chromium'), ours: path.join(temp, 'browsers-ours'), old: path.join(temp, 'browsers-old') };
const env = { ...process.env, CI: 'true', FORCE_COLOR: '0', ...project.env };
fs.mkdirSync(out, { recursive: true });

function shell(command, where = dir) {
  console.log(`::group::${command}`);
  const { status } = spawnSync('bash', ['-c', command], { cwd: where, env, stdio: 'inherit' });
  console.log('::endgroup::');
  if (status !== 0) throw new Error(`${command}: exit code ${status}`);
}

function playwrightCli() {
  const require = createRequire(path.join(cwd, 'package.json'));
  for (const packageName of ['@playwright/test', 'playwright']) {
    try {
      const file = require.resolve(`${packageName}/package.json`);
      return { cli: path.join(path.dirname(file), 'cli.js'), version: JSON.parse(fs.readFileSync(file)).version };
    } catch {}
  }
  throw new Error('No Playwright here');
}

function installBrowsers({ cli }) {
  env.PLAYWRIGHT_BROWSERS_PATH = browsers.chromium;
  shell(`node "${cli}" install --with-deps chromium`, cwd);
  useNewShell();
  fs.cpSync(browsers.chromium, browsers.ours, { recursive: true });
  // Older Node versions have no `fs.globSync`.
  const files = fs.readdirSync(browsers.ours, { recursive: true });
  const shells = files.filter(file => /^chromium_headless_shell-[^/]*\/[^/]*\/(chrome-headless-shell|headless_shell)$/.test(file));
  if (shells.length !== 1) throw new Error(`Expected one headless shell, got ${shells}`);
  fs.copyFileSync(program, path.join(browsers.ours, shells[0]));
  fs.chmodSync(path.join(browsers.ours, shells[0]), 0o755);
  // Without the full Chromium no test can run in it unnoticed.
  for (const folder of files.filter(file => /^chromium-[^/]*$/.test(file))) fs.rmSync(path.join(browsers.ours, folder), { recursive: true });
}

/** The headless shell that this browser is compared with takes the place of the project's own, which draws scrollbars in an older style. The old one stays for `old`. */
function useNewShell() {
  const folder = fs.readdirSync(browsers.chromium).find(file => file.startsWith('chromium_headless_shell-')), at = path.join(browsers.chromium, folder, 'chrome-linux');
  fs.cpSync(browsers.chromium, browsers.old, { recursive: true });
  fs.rmSync(at, { recursive: true });
  shell(`curl -sSfLo new.zip https://storage.googleapis.com/chrome-for-testing-public/159.0.8154.6/linux64/chrome-headless-shell-linux64.zip && unzip -q new.zip && mv chrome-headless-shell-linux64 "${at}" && mv "${at}/chrome-headless-shell" "${at}/headless_shell" && "${at}/headless_shell" --version`, temp);
}

/** Playwright takes a browser whose user agent doesn't say "Headless" for one with a window, where page.pause() waits for a person.
 * Ours doesn't say it, and Flashwright knows that. Here a project's own Playwright is told, for both browsers alike. */
function knowBothAreHeadless({ cli }) {
  const core = path.dirname(createRequire(createRequire(cli).resolve('playwright/package.json')).resolve('playwright-core/package.json')), asks = /!\w+\.userAgent\.includes\((['"])Headless\1\)/g;
  const files = fs.readdirSync(path.join(core, 'lib'), { recursive: true }).filter(file => file.endsWith('.js')).map(file => path.join(core, 'lib', file));
  const asking = files.filter(file => fs.readFileSync(file, 'utf8').match(asks));
  if (!asking.length) throw new Error('Playwright no longer asks the user agent whether the browser has a window');
  for (const file of asking) fs.writeFileSync(file, fs.readFileSync(file, 'utf8').replace(asks, 'false'));
}

/** The site under test, for projects whose Playwright config doesn't start it. */
async function startServer({ command, url }) {
  console.log(`server: ${command}`);
  const log = fs.openSync(path.join(out, 'server.log'), 'w');
  spawn('bash', ['-c', command], { cwd: dir, env, detached: true, stdio: ['ignore', log, log] }).unref();
  for (let second = 0; second < 180; second++) {
    if (await fetch(url).then(response => response.ok, () => false)) return;
    await new Promise(done => setTimeout(done, 1000));
  }
  throw new Error(`${url} didn't answer\n${fs.readFileSync(path.join(out, 'server.log'), 'utf8').slice(-4000)}`);
}

let firstRunMs = 0;
/** Runs the suite. Gives each test's result by its name, and the time all of it took. */
function runSuite({ cli }, browser, label, more = []) {
  const report = path.join(temp, `${label}.json`), running = path.join(temp, 'running.txt'), hang = path.join(out, `hang-${label}.txt`);
  // Four times what the first run took is more than any that still goes on.
  const longest = firstRunMs ? Math.max(4 * firstRunMs, 6 * 60_000) : LONGEST_RUN_MS;
  const watcher = spawn(fileURLToPath(new URL('hang.sh', import.meta.url)), [String(Math.round(longest / 1000) - 100), running, hang], { detached: true, stdio: 'ignore' });
  const args = [cli, 'test', ...(project.args ?? []), `--reporter=json,${fileURLToPath(new URL('started.cjs', import.meta.url))}`, '--retries=0', `--output=${path.join(temp, 'output-' + label)}`, ...more];
  console.log(`${label}: playwright ${args.slice(1).join(' ')}`);
  const start = Date.now();
  const { status, stderr } = spawnSync('node', args, { cwd, timeout: longest, killSignal: 'SIGINT', maxBuffer: 1 << 30, stdio: ['ignore', 'pipe', 'pipe'],
    env: { ...env, PLAYWRIGHT_BROWSERS_PATH: browsers[browser], PLAYWRIGHT_JSON_OUTPUT_NAME: report, PLAYWRIGHT_JSON_OUTPUT_FILE: report, RUNNING_TESTS: running } });
  const ms = Date.now() - start;
  firstRunMs ||= ms;
  try { process.kill(-watcher.pid); } catch {}
  if (fs.existsSync(hang)) console.log(fs.readFileSync(hang, 'utf8'));
  if (!fs.existsSync(report)) throw new Error(`${label}: no report, exit code ${status}\n${String(stderr).slice(-4000)}`);
  const { suites, errors } = JSON.parse(fs.readFileSync(report));
  fs.rmSync(report);
  const tests = new Map();
  const walk = (suite, titles) => {
    for (const child of suite.suites ?? []) walk(child, [...titles, child.title]);
    for (const spec of suite.specs ?? []) {
      for (const test of spec.tests) {
        const id = [`${spec.file}:${spec.line}`, ...titles, spec.title].join(' › ');
        const result = test.results.at(-1);
        const known = tests.get(id) ?? { at: `${spec.file}:${spec.line}`, passed: 0, failed: 0, skipped: 0, ms: 0, error: '' };
        known[test.status === 'skipped' ? 'skipped' : test.status === 'expected' ? 'passed' : 'failed']++;
        known.ms += result?.duration ?? 0;
        if (test.status === 'unexpected') known.error ||= plain(result?.error?.message ?? result?.status ?? 'did not run') + '\n' + plain(result?.error?.snippet ?? '');
        tests.set(id, known);
      }
    }
  };
  for (const suite of suites) walk(suite, []);
  const count = key => [...tests.values()].reduce((sum, test) => sum + test[key], 0);
  const run = { label, browser, ms, passed: count('passed'), failed: count('failed'), skipped: count('skipped'), errors: errors.map(e => plain(e.message ?? '')).slice(0, 5), tests: Object.fromEntries(tests) };
  fs.writeFileSync(path.join(out, `${label}.json`), JSON.stringify(run, null, 1));
  console.log(`${label}: ${run.passed} passed, ${run.failed} failed, ${run.skipped} skipped in ${(ms / 1000).toFixed(1)} s`, run.errors.join('\n'), ...[...tests].filter(([, test]) => test.failed).slice(0, 20).map(([id]) => `\n  failed: ${id}`));
  return run;
}

function plain(text) { return text.replace(/\x1b\[[\d;]*m/g, '').slice(0, 2500); }

/** Tests that passed in every run of one browser and failed in a run of the other. */
function failsOnlyIn(browser, runs) {
  const mine = runs.filter(run => run.browser === browser), theirs = runs.filter(run => run.browser !== browser);
  return [...new Set(mine.flatMap(run => Object.keys(run.tests)))].filter(id => mine.some(run => run.tests[id]?.failed) && theirs.every(run => run.tests[id]?.passed));
}

/** Tests that leave themselves out in this browser, for something it lacks, and passed in every run of Chromium. */
function skipsOnlyHere(runs) {
  const mine = runs.filter(run => run.browser === 'ours'), theirs = runs.filter(run => run.browser !== 'ours');
  return [...new Set(mine.flatMap(run => Object.keys(run.tests)))].filter(id => mine.some(run => run.tests[id]?.skipped) && theirs.every(run => run.tests[id]?.passed));
}

function repeat(playwright, ids, runs, label) {
  const places = [...new Set(ids.map(id => runs.find(run => run.tests[id]).tests[id].at))].slice(0, MOST_REPEATED);
  // One line can stand for hundreds of tests. Repeating so many would take hours and say nothing new.
  if (!places.length || ids.length > MOST_REPEATED) return [];
  return ['chromium', 'ours'].map(browser => runSuite(playwright, browser, `${label}-${browser}`, [...places.map(asFilter), `--repeat-each=${REPEATS}`]));
}

function asFilter(place) { return place.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'); }

function traceTests(playwright, words) {
  const places = words.filter(word => !/^x\d+$/.test(word)), times = words.find(word => /^x\d+$/.test(word))?.slice(1);
  const how = times ? ['--trace=retain-on-failure', `--repeat-each=${times}`] : ['--trace=on', '--workers=1'];
  for (const browser of ['chromium', 'ours']) {
    env.EVENTS = path.join(out, `events-${browser}.txt`);
    env.NODE_OPTIONS = `${process.env.NODE_OPTIONS ?? ''} --require=${fileURLToPath(new URL('events.cjs', import.meta.url))}`;
    runSuite(playwright, browser, `trace-${browser}`, [...places.map(asFilter), ...how]);
    fs.cpSync(path.join(temp, `output-trace-${browser}`), path.join(out, `trace-${browser}`), { recursive: true });
  }
}

function report({ version }, runs, onlyOurs, onlyChromium, again) {
  const lines = [`## ${name} ${shard}`, '', `Playwright ${version}, ${project.repo}@${project.commit.slice(0, 10)}`, '', '| Run | Passed | Failed | Skipped | Time |', '| --- | --- | --- | --- | --- |'];
  for (const run of [...runs, ...again]) lines.push(`| ${run.label} | ${run.passed} | ${run.failed} | ${run.skipped} | ${(run.ms / 1000).toFixed(1)} s |`);
  const score = (id, browser) => { const test = again.find(run => run.browser === browser)?.tests[id]; return test ? `${test.failed}/${test.failed + test.passed}` : '–'; };
  for (const [title, ids, browser] of [['Fails only in this browser', onlyOurs, 'ours'], ['Fails only in Chromium', onlyChromium, 'chromium']]) {
    lines.push('', `### ${title}: ${ids.length}`, '');
    for (const id of ids) {
      const error = runs.find(run => run.browser === browser && run.tests[id]?.failed).tests[id].error;
      // Flashwright runs these in Chromium anyway: the test, or its project, names it.
      if (error.includes("Executable doesn't exist")) { lines.push(`- ${id}: asks for the full Chromium by name`); continue; }
      lines.push(`- ${id}: fails ${score(id, 'ours')} here, ${score(id, 'chromium')} in Chromium`, ...error.split('\n').filter(line => line.trim()).slice(0, 8).map(line => '      ' + line.slice(0, 220)));
    }
  }
  const skipped = skipsOnlyHere(runs);
  lines.push('', `### Skipped only in this browser: ${skipped.length}`, '', ...skipped.map(id => `- ${id}`));
  const text = lines.join('\n') + '\n';
  fs.writeFileSync(path.join(out, 'summary.md'), text);
  if (process.env.GITHUB_STEP_SUMMARY) fs.appendFileSync(process.env.GITHUB_STEP_SUMMARY, text.slice(0, 900_000));
  console.log(text);
}

shell(project.install);
const playwright = playwrightCli();
installBrowsers(playwright);
knowBothAreHeadless(playwright);
if (project.build) shell(project.build);
if (project.server) await startServer(project.server);
if (process.env.TRACE) {
  traceTests(playwright, process.env.TRACE.split(' '));
  process.exit();
}
const share = shard.endsWith('/1') ? [] : [`--shard=${shard}`];
const runs = [];
// How many of the project's pictures the new Chromium doesn't draw as the old one did; then its own take their place.
runSuite(playwright, 'chromium', 'before', share);
runSuite(playwright, 'chromium', 'update', [...share, '--update-snapshots=changed']);
for (let round = 1; round <= (project.rounds ?? 1); round++) {
  // Each goes first as often as the other, so that caches the first run fills don't decide the times.
  const order = round % 2 ? ['chromium', 'ours'] : ['ours', 'chromium'];
  for (const browser of order) runs.push(runSuite(playwright, browser, `${browser}-${round}`, share));
  if (round === 1) fs.cpSync(path.join(temp, 'output-ours-1'), path.join(out, 'pictures'), { recursive: true });
}
const onlyOurs = failsOnlyIn('ours', runs), onlyChromium = failsOnlyIn('chromium', runs);
report(playwright, runs, onlyOurs, onlyChromium, repeat(playwright, [...onlyOurs, ...onlyChromium], runs, 'again'));
