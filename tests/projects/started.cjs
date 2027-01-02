/** Writes down which tests run, so that a suite that never ends can say where it is. */
const fs = require('fs');
module.exports = class {
  constructor() { this.running = new Map(); }
  onTestBegin(test, result) { this.write(test.id + result.workerIndex, `${test.location.file}:${test.location.line} ${test.title}`); }
  onTestEnd(test, result) { this.write(test.id + result.workerIndex); }
  write(key, title) {
    if (title) this.running.set(key, title); else this.running.delete(key);
    fs.writeFileSync(process.env.RUNNING_TESTS, [...this.running.values()].join('\n') + '\n');
  }
  printsToStdio() { return false; }
};
