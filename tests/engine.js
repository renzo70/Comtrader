// The web page's engine, under node: the same answers as the command.
//
//     node tests/engine.js build-wasm/comtrader_engine.js examples build/comtrader
//
// Runs commands in the WebAssembly module on the examples' records and holds
// what they print against the native command's; reads channels and their
// envelopes and holds them against the samples themselves.
'use strict';
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const [engineJs, examples, native] = process.argv.slice(2).map((p) => path.resolve(p));
const Comtrader = require(path.resolve(__dirname, '../web/engine.js'));
const ComtraderEngine = require(engineJs);

let failed = 0;
function check(ok, what) {
  if (!ok) failed++;
  console.log((ok ? 'ok    ' : 'FAIL  ') + what);
}

// Two JSON values, numbers within a relative 1e-9 (the two builds' math
// libraries differ in the last bit of a sine).
function same(a, b, where, out) {
  if (typeof a === 'number' && typeof b === 'number') {
    const tol = 1e-9 * Math.max(Math.abs(a), Math.abs(b)) + 1e-12;
    if (!(Math.abs(a - b) <= tol) && !(Number.isNaN(a) && Number.isNaN(b))) out.push(where + ': ' + a + ' / ' + b);
  } else if (Array.isArray(a) && Array.isArray(b)) {
    if (a.length !== b.length) out.push(where + ': ' + a.length + ' / ' + b.length + ' items');
    else a.forEach((x, i) => same(x, b[i], where + '[' + i + ']', out));
  } else if (a && b && typeof a === 'object' && typeof b === 'object') {
    const ka = Object.keys(a).sort(), kb = Object.keys(b).sort();
    if (ka.join() !== kb.join()) { out.push(where + ': keys ' + ka.join() + ' / ' + kb.join()); return out; }
    // a phasor compares as a complex number: the angle of one near zero (the
    // zero sequence of a balanced system) is rounding, and differs between
    // compilers, though both phasors are the same to 1e-9
    const phasor = (p) => typeof p.mag === 'number' && typeof p.deg === 'number';
    if (phasor(a) && phasor(b)) {
      const r = Math.PI / 180;
      const dx = a.mag * Math.cos(a.deg * r) - b.mag * Math.cos(b.deg * r);
      const dy = a.mag * Math.sin(a.deg * r) - b.mag * Math.sin(b.deg * r);
      const tol = 1e-9 * Math.max(a.mag, b.mag) + 1e-12;
      if (!(Math.hypot(dx, dy) <= tol)) out.push(where + ': ' + a.mag + '∠' + a.deg + ' / ' + b.mag + '∠' + b.deg);
      ka.filter((k) => k !== 'deg' && k !== 'mag').forEach((k) => same(a[k], b[k], where + '.' + k, out));
    } else {
      ka.forEach((k) => same(a[k], b[k], where + '.' + k, out));
    }
  } else if (a !== b) {
    out.push(where + ': ' + JSON.stringify(a) + ' / ' + JSON.stringify(b));
  }
  return out;
}

function nativeJson(args, cwd) {
  let text;
  try {
    text = execFileSync(native, args, { cwd, encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] });
  } catch (e) {
    text = e.stdout || '';
  }
  return JSON.parse(text.trim().split('\n').pop());
}

(async () => {
  const ct = await Comtrader.create(ComtraderEngine);
  const put = (file) => ct.writeFile('/in/' + path.basename(file), fs.readFileSync(file));

  // ---- commands on files: the same JSON as the native command
  const sel = path.join(examples, '1-comtrade/sel421_ag_fault');
  put(sel + '.cfg');
  put(sel + '.dat');
  const pl4 = path.join(examples, '3-pl4/psrc074.pl4');
  put(pl4);
  const cases = [
    [['analyze', 'sel421_ag_fault.cfg', '--json'], 'analyze on a COMTRADE file'],
    [['analyze', 'sel421_ag_fault.cfg', '--z1', '40,80', '--z0', '120,75', '--json'], 'analyze with the line'],
    [['channels', 'sel421_ag_fault.cfg', '--json'], 'channels'],
    [['soe', 'sel421_ag_fault.cfg', '--json'], 'soe'],
    [['analyze', 'psrc074.pl4', '--freq', '60', '--json'], 'analyze on a .pl4'],
    [['analyze', 'psrc074.pl4', '--json'], 'analyze on a .pl4 with no frequency (an error)'],
    [['nosuch', '--json'], 'an unknown command'],
  ];
  const cev = fs.readdirSync(path.join(examples, '5-sel-cev')).find((f) => /\.cev$/i.test(f));
  if (cev) {
    put(path.join(examples, '5-sel-cev', cev));
    cases.push([['analyze', cev, '--json'], 'analyze on a .cev']);
    cases.push([['soe', cev, '--json'], 'soe on a .cev']);
  }
  // a CSV, as a script writes one: a 50 Hz line, a to ground at 0, the trip at 30 ms
  const tmp = fs.mkdtempSync(path.join(require('os').tmpdir(), 'engine-csv-'));
  {
    let text = 't,VA,VB,VC,IA,IB,IC,TRIP\n';
    for (let i = 0; i < 1000; i++) {
      const t = -0.05 + i / 4000, w = 2 * Math.PI * 50, row = [t.toFixed(6)];
      for (let ph = 0; ph < 3; ph++) row.push((63.5 * Math.sin(w * t - 2.0943951 * ph) * (ph === 0 && t >= 0 ? 0.4 : 1)).toFixed(4));
      for (let ph = 0; ph < 3; ph++) row.push((200 * Math.sin(w * t - 2.0943951 * ph - 0.5) + (ph === 0 && t >= 0 ? 3000 * Math.sin(w * t - 1.4) : 0)).toFixed(3));
      row.push(t >= 0.03 ? 1 : 0);
      text += row.join(',') + '\n';
    }
    fs.writeFileSync(path.join(tmp, 'fault.csv'), text);
    put(path.join(tmp, 'fault.csv'));
    cases.push([['analyze', 'fault.csv', '--json'], 'analyze on a CSV']);
    cases.push([['channels', 'fault.csv', '--json'], 'channels of a CSV']);
    // the same run as PSCAD writes it: an index and an .out
    let inf = '', out = '';
    const lines = text.trim().split('\n'), head = lines[0].split(',');
    head.slice(1).forEach((d, k) => { inf += 'PGB(' + (k + 1) + ') Output Desc="' + d + '" Group="Main" Max=2.0 Min=-2.0 Units=""\n'; });
    for (const line of lines.slice(1)) out += line.split(',').map((x) => ' ' + Number(x).toExponential(6).replace(/e([+-])(\d)$/, 'E$10$2').replace('e', 'E')).join('') + '\n';
    fs.writeFileSync(path.join(tmp, 'run.inf'), inf);
    fs.writeFileSync(path.join(tmp, 'run_01.out'), out);
    put(path.join(tmp, 'run.inf'));
    put(path.join(tmp, 'run_01.out'));
    cases.push([['analyze', 'run.inf', '--json'], 'analyze on a PSCAD run']);
    // and as PowerFactory exports it: objects, variables
    const pf = 'All calculations,' + head.slice(1).map((d) => 'Grid\\' + d + '.ElmTerm').join(',') + '\n' +
               head.map((d, k) => '"' + (k ? 'm:' + d + ' in kV' : 'b:tnow in s') + '"').join(',') + '\n' + lines.slice(1).join('\n') + '\n';
    fs.writeFileSync(path.join(tmp, 'pf.csv'), pf);
    put(path.join(tmp, 'pf.csv'));
    cases.push([['channels', 'pf.csv', '--json'], 'channels of a PowerFactory export']);
    cases.push([['soe', 'pf.csv', '--json'], 'soe on a PowerFactory export']);
  }
  ct.chdir('/in');
  for (const [args, what] of cases) {
    const here = ct.run(args);
    const dir = /psrc/.test(args[1] || '') ? path.dirname(pl4) : /\.cev$/i.test(args[1] || '') ? path.join(examples, '5-sel-cev')
              : /\.(csv|inf)$/i.test(args[1] || '') ? tmp : path.dirname(sel);
    const there = nativeJson(args, dir);
    const diff = here.json ? same(here.json, there, '', []) : ['no JSON: ' + here.out + here.err];
    check(diff.length === 0, what + (diff.length ? ': ' + diff.slice(0, 3).join('; ') : ''));
  }
  check(ct.list('/tmp').length === 0, 'the commands on files leave nothing in /tmp');
  fs.rmSync(tmp, { recursive: true, force: true });

  // ---- a project, in the engine's memory
  ct.chdir('/work');
  check(ct.run(['init']).code === 0, 'init');
  check(ct.run(['open', '/in/sel421_ag_fault.cfg', '--as', 'sel']).code === 0, 'open');
  const status = ct.ask(['status']);
  check(status.records && Object.keys(status.records).join() === 'sel', 'status names the record');
  const a = ct.ask(['analyze', 'sel']);
  const r = a.records.sel;
  check(r.fault.type === 'AG' && Math.abs(r.onset.t - 0.0925) < 1e-9 && Math.abs(r.clearing.t - 0.1865) < 1e-4,
        'analyze in the project: AG, 0.0925 s, cleared 0.1865 s');

  // ---- a channel: its samples and its envelope
  const ia = ct.column('sel', 'IAW');
  check(ia.size > 0 && ia.rate === 2000 && ia.unit === 'A', 'column: ' + ia.size + ' samples at ' + ia.rate + ' Hz, ' + ia.unit);
  const x = Array.from(ct.samples(ia));
  const stats = ct.ask(['stats', 'sel.IAW']);
  const peak = x.reduce((p, v) => Math.max(p, Math.abs(v)), 0);
  const s = JSON.stringify(stats);
  check(s.indexOf(String(peak).slice(0, 8)) >= 0, 'the samples\' peak is the one stats gives (' + peak.toFixed(3) + ')');
  const t = (i) => ia.start + i / ia.rate;
  let bad = 0, tried = 0;
  for (const [t0, t1, n] of [[t(0), t(ia.size), 100], [t(0), t(ia.size), 7], [t(-50), t(ia.size + 50), 333],
                             [t(100.3), t(480.7), 40], [t(200), t(210), 50], [0.09, 0.2, 1200]]) {
    const env = ct.envelope(ia, t0, t1, n);
    const a0 = (t0 - ia.start) * ia.rate, b0 = (t1 - ia.start) * ia.rate, w = (b0 - a0) / n;   // in samples
    for (let k = 0; k < n; k++) {
      const first = (pos) => Math.min(ia.size, Math.max(0, Math.ceil(pos)));
      const i0 = first(a0 + k * w), i1 = first(a0 + (k + 1) * w);
      let lo = Infinity, hi = -Infinity;
      for (let i = Math.max(0, i0 - 1); i < i1; i++) { lo = Math.min(lo, x[i]); hi = Math.max(hi, x[i]); }
      tried++;
      if (i1 <= i0) { if (!Number.isNaN(env.data[2 * k]) || !Number.isNaN(env.data[2 * k + 1])) bad++; continue; }
      if (env.data[2 * k] !== Math.fround(lo) || env.data[2 * k + 1] !== Math.fround(hi)) bad++;
    }
  }
  check(bad === 0, 'the envelope is the least and the greatest of each column (' + tried + ' columns)');
  const sum = ct.column('sel', 'IAW+IAX'), iax = ct.column('sel', 'IAX');
  const xs = ct.samples(sum), xw = ct.samples(ia), xx = ct.samples(iax);
  let off = 0;
  for (let i = 0; i < sum.size; i++) off = Math.max(off, Math.abs(xs[i] - (xw[i] + xx[i])));
  check(sum.size === ia.size && off < 1e-9, 'a sum of channels, sample by sample');
  check(ct.column('sel', 'IAW').id === ia.id, 'a channel read twice is kept once');

  // ---- what cannot be done says so, and the engine goes on
  let said = '';
  try { ct.column('sel', 'NOPE'); } catch (e) { said = e.message; }
  check(/NOPE/.test(said), 'an unknown channel: ' + said.slice(0, 60));
  try { ct.column('nosuch', 'IAW'); said = ''; } catch (e) { said = e.message; }
  check(said !== '', 'an unknown record: ' + said.slice(0, 60));
  ct.writeFile('/in/alone.cfg', fs.readFileSync(sel + '.cfg'));
  const alone = ct.run(['analyze', '/in/alone.cfg', '--json']);
  check(alone.code !== 0 && !ct.dead, 'a .cfg with no .dat is refused: ' + ((alone.json && alone.json.error) || alone.err).slice(0, 70));
  ct.writeFile('/in/junk.cfg', new TextEncoder().encode('this is not a record\n'));
  ct.writeFile('/in/junk.dat', new Uint8Array(10));
  const junk = ct.run(['analyze', '/in/junk.cfg', '--json']);
  check(junk.code !== 0 && !ct.dead, 'a file that is no record is refused: ' + ((junk.json && junk.json.error) || junk.err).slice(0, 70));
  // the fault locators, on the same project as the native command's
  {
    const pick = ['select', 'sel', '-a', 'VAY,VBY,VCY,IAW,IBW,ICW'];
    const loc = ['locate', '--loop', 'ag', '--v', 'sel.VAY,VBY,VCY', '--i', 'sel.IAW,IBW,ICW', '--z1', '40,80', '--z0', '120,75',
                 '--at', '0.15', '--prefault', '0.05', '--length', '100', '--json'];
    ct.run(pick);
    const here = ct.run(loc);
    const proj = fs.mkdtempSync(path.join(require('os').tmpdir(), 'engine-locate-'));
    for (const args of [['init'], ['open', sel + '.cfg', '--as', 'sel'], pick])
      execFileSync(native, args, { cwd: proj, stdio: 'ignore' });
    const there = nativeJson(loc, proj);
    fs.rmSync(proj, { recursive: true, force: true });
    const diff = here.json ? same(here.json, there, '', []) : ['no JSON: ' + here.out + here.err];
    const methods = here.json && here.json.estimates ? here.json.estimates.map((e) => e.method).join(', ') : '';
    check(diff.length === 0 && /takagi/.test(methods), 'locate (' + methods + ')' + (diff.length ? ': ' + diff.slice(0, 3).join('; ') : ''));
  }
  let again = true;
  for (let k = 0; k < 100 && again; k++) again = ct.run(['analyze', 'sel', '--json']).json.records.sel.fault.type === 'AG';
  check(again, 'a hundred commands in a row');
  ct.forget();
  check(ct.column('sel', 'IAW').size === ia.size, 'forget, and read again');

  // ---- a project served from Windows (comtrader view there): its files as
  // the page is handed them (C:/...), the records as the project names them
  // (C:\..., ..\...), in an engine of its own
  const win = await Comtrader.create(ComtraderEngine);
  win.windowsPaths();
  const bytes = (ext) => fs.readFileSync(sel + ext);
  win.writeFile('C:/data/fault.cfg', bytes('.cfg'));
  win.writeFile('C:/data/fault.dat', bytes('.dat'));
  win.writeFile('C:/Users/r/proj/rel.cfg', bytes('.cfg'));
  win.writeFile('C:/Users/r/proj/rel.dat', bytes('.dat'));
  win.chdir('/');
  win.chdir('C:/Users/r/proj');
  check(win.run(['init']).code === 0 && win.exists('/C:/Users/r/proj/.comtrader'), 'Windows paths: the project at C:/Users/r/proj');
  const opens = [['C:\\data\\fault.cfg', 'abs'], ['c:\\data\\fault.cfg', 'lower'], ['..\\proj\\rel.cfg', 'back'], ['rel.cfg', 'rel']];
  for (const [file, as] of opens) {
    const r = win.run(['open', file, '--as', as, '--json']);
    check(r.code === 0, 'Windows paths: open ' + file + (r.code === 0 ? '' : ': ' + r.err));
  }
  const sw = win.run(['select', 'abs', '-a', 'IAW', '--json']);
  check(sw.code === 0, 'Windows paths: select reads C:\\data\\fault.dat' + (sw.code === 0 ? '' : ': ' + sw.err));
  const aw = win.run(['analyze', 'back', '--json']);
  check(aw.code === 0 && aw.json.records.back.fault.type === 'AG', 'Windows paths: analyze a record opened as ..\\proj\\rel.cfg');
  check(!ct.m.FS._windowsPaths && ct.run(['status']).code === 0, 'Windows paths: only in the engine asked to');

  console.log(failed === 0 ? 'all passed' : failed + ' FAILED');
  process.exit(failed === 0 ? 0 : 1);
})().catch((e) => { console.log('FAIL  ' + (e && e.stack ? e.stack : e)); process.exit(1); });
