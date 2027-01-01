// Which projects to run, a job for each shard: all, or those that the commit's message names in [projects: NAME NAME].
// [trace: FILE:LINE …] runs only these tests and keeps their traces.
import fs from 'node:fs';
const all = JSON.parse(fs.readFileSync(new URL('projects.json', import.meta.url)));
const named = /\[projects:([^\]]*)\]/.exec(process.env.MESSAGE ?? '')?.[1].trim().split(/[\s,]+/);
for (const name of named ?? []) if (!all.some(p => p.name === name)) throw new Error(`No project is called ${name}`);
const trace = /\[trace:([^\]]*)\]/.exec(process.env.MESSAGE ?? '')?.[1].trim().split(/[\s,]+/).join(' ') ?? '';
const jobs = all.filter(p => !named || named.includes(p.name)).flatMap(({ name, repo, commit, node, shards: wanted = 1 }) => {
  const shards = trace ? 1 : wanted;
  return Array.from({ length: shards }, (_, i) => ({ name, repo, commit, node, shard: `${i + 1}/${shards}`, label: shards === 1 ? name : `${name}-${i + 1}` }));
});
console.log('trace=' + trace);
console.log('jobs=' + JSON.stringify(jobs));
