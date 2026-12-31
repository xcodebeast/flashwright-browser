// hang.cjs ROUNDS: the steps of "should filter local paths from unsafe launch options", again and again, with a look at the processes when the server doesn't exit.
const { spawn, execSync } = require('child_process'), http = require('http'), fs = require('fs'), path = require('path'), os = require('os');
const root = path.resolve(process.argv[3]), pw = require(root + '/packages/playwright-core');
const rounds = +process.argv[2] || 40, tmp = fs.mkdtempSync(os.tmpdir() + '/hang-');
const server = http.createServer((q, r) => { r.setHeader('Content-Type', 'application/octet-stream'); r.setHeader('Content-Disposition', 'attachment'); r.end('Hello world'); }).listen(0);
const sleep = ms => new Promise(f => setTimeout(f, ms));
(async () => {
  const times = []; let hung = 0;
  const a = path.join(tmp, 'a'), d = path.join(tmp, 'd'); fs.writeFileSync(a, ''); fs.writeFileSync(d, '');
  for (let i = 0; i < rounds && hung < 3; i++) {
    const log = [], env = { ...process.env, DEBUG: 'pw:browser*,pw:protocol', DEBUG_FILE: tmp + '/log' }; delete env.PWTEST_UNDER_TEST;
    fs.writeFileSync(tmp + '/log', '');
    const p = spawn('node', [root + '/packages/playwright-core/cli.js', 'run-server', '--unsafe'], { env, detached: true });
    let up; const url = new Promise(f => up = f), exited = new Promise(f => p.on('exit', f));
    p.stdout.on('data', x => { const m = /Listening on (\S+)/.exec(x); if (m) up(m[1]); }); p.stderr.resume();
    let step = 'connect';
    const work = (async () => {
      const b = await pw.chromium.connect(await url, { headers: { 'x-playwright-launch-options': JSON.stringify({ channel: 'flashwright-browser', artifactsDir: a, downloadsPath: d }) } });
      const c = await b.newContext(); await c.tracing.start({ snapshots: true }); const page = await c.newPage(); step = 'content';
      await page.setContent(`<a href="http://localhost:${server.address().port}/download">download</a>`); step = 'download';
      const [dl] = await Promise.all([page.waitForEvent('download'), page.click('a')]); step = 'failure'; await dl.failure(); step = 'tracing';
      await c.tracing.stop({ path: tmp + '/t.zip' }); step = 'context'; await c.close(); step = 'browser'; await b.close(); step = 'server';
      process.kill(-p.pid, 'SIGINT'); await exited; step = 'done';
    })().catch(e => { step += ' ' + e.message; });
    const from = Date.now(); await Promise.race([work, sleep(8000)]); times.push(Date.now() - from);
    if (step !== 'done') {
      hung++; console.log(`round ${i} stuck at ${step}`);
      console.log(execSync(`ps -eo pid,ppid,pgid,sid,stat,wchan:24,etimes,args | grep -E 'run-server|flashwright-browser' | grep -v grep | cut -c1-200`).toString());
      for (const pid of execSync(`pgrep -f 'flashwright-browser/flashwright-browser' || true`).toString().trim().split('\n').filter(Boolean)) {
        try { console.log(pid, fs.readdirSync(`/proc/${pid}/fd`).map(f => { try { return f + '=' + fs.readlinkSync(`/proc/${pid}/fd/${f}`); } catch { return ''; } }).join(' '));
          for (const t of fs.readdirSync(`/proc/${pid}/task`)) console.log('  thread', t, fs.readFileSync(`/proc/${pid}/task/${t}/comm`, 'utf8').trim(), fs.readFileSync(`/proc/${pid}/task/${t}/wchan`, 'utf8'), fs.readFileSync(`/proc/${pid}/task/${t}/syscall`, 'utf8').slice(0, 60).trim());
        } catch (e) { console.log(pid, e.message); }
      }
      fs.copyFileSync(tmp + '/log', `hang-${i}.log`);
      try { process.kill(-p.pid, 'SIGKILL'); } catch {}
      await sleep(500);
    }
  }
  times.sort((x, y) => x - y); console.log(`${rounds} rounds, ${hung} stuck, median ${times[times.length >> 1]} ms, longest ${times.at(-1)} ms`);
  fs.rmSync(tmp, { recursive: true }); process.exit();
})();
