// The demonstrator's recorded session (web/demo-flow.json), run again in the
// page's engine under node:
//
//     node tests/flow.js build-wasm/comtrader_engine.js web/demo-flow.json
//
// The session's text was written once, by an agent, from what Comtrader
// answered then. Each number it cites is a check: the command is run again
// and the number read from its --json. If Comtrader answers otherwise, the
// text no longer tells the truth about what the page shows, and the session
// must be recorded again.
'use strict';
const fs = require('fs');
const path = require('path');

const [engineJs, flowFile] = process.argv.slice(2).map((p) => path.resolve(p));
const Comtrader = require(path.resolve(__dirname, '../web/engine.js'));
const ComtraderEngine = require(engineJs);
const flow = JSON.parse(fs.readFileSync(flowFile, 'utf8'));
const repo = path.resolve(__dirname, '..');

let failed = 0;
function check(ok, what) {
  if (!ok) failed++;
  console.log((ok ? 'ok    ' : 'FAIL  ') + what);
}

const argsOf = (line) => {
  const words = line.trim().split(/\s+/);
  if (words[0] !== 'comtrader') throw new Error('not a comtrader command: ' + line);
  return words.slice(1);
};

// A path into a command's JSON: a key, an index, {key: value..., nth} (the
// nth element with those values, 1 if not given), "length", "sum:FIELD",
// and "from:N" (every element from the Nth on: what follows applies to each).
function follow(x, steps) {
  if (steps.length === 0) return x;
  const [s, ...rest] = steps;
  if (x === undefined || x === null) return undefined;
  if (typeof s === 'number') return follow(x[s], rest);
  if (typeof s === 'object') {
    const nth = s.nth || 1;
    const want = Object.entries(s).filter(([k]) => k !== 'nth');
    const hits = x.filter((e) => want.every(([k, v]) => e[k] === v));
    return follow(hits[nth - 1], rest);
  }
  if (s === 'length') return x.length;
  if (s.startsWith('sum:')) return x.reduce((a, e) => a + e[s.slice(4)], 0);
  if (s.startsWith('from:')) return x.slice(Number(s.slice(5))).map((e) => follow(e, rest));
  return follow(x[s], rest);
}

// "01/01/2000,04:20:24.951336" -> seconds of the day (the dates are one day)
const seconds = (stamp) => {
  const [h, m, sec] = stamp.split(',')[1].split(':').map(Number);
  return h * 3600 + m * 60 + sec;
};

(async () => {
  const ct = await Comtrader.create(ComtraderEngine);
  const rec = path.join(repo, flow.record);
  const base = rec.replace(/\.cfg$/i, '');
  for (const f of [base + '.cfg', base + '.dat']) ct.writeFile('/in/' + path.basename(f), fs.readFileSync(f));

  // the project as the page leaves it: the record open, every channel stored
  ct.chdir('/work');
  check(ct.run(['init']).code === 0, 'init');
  check(ct.run(['open', '/in/' + path.basename(rec), '--as', flow.as]).code === 0, 'open ' + path.basename(rec) + ' --as ' + flow.as);
  check(ct.run(['select', flow.as, '-a', 'all', '-d', 'all']).code === 0, 'every channel stored, as the viewer leaves them');

  const answers = new Map();
  const answer = (line) => {
    if (!answers.has(line)) answers.set(line, ct.run([...argsOf(line), '--json']));
    return answers.get(line);
  };

  flow.steps.forEach((step, k) => {
    const n = 'step ' + (k + 1);
    // the commands in the order the agent ran them, as the page replays them
    for (const line of step.commands) {
      if (/^comtrader help\b/.test(line)) {
        check(ct.run(argsOf(line)).code === 0, n + ': ' + line);
        continue;
      }
      const r = answer(line);
      const fails = step.checks.some((c) => c.run === line && c.fails);
      check(fails ? r.code !== 0 : r.code === 0, n + ': ' + line + (fails ? ' (fails, as it did)' : ''));
    }
    for (const c of step.checks) {
      if (c.fails) continue;
      const r = answer(c.run);
      let got, ok;
      if (c.trigger_ms !== undefined) {
        const info = r.json || {};
        got = (seconds(info.trigger_time) - seconds(info.start_time)) * 1000;
        ok = Math.abs(got - c.trigger_ms) <= c.within;
        check(ok, n + ': the trigger ' + c.trigger_ms + ' ms into the record (' + got.toFixed(3) + ')');
        continue;
      }
      got = follow(r.json, c.path);
      if (c.range) ok = Array.isArray(got) && got.length > 0 && got.every((v) => v >= c.range[0] && v <= c.range[1]);
      else if (c.within !== undefined) ok = typeof got === 'number' && Math.abs(got - c.value) <= c.within;
      else ok = got === c.value;
      const want = c.range ? c.range.join('..') : c.value;
      check(ok, n + ': ' + JSON.stringify(c.path) + ' = ' + want + (ok ? '' : ' (got ' + JSON.stringify(got) + ')'));
    }
  });
  console.log(failed ? failed + ' FAILED' : 'all passed');
  process.exit(failed ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
