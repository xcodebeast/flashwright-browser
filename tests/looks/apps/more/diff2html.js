const root = document.getElementById('root'), dark = /dark/.test(location.search), el = (style = '', tag = 'div') => { const e = document.createElement(tag); e.style.cssText = style; root.append(e); return e; };
import { html } from 'diff2html'; import 'diff2html/bundles/css/diff2html.min.css'; root.style.padding = '16px';
const diff = `diff --git a/src/queue.ts b/src/queue.ts
index 4b825dc..e69de29 100644
--- a/src/queue.ts
+++ b/src/queue.ts
@@ -1,12 +1,14 @@
 import { Job } from './job';
 
-export function next(jobs: Job[]) {
-  return jobs.shift();
+export function next(jobs: Job[], now = Date.now()) {
+  const ready = jobs.findIndex(j => j.at <= now);
+  return ready < 0 ? undefined : jobs.splice(ready, 1)[0];
 }
 
 export class Queue {
   private _jobs: Job[] = [];
 
-  get size() { return this._jobs.length; }
+  get length() { return this._jobs.length; }
   add(job: Job) { this._jobs.push(job); }
 }
diff --git a/notes.md b/notes.md
new file mode 100644
index 0000000..3b18e51
--- /dev/null
+++ b/notes.md
@@ -0,0 +1,3 @@
+# Notes
+
+A job waits until its time has come.
`;
root.innerHTML = html(diff, { drawFileList: true, matching: 'lines', outputFormat: 'side-by-side', colorScheme: dark ? 'dark' : 'light' });
