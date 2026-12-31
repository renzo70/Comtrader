// The viewer, in a browser: the page opened as its users open it, the
// pointer moved over it, what it shows read back.
//
//     node tests/viewer.js web/dist/comtrader.html build/comtrader examples [build/test_ring_writer] [--shots DIR]
//
// Needs Firefox (tests/web/bidi.js drives it, with no window). Four ways in:
// the page from the disk with files chosen in it, a record's file given to
// `comtrader view`, a project served while it changes in the terminal, and
// (with the ring's test writer) a live run followed, frozen and measured;
// and (with the bus's test writer beside it) a process bus followed the same way.
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawn, execFileSync } = require('child_process');
const { Browser } = require('./web/bidi.js');

const argv = process.argv.slice(2);
const shots = argv.indexOf('--shots') >= 0 ? path.resolve(argv[argv.indexOf('--shots') + 1]) : '';
const plainArgs = argv.filter((a, i) => a !== '--shots' && argv[i - 1] !== '--shots');
const [page, ct, examples] = plainArgs.slice(0, 3).map((p) => path.resolve(p));
const writer = plainArgs[3] ? path.resolve(plainArgs[3]) : '';
const wait = (ms) => new Promise((r) => setTimeout(r, ms));

let failed = 0;
function check(ok, what) {
  if (!ok) failed++;
  console.log((ok ? 'ok    ' : 'FAIL  ') + what);
}

// `comtrader view` on a free port: {srv, url}
const serve = (args, cwd) => new Promise((resolve, reject) => {
  const srv = spawn(ct, ['view', '--no-browser', '--json', '--port', '0', '--page', page].concat(args), { cwd, stdio: ['ignore', 'pipe', 'inherit'] });
  srv.stdout.once('data', (d) => resolve({ srv, url: JSON.parse(String(d).split('\n')[0]).url }));
  srv.once('exit', () => reject(new Error('comtrader view ended')));
});

(async () => {
  const b = await Browser.start(9300 + Math.floor(Math.random() * 400), 1400, 900);
  const S = (expr) => b.json('(() => { const S = comtraderViewer.S; return ' + expr + '; })()');
  const text = (id) => b.json('document.getElementById("' + id + '").textContent');
  const center = (sel) => b.json('(() => { const r = (' + sel + ').getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()');
  const until = async (expr, ms) => {
    const t = Date.now();
    for (;;) {
      if (await b.json('!!(' + expr + ')')) return true;
      if (Date.now() - t > (ms || 15000)) return false;
      await wait(100);
    }
  };
  const shot = async (name) => { if (shots) { fs.mkdirSync(shots, { recursive: true }); await b.shot(path.join(shots, name + '.png')); } };
  const procs = [];
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'ct-view-'));
  try {
    // ---- the page from the disk: no server, files chosen in it
    await b.go('file://' + page);
    check((await b.ready()) === '1', 'the page starts from the disk');
    const choose = async (files) => {
      const r = await b.send('script.evaluate', { expression: 'document.getElementById("f-open")', target: { context: b.ctx }, awaitPromise: false });
      await b.send('input.setFiles', { context: b.ctx, element: { sharedId: r.result.sharedId }, files });
    };
    const sel = path.join(examples, '1-comtrade/sel421_ag_fault');
    await choose([sel + '.cfg', sel + '.dat']);
    check(await until('comtraderViewer.S.records.has("sel421_ag_fault")'), 'a .cfg and its .dat, chosen in the page');
    check((await S('S.records.get("sel421_ag_fault").analysis.fault.type')) === 'AG', 'its fault is found: AG');
    const panels = await S('S.panels.map(p => p.kind + ":" + (p.traces ? p.traces.map(t => t.ch + "/" + t.slot).join(",") : p.rows.length))');
    check(panels[0] === 'analog:VAY/1,VBY/2,VCY/3' && panels[1] === 'analog:IAW/1,IBW/2,ICW/3' && /^digital:/.test(panels[2]),
          'the fault\'s voltages, its currents and the digitals that change: ' + panels.join(' | '));
    await choose([path.join(examples, '2-two-records/sel421_ab_1705.cfg')]);
    check(await until('/needs its .dat/.test(document.getElementById("status").textContent)'), 'a .cfg alone: ' + await text('status'));
    await shot('disk');

    // ---- a record's file given to the command; its frequency given in the page
    const one = await serve([path.join(examples, '3-pl4/psrc074.pl4')], tmp);
    procs.push(one.srv);
    await b.go(one.url);
    check((await b.ready(30000)) === '1' && (await S('Array.from(S.records.keys()).join()')) === 'psrc074', 'comtrader view FILE.pl4');
    check((await S('S.records.get("psrc074").analysis.frequency')) === 60 && (await S('S.records.get("psrc074").f0')) === 60, 'its frequency is measured on its signals: 60 Hz');
    check((await S('S.records.get("psrc074").analysis.fault.type')) === 'AG', 'and its fault is found: AG');
    const pressed = 'Array.from(document.querySelectorAll("#side .pick button")).filter(x => x.getAttribute("aria-pressed") === "true").map(x => x.textContent).join()';
    check((await b.json(pressed)) === '60 Hz', 'the page says which');
    await b.click(...(await center('Array.from(document.querySelectorAll("#side .pick button")).find(x => x.textContent === "50 Hz")')));
    check(await until('comtraderViewer.S.records.get("psrc074").f0 === 50') && (await b.json(pressed)) === '50 Hz', 'one chosen in the page is the one used');
    check(/--freq 50$/.test(await b.json('comtraderViewer.commandText()')), 'and the command offered carries it: ' + await b.json('comtraderViewer.commandText()'));
    await shot('pl4');
    one.srv.kill();

    // ---- a project, served
    const dir = path.join(tmp, 'project');
    fs.mkdirSync(dir);
    execFileSync(ct, ['init'], { cwd: dir });
    execFileSync(ct, ['open', sel + '.cfg', '--as', 'sel'], { cwd: dir });
    const two = await serve([], dir);
    procs.push(two.srv);
    await b.go(two.url + '&fault=1');
    check((await b.ready(30000)) === '1' && (await S('Array.from(S.records.keys()).join()')) === 'sel', 'comtrader view in a project');
    let view = await S('S.view');
    check(view[0] > 0.02 && view[0] < 0.09 && view[1] > 0.19 && view[1] < 0.3, 'a link that asks for the fault shows it: ' + view.map((v) => v.toFixed(3)).join(' to ') + ' s');
    const g = await S('({x0: S.geom.x0, x1: S.geom.x1, panels: S.panels.map(p => [p.y, p.h])})');
    const box = await b.json('(() => { const r = document.getElementById("plot").getBoundingClientRect(); return [r.left, r.top]; })()');
    const X = (t, v) => box[0] + g.x0 + (t - v[0]) / (v[1] - v[0]) * (g.x1 - g.x0);
    const Y = box[1] + g.panels[1][0] + g.panels[1][1] / 2;

    // the table of values, before any cursor and with the pointer away: as wide as it will be with them
    const sideWide = () => b.json('document.getElementById("left").getBoundingClientRect().width');
    await b.eval('document.getElementById("c-table").click()');
    const bare = await sideWide();
    {
      const r = await b.json('(() => { const r = document.getElementById("plot").getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()');
      await b.move(r[0], r[1]);
      await until('document.querySelector("#readout tbody tr td:nth-child(3)").textContent !== ""');
    }
    const pointed = await sideWide();
    await b.move(4, 4);     // (away again: what follows starts with the pointer off the plot)
    await until('document.getElementById("tip").hidden');
    await b.eval('document.getElementById("c-table").click()');
    await until('Math.abs(comtraderViewer.S.geom.x1 - ' + g.x1 + ') < 0.5');   // (the plot, as wide as it was)
    // the pointer: a tooltip with every trace; a click: cursor A, on a sample
    await b.move(X(0.12, view), Y);
    check(await until('!document.getElementById("tip").hidden'), 'the pointer over the plot shows the values');
    const tip = await b.json('document.getElementById("tip").innerText');
    check(/0\.1200 s/.test(tip) && /VAY/.test(tip) && /ICW/.test(tip) && /TRIP/.test(tip), 'of every trace, and the digitals that are 1: ' + tip.replace(/\s+/g, ' ').slice(0, 90));
    await b.click(X(0.15251, view), Y);
    check(Math.abs((await S('S.A')) - 0.1525) < 1e-9, 'a click sets cursor A on the nearest sample: ' + await S('S.A'));
    await b.send('input.performActions', { context: b.ctx, actions: [
      { type: 'key', id: 'kbd', actions: [{ type: 'keyDown', value: '' }, { type: 'pause' }, { type: 'pause' }, { type: 'pause' }, { type: 'keyUp', value: '' }] },
      { type: 'pointer', id: 'mouse', parameters: { pointerType: 'mouse' }, actions: [{ type: 'pointerMove', x: Math.round(X(0.1865, view)), y: Math.round(Y) }, { type: 'pointerDown', button: 0 }, { type: 'pointerUp', button: 0 }, { type: 'pause' }] },
    ] });
    check(Math.abs((await S('S.B')) - 0.1865) < 1e-9, 'a click with shift sets cursor B: ' + await S('S.B'));
    // each cursor in its colour: its flag on the plot, its letter in the bar
    const flags = await b.json(`(() => {
      comtraderViewer.drawNow();
      const S = comtraderViewer.S, c = document.getElementById('plot'), g = c.getContext('2d'), k = c.width / c.getBoundingClientRect().width;
      const at = (t) => Array.from(g.getImageData(Math.round((S.geom.x0 + (t - S.view[0]) / (S.view[1] - S.view[0]) * (S.geom.x1 - S.geom.x0) - 5) * k), Math.round(6 * k), 1, 1).data.slice(0, 3));
      const cs = getComputedStyle(document.body), rgb = (n) => { const v = cs.getPropertyValue(n).trim(); return [1, 3, 5].map((i) => parseInt(v.slice(i, i + 2), 16)); };
      const bar = (cl) => { const e = document.querySelector('#cursors .' + cl); return e ? e.textContent + ' ' + getComputedStyle(e).color : ''; };
      return { a: at(S.A), b: at(S.B), ca: rgb('--cursor-a'), cb: rgb('--cursor-b'), barA: bar('ca'), barB: bar('cb') };
    })()`);
    const near = (p, q) => p.every((v, i) => Math.abs(v - q[i]) <= 2);
    check(near(flags.a, flags.ca) && near(flags.b, flags.cb) && !near(flags.ca, flags.cb), "each cursor's flag is of its colour: " + JSON.stringify([flags.a, flags.b]));
    check(/^A rgb/.test(flags.barA) && /^B rgb/.test(flags.barB) && flags.barA.slice(2) !== flags.barB.slice(2), 'and its letter in the bar: ' + flags.barA + ', ' + flags.barB);
    check((await text('cursors')).replace(/\s+/g, ' ') === 'A 0.1525 s B 0.1865 s Δ 34.00 ms', 'the bar says both and how far apart: ' + await text('cursors'));
    check(/B − A 34 ms \(1\.7 cycles\)/.test((await text('times')).replace(/34\.00/, '34').replace(/1\.70/, '1.7')), 'the time between them: ' + await text('times'));

    // the table: the values at A, and the phasors of the cycle to A, as the native command gives them
    check(await until('document.querySelector("#readout tbody tr td:nth-child(7)").textContent !== ""'), 'the phasors of the cycle to A come');
    // with the table of values the column is as wide as the table: the channels use the room, in two columns
    const lists = () => b.json(`(() => {
      const at = Array.from(document.querySelector('#side .chans').querySelectorAll('.chan')).map((e) => Math.round(e.getBoundingClientRect().left));
      return { columns: new Set(at).size, wide: document.getElementById('side').clientWidth, rows: at.length };
    })()`);
    const narrow = await lists();
    const reads = async () => { await b.eval('comtraderViewer.drawNow()'); return S('S.geom.read'); };
    const beside = await reads();
    await b.eval('document.getElementById("c-table").click()');
    const wide = await lists();
    const filled = await sideWide();
    check(Math.abs(bare - pointed) < 0.5 && Math.abs(bare - filled) < 0.5, 'the column at the left is as wide with the table empty, under the pointer and with both cursors: ' + JSON.stringify([bare, pointed, filled]));
    const withTable = await reads();
    await b.eval('document.getElementById("c-table").click()');
    // (the table shut: each trace's value is written beside the cursors; open, the table says them)
    const traces = await S('S.panels.filter((p) => p.kind === "analog").reduce((n, p) => n + p.traces.length, 0)');
    check(beside === 2 * traces && withTable === 0 && (await reads()) === beside, 'the values beside the cursors, one a trace and cursor, while the table is shut: ' + JSON.stringify({ beside, withTable, traces }));
    check(narrow.columns === 1 && wide.wide > narrow.wide + 150 && wide.columns === 2 && (await lists()).columns === 1,
      'the channels, in one column; in two beside the table of values; in one again: ' + JSON.stringify([narrow, wide]));
    const rows = await b.json('Array.from(document.querySelectorAll("#readout table:not(#between) tbody tr")).map(r => Array.from(r.cells).map(c => c.textContent.trim()))');
    const cmd = await b.json('comtraderViewer.commandText()');
    // under it, the stretch from A to B: the least, the most, the mean and the RMS of each signal there
    check(await until('!document.getElementById("between").hidden && document.querySelector("#between tbody td:nth-child(6)").textContent !== ""'), 'with both cursors, the table of the stretch between them comes');
    const span = await b.json('({ said: document.getElementById("span-said").textContent, cmd: comtraderViewer.spanCommand(), rows: Array.from(document.querySelectorAll("#between tbody tr")).map(r => Array.from(r.cells).map(c => c.textContent.trim().replace(/\\s/g, ""))) })');
    // (in the terminal the channels are selected first: the page read them in its own memory)
    execFileSync(ct, ['select', 'sel', '-a', 'all'], { cwd: dir });
    const native = JSON.parse(execFileSync(ct, cmd.split(' ').slice(1).concat(['--json']), { cwd: dir, encoding: 'utf8' }));
    {
      const told = JSON.parse(execFileSync(ct, span.cmd.split(' ').slice(1).concat(['--json']), { cwd: dir, encoding: 'utf8' }));
      let same = span.rows.length > 0 && /^comtrader stats sel\.\S+ --window 0\.1525,0\.1865 --metric min,max,mean,rms$/.test(span.cmd), worst = '';
      for (const r of span.rows) {
        const m = told['sel.' + r[0]];
        ['min', 'max', 'mean', 'rms'].forEach((k, i) => {
          const v = parseFloat(r[2 + i].replace('−', '-'));
          if (!m || !(Math.abs(v - m[k]) <= 6e-4 * Math.max(Math.abs(m[k]), Math.abs(m.rms)))) { same = false; worst = r[0] + ' ' + k + ': ' + r[2 + i] + ', the terminal ' + (m && m[k]); }
        });
      }
      check(same && /^From A to B: 34(\.00)? ms$/.test(span.said), 'its figures are those of `comtrader stats --window A,B`, the command it gives: ' + span.said + ', ' + span.rows.length + ' signals' + (worst ? '; ' + worst : '') + '; ' + JSON.stringify(span.rows[0]));
    }
    await wait(1500);   // the page takes the project's change in
    // an analysis kept in the terminal (analyze --save) comes to the open page, with its text; of the same channels, the last
    execFileSync(ct, ['analyze', 'sel', '--save'], { cwd: dir });
    execFileSync(ct, ['analyze', 'sel', '--k0', '0.8,-5', '--save'], { cwd: dir });
    check(await until('/analyze \\(f2\\)/.test(document.getElementById("side").textContent)'), 'an analysis saved in the terminal shows in the open page');
    const texts = await b.json('Array.from(document.querySelectorAll("#side details pre")).map((p) => p.textContent)');
    const printed = execFileSync(ct, ['analyze', 'sel', '--k0', '0.8,-5'], { cwd: dir, encoding: 'utf8' });
    // (when it differs, the first line that does, here and in the terminal)
    const differs = (a, b) => {
      const x = a.trim().split('\n'), y = b.trim().split('\n');
      for (let i = 0; i < Math.max(x.length, y.length); i++) if (x[i] !== y[i]) return ': line ' + (i + 1) + '\n      page:     ' + x[i] + '\n      terminal: ' + y[i];
      return '';
    };
    check(texts.length === 1 && texts[0].trim() === printed.trim(),
          'with the text the terminal prints: ' + texts.length + (texts.length === 1 ? differs(texts[0], printed) : ''));
    let same = true;
    for (const r of rows.slice(0, 6)) {
      const ph = native['sel.' + r[0]];
      const ref = native['sel.VAY'];
      const ang = ((ph.angle_deg - ref.angle_deg + 540) % 360) - 180;
      if (Math.abs(Number(r[6]) - ph.rms) > 6e-4 * ph.rms || Math.abs(parseFloat(r[7]) - ang) > 0.06) same = false;
    }
    check(same, 'they are those of `' + cmd + '` run in the terminal (IAW ' + rows[3][6] + ' A at ' + rows[3][7] + ')');
    await shot('cursors');

    // a cursor is moved by its flag: it goes to the sample under the pointer, and the other and the window stay
    {
      const flagY = box[1] + 11, step = await S('1 / S.panels.find((p) => p.kind === "analog").traces[0].col.rate');
      await b.drag(X(0.1865, view), flagY, X(0.17, view), flagY);
      await wait(200);
      const moved = { A: await S('S.A'), B: await S('S.B'), view: await S('S.view') };
      const perPx = (view[1] - view[0]) / (g.x1 - g.x0);
      const onSample = Math.abs(moved.B / step - Math.round(moved.B / step)) < 1e-6;
      check(Math.abs(moved.B - 0.17) <= perPx + step && onSample && Math.abs(moved.A - 0.1525) < 1e-9 && moved.view[0] === view[0] && moved.view[1] === view[1],
        'a drag by its flag moves cursor B, to a sample; A and the window stay: ' + JSON.stringify(moved));
      check(await until('/^From A to B: 17\\.[0-9] ms$|^From A to B: 1[78]\\.[0-9]+ ms$/.test(document.getElementById("span-said").textContent) && document.querySelector("#between tbody td:nth-child(6)").textContent !== ""'),
        'and the table of the stretch follows it: ' + await text('span-said'));
      // (a drag anywhere else in that strip is the window's, as before: here, back and forth)
      await b.drag(X(0.1865, view), flagY, X(0.1765, view), flagY);
      await wait(200);
      const slid = await S('S.view');
      check(Math.abs(slid[0] - view[0] - 0.01) < 0.002 && Math.abs((await S('S.B')) - moved.B) < 1e-9, 'a drag beside the flags moves the window and no cursor');
      await b.eval('comtraderViewer.setView(' + view[0] + ', ' + view[1] + ')');
      await wait(200);
    }
    // the wheel zooms about the pointer, a drag moves the window, the keys move the cursor
    await b.wheel(X(0.1525, view), Y, -600);
    await wait(200);
    const v2 = await S('S.view');
    const kept = (0.1525 - v2[0]) / (v2[1] - v2[0]) - (0.1525 - view[0]) / (view[1] - view[0]);
    check(v2[1] - v2[0] < 0.5 * (view[1] - view[0]) && Math.abs(kept) < 0.01, 'the wheel zooms about the pointer');
    await b.drag(X(0.16, v2), Y, X(0.15, v2), Y);
    await wait(200);
    const v3 = await S('S.view');
    check(Math.abs(v3[0] - v2[0] - 0.01) < 0.002 && Math.abs((await S('S.A')) - 0.1525) < 1e-9, 'a drag moves the window and no cursor');
    await b.keys(['', '']);
    check(Math.abs((await S('S.A')) - 0.1535) < 1e-9, 'the right arrow, twice: cursor A two samples on');
    await b.keys(['f']);
    await wait(100);
    const v4 = await S('[S.view, S.extent]');
    check(v4[0][0] === v4[1][0] && v4[0][1] === v4[1][1], 'f: the whole record');

    // the height: a box (shift and a drag up or down too) is the time of all and the scale of its panel
    const lims = () => S('S.panels.filter(p => p.kind === "analog").map(p => [p.lo, p.hi])');
    const full = await lims(), P = g.panels[1], yv = (v, l) => box[1] + P[0] + P[1] * (1 - (v - l[0]) / (l[1] - l[0]));
    const want = [full[1][1] * 0.25, full[1][1] * 0.75];
    await b.shiftDrag(X(0.12, v4[1]), yv(want[1], full[1]), X(0.18, v4[1]), yv(want[0], full[1]));
    await wait(200);
    const l1 = await lims(), v5 = await S('S.view'), px = (full[1][1] - full[1][0]) / P[1] * 1.5;
    check(Math.abs(v5[0] - 0.12) < 0.002 && Math.abs(v5[1] - 0.18) < 0.002 && Math.abs(l1[1][0] - want[0]) < px && Math.abs(l1[1][1] - want[1]) < px && l1[0].join() === full[0].join(),
          'a box: its time for all, its height for its panel only: ' + l1[1].map(Math.round));
    await shot('box');
    const ax = box[0] + 30;
    await b.wheel(ax, yv((want[0] + want[1]) / 2, want), 400);
    await wait(200);
    const l2 = await lims(), v6 = await S('S.view');
    check(l2[1][1] - l2[1][0] > 1.5 * (l1[1][1] - l1[1][0]) && v6.join() === v5.join(), 'the wheel on an axis: that scale, and no time');
    await b.drag(ax, box[1] + P[0] + P[1] / 2, ax, box[1] + P[0] + P[1] / 2 + 40);
    await wait(200);
    const l3 = await lims();
    check(Math.abs((l3[1][0] - l2[1][0]) - 40 / P[1] * (l2[1][1] - l2[1][0])) < px && (await S('S.A')) !== null, 'a drag on an axis moves it');
    const at2 = { type: 'pointerMove', x: Math.round(ax), y: Math.round(box[1] + P[0] + P[1] / 2) }, dn = { type: 'pointerDown', button: 0 }, upp = { type: 'pointerUp', button: 0 };
    await b.pointer([at2, dn, upp, dn, upp]);
    await wait(200);
    check((await lims()).join() === full.join() && (await S('S.view')).join() === v5.join(), 'a double click on the axis: its own scale again');
    await b.shiftDrag(X(0.12, v4[1]), box[1] + P[0] + P[1] / 2, X(0.18, v4[1]), box[1] + P[0] + P[1] / 2 + 5);
    await wait(200);
    check((await S('S.held.size')) === 0, 'a drag that goes only along: time alone');
    await b.keys(['f']);
    await wait(100);
    await shot('zoom');

    // a channel taken off and put on in the side
    await b.click(...(await center('Array.from(document.querySelectorAll("#side label.chan")).find(l => l.textContent.indexOf("IAX") === 0).querySelector("input")')));
    check((await S('S.panels.filter(p => p.kind === "analog").length')) === 3, 'another channel asked for in the side: a panel more');

    // ---- the project changes in the terminal: the page follows, and writes nothing
    execFileSync(ct, ['open', path.join(examples, '2-two-records/sel421_ab_1705.cfg'), '--as', 'other'], { cwd: dir });
    check(await until('comtraderViewer.S.records.has("other")', 10000), 'a record opened in the terminal shows in the page');
    check((await S('Array.from(S.records.get("sel").shownA).indexOf("IAX") >= 0')), 'and what was chosen stays chosen');
    check(!fs.existsSync(path.join(dir, '.comtrader/signals/other/IAW.f32')), 'the page read it without writing in the project');

    // ---- tabs made here: one starts with what is shown, is named on itself,
    // keeps what is chosen on it (here, one record only), and closes
    const tabsNow = () => b.json('Array.from(document.querySelectorAll("#tabs [role=tab]")).map(x => x.textContent + (x.getAttribute("aria-selected") === "true" ? "*" : "")).join(" | ")');
    const recsShown = () => S('Array.from(new Set(S.panels.map(p => p.rec.name))).join()');
    check((await tabsNow()) === 'All*' && (await recsShown()) === 'other,sel', 'a record that names no pages: one tab, All, and a + to make more: ' + await tabsNow() + ' / ' + await recsShown());
    const before = await S('Array.from(S.records.get("sel").shownA).sort().join()');
    const files = (d) => fs.readdirSync(d, { withFileTypes: true }).flatMap((e) => (e.isDirectory() ? files(path.join(d, e.name)) : [path.join(d, e.name) + ' ' + fs.statSync(path.join(d, e.name)).mtimeMs]));
    const project = files(dir).sort().join('\n');
    await b.click(...(await center('document.querySelector("#tabs .tabnew")')));
    check(await until('document.activeElement && document.activeElement.classList.contains("tabname")'), 'the + makes a tab and asks its name on it');
    await b.keys(Array.from('other only').concat(['\uE007']));
    check((await tabsNow()) === 'All | other only*', 'Enter names it: ' + await tabsNow());
    check((await S('Array.from(S.records.get("sel").shownA).sort().join()')) === before, 'it starts with what was shown');
    await b.json('(S => { const r = S.records.get("sel"); r.shownA.clear(); r.shownD.clear(); r.shownP.clear(); return 1; })(comtraderViewer.S)');
    await b.json('(comtraderViewer.tabTo(""), 1)');
    check((await recsShown()) === 'other,sel' && (await S('Array.from(S.records.get("sel").shownA).sort().join()')) === before, 'All shows again what it showed: ' + await recsShown());
    await b.click(...(await center('Array.from(document.querySelectorAll("#tabs [role=tab]")).find(x => x.textContent === "other only")')));
    check((await recsShown()) === 'other' && (await tabsNow()) === 'All | other only*', 'and the tab keeps its one record');
    await b.pointer([{ type: 'pointerMove', x: 0, y: 0 }]);
    const [nx, ny] = await center('Array.from(document.querySelectorAll("#tabs [role=tab]")).find(x => x.textContent === "other only")');
    await b.pointer([{ type: 'pointerMove', x: Math.round(nx), y: Math.round(ny) }, { type: 'pointerDown', button: 0 }, { type: 'pointerUp', button: 0 }, { type: 'pointerDown', button: 0 }, { type: 'pointerUp', button: 0 }]);
    check(await until('document.activeElement && document.activeElement.classList.contains("tabname")'), 'a double click on it asks its name again');
    await b.keys(['\uE00C']);
    check((await tabsNow()) === 'All | other only*', 'Escape leaves it as it was');
    await b.click(...(await center('document.querySelector("#tabs .tabx")')));
    check((await tabsNow()) === 'All*' && (await recsShown()) === 'other,sel', 'its × closes it, and All is shown: ' + await tabsNow() + ' / ' + await recsShown());
    check(files(dir).sort().join('\n') === project, 'nothing of it is written in the project');
    execFileSync(ct, ['rm', 'sel'], { cwd: dir });
    check(await until('!comtraderViewer.S.records.has("sel")', 10000), 'a record removed in the terminal leaves the page');
    await b.eval('comtraderViewer.theme("dark")');
    await shot('dark');
    two.srv.kill();
    check(await until('/has stopped/.test(document.getElementById("status").textContent)', 10000), 'the command ended: the page says so and keeps what it shows');

    // ---- a run of CTP whose case says its pages: a tab each, after one with all of it
    const stores = plainArgs[3] ? path.join(path.dirname(writer), 'test_store_writer') : '';
    if (stores && fs.existsSync(stores)) {
      const pd = path.join(tmp, 'pages');
      fs.mkdirSync(pd);
      execFileSync(stores, [pd]);
      execFileSync(ct, ['init'], { cwd: pd });
      execFileSync(ct, ['open', 'run.store', '--as', 'run'], { cwd: pd });
      const run = await serve([], pd);
      procs.push(run.srv);
      await b.go(run.url + '&tab=Control');
      await b.ready(30000);
      const tabs = () => b.json('Array.from(document.querySelectorAll("#tabs [role=tab]")).map(x => x.textContent + (x.getAttribute("aria-selected") === "true" ? "*" : "")).join(" ")');
      const shown = () => S('S.panels.map(p => p.kind === "analog" ? p.name + "=" + p.traces.map(t => t.ch).join() : p.rows.join()).join(" | ")');
      const tab = (n) => b.json('(Array.from(document.querySelectorAll("#tabs [role=tab]")).find(x => x.textContent === "' + n + '").click(), 1)');
      check((await tabs()) === 'All Fault Control*' && (await shown()) === 'ctl.p=ctl.p', 'the pages of a case are tabs, and a link opens one (tab=Control): ' + await tabs());
      await b.json('(comtraderViewer.setView(0.08, 0.16), 1)');
      await tab('Fault');
      check((await shown()) === 'L1.i=L1.a.i,L1.b.i,L1.c.i | P.b.v=P.b.v | BRK.b.closed', 'a page shows what it names, in its order: ' + await shown());
      check((await S('S.view.join()')) === '0.08,0.16', 'the time stays from one tab to another');
      await b.json('(S => { S.records.get("run").shownA.delete("P.b.v"); return 1; })(comtraderViewer.S)');
      await tab('All');
      check((await S('Array.from(S.records.get("run").shownA).sort().join()')) === 'L1.a.i,L1.b.i,L1.c.i,P.a.v,P.b.v,P.c.v,ctl.p', 'the first tab shows all that the run recorded');
      await tab('Fault');
      check((await S('S.records.get("run").shownA.has("P.b.v")')) === false, 'and a tab keeps what was chosen on it');
      // the case is run again, with a page less
      const meta = path.join(pd, 'run.store/meta.json');
      fs.writeFileSync(meta, fs.readFileSync(meta, 'utf8').replace('"Fault"', '"Line"'));
      execFileSync(ct, ['open', 'run.store', '--as', 'run'], { cwd: pd });
      check(await until('/^All.*Line/.test(document.getElementById("tabs").textContent)') && (await tabs()) === 'All* Line Control', 'run again with other pages, the tabs follow: ' + await tabs());
      run.srv.kill();

      // ---- a run solved at two steps: one record with two clocks, each signal at its rate
      const cd = path.join(tmp, 'clocks');
      fs.mkdirSync(cd);
      execFileSync(stores, [cd]);
      execFileSync(ct, ['init'], { cwd: cd });
      execFileSync(ct, ['open', 'multi.store', '--as', 'm'], { cwd: cd });
      const multi = await serve([], cd);
      procs.push(multi.srv);
      await b.go(multi.url);
      await b.ready(30000);
      const said = await b.json('document.querySelector("#side .facts").textContent');
      check(/sampled at 10000 Hz \(net\) and 100000 Hz \(fast\)/.test(said), 'a record of two clocks: the page says the rate of each: ' + said.slice(0, 70));
      check(/fault BG/.test(said), 'and its fault is found, in the signals of the net: ' + (/fault[^,]*/.exec(said) || [''])[0]);
      await b.json('(comtraderViewer.showSignal("INV.i"), 1)');
      const cols = await S('S.panels.filter(p => p.kind === "analog").map(p => p.traces.map(t => t.ch + "@" + t.col.rate + "x" + t.col.size).join()).join(" | ")');
      check(/P\.a\.v@10000x2001/.test(cols) && /INV\.a\.i@100000x20001,INV\.b\.i@100000x20001,INV\.c\.i@100000x20001/.test(cols), 'each trace has the samples of its clock: ' + cols);
      check(await S('S.records.get("m").t0 === 0 && Math.abs(S.records.get("m").t1 - 0.2) < 1e-9'), 'on one time, 0 to 0.2 s');
      await shot('clocks');

      // ---- the axes arranged here: the axes each signal is drawn on, and new ones; saved as a figure's spec
      const axes = () => S('S.panels.filter(p => p.kind === "analog").map(p => p.traces.map(t => t.ch).join()).join(" | ")');
      // "Axes", in the side: the channels as a table, a column of boxes for each axis and one for a new axis
      const row = (ch) => b.json('(() => { const c = Array.from(document.querySelectorAll("#side .chan .cells[data-ch]")).find(x => x.dataset.ch === "' + ch + '"); return c ? Array.from(c.querySelectorAll("input")).map(i => i.checked ? "x" : ".").join("") : "none"; })()');
      const tick = (ch, k) => b.json('(() => { const c = Array.from(document.querySelectorAll("#side .chan .cells[data-ch]")).find(x => x.dataset.ch === "' + ch + '"); c.querySelectorAll("input")[' + k + '].click(); return 1; })()');
      check((await row('INV.a.i')) === 'none' && await b.json('document.querySelectorAll("#side label.chan input[type=checkbox]").length > 0'), 'the side as it was, a box a channel, until the axes are asked for');
      await b.json('(document.querySelector("#side h3 .axes").click(), 1)');
      const headsNow = await b.json('Array.from(document.querySelectorAll("#side .heads .cells span")).map(x => x.textContent).join(" ")');
      check(headsNow === '1 2 3 +' && (await row('INV.a.i')) === '..x.' && (await row('P.b.v')) === 'x...' && (await row('ctl.p')) === '....',
        'Axes: a column for each axis and one for a new axis, a box where each signal is drawn: ' + headsNow + ', INV.a.i ' + await row('INV.a.i'));
      check((await b.json('(comtraderViewer.drawNow(), Array.from(document.querySelectorAll("#plotwrap .axnum")).map(x => x.textContent).join(" "))')) === '1 2 3', 'and each axis of the plot says its number');
      await tick('INV.a.i', 1);
      check((await axes()) === 'P.a.v,P.b.v,P.c.v | L1.a.i,L1.b.i,L1.c.i,INV.a.i | INV.a.i,INV.b.i,INV.c.i' && (await row('INV.a.i')) === '.xx.',
        'a box put on: the signal on that axis too, a signal may be on several: ' + await axes());
      const tabsNow = await b.json('Array.from(document.querySelectorAll("#tabs [role=tab]")).map(x => x.textContent + (x.getAttribute("aria-selected") === "true" ? "*" : "")).join(" ")');
      check(tabsNow === 'All Tab 1*', 'what is arranged is on a tab of its own: ' + tabsNow);
      check(await S('S.panels.find(p => p.kind === "analog" && p.traces.length === 4).traces[3].slot === 1'), 'the signal keeps its colour, the phase a\'s');
      // a figure with a signal on two axes is one `plot --spec` draws
      fs.writeFileSync(path.join(cd, 'two.json'), JSON.stringify(await b.json('comtraderViewer.layoutSpec()')));
      const two = JSON.parse(execFileSync(ct, ['plot', '--spec', 'two.json', '-o', 'two.svg', '--json'], { cwd: cd }));
      check(two.ok && two.axes === 4, 'and comtrader plot --spec draws it so: ' + two.axes + ' axes');
      await tick('INV.a.i', 2);
      check((await axes()) === 'P.a.v,P.b.v,P.c.v | L1.a.i,L1.b.i,L1.c.i,INV.a.i | INV.b.i,INV.c.i' && (await row('INV.a.i')) === '.x..', 'a box put off: off that axis, and on the other still: ' + await axes());
      // the last column: a new axis, the last
      await tick('P.b.v', 3);
      check((await axes()) === 'P.a.v,P.b.v,P.c.v | L1.a.i,L1.b.i,L1.c.i,INV.a.i | INV.b.i,INV.c.i | P.b.v' && (await row('P.b.v')) === 'x..x.', 'the last column, a new axis: ' + await axes());
      await tick('P.b.v', 0);
      check((await axes()) === 'P.a.v,P.c.v | L1.a.i,L1.b.i,L1.c.i,INV.a.i | INV.b.i,INV.c.i | P.b.v' && (await row('P.b.v')) === '...x.' && (await row('P.a.v')) === 'x....', 'and off the first: P.b.v ' + await row('P.b.v'));
      // a channel not shown is shown by a box of its row, and hidden by its last one
      await tick('ctl.p', 0);
      check((await axes()) === 'P.a.v,P.c.v,ctl.p | L1.a.i,L1.b.i,L1.c.i,INV.a.i | INV.b.i,INV.c.i | P.b.v' && (await row('ctl.p')) === 'x....', 'a channel not shown, put on an axis by its box: ' + await axes());
      await tick('ctl.p', 0);
      check((await axes()) === 'P.a.v,P.c.v | L1.a.i,L1.b.i,L1.c.i,INV.a.i | INV.b.i,INV.c.i | P.b.v' && (await row('ctl.p')) === '.....' && await S('!S.records.get("m").shownA.has("ctl.p")'), 'and off its last axis, hidden: ' + await row('ctl.p'));
      await tick('ctl.p', 4);
      check(/\| ctl\.p$/.test(await axes()) && (await row('ctl.p')) === '....x.', 'a channel on an axis of its own: ' + await axes());
      // the layout, as a figure's spec
      const spec = await b.json('comtraderViewer.layoutSpec()');
      const an = spec.axes.filter((a) => a.type === 'analog'), dg = spec.axes.filter((a) => a.type === 'digital');
      check(spec.title === 'Tab 1' && an.length === 5 && dg.length === 1 && dg[0].signals[0].ref === 'm.BRK.b.closed', 'the layout as a figure\'s spec: ' + an.length + ' axes of waveforms and the digitals');
      check(JSON.stringify(an[0]) === JSON.stringify({ type: 'analog', ylabel: 'kV', scale: 0.001, height: 1, signals: [{ ref: 'm.P.a.v', label: 'P.a.v', color: '#c0392b' }, { ref: 'm.P.c.v', label: 'P.c.v', color: '#239b56' }] }),
        'an axis of it: the signals by record and channel, their colours, the unit as the page shows it: ' + JSON.stringify(an[0]).slice(0, 90));
      fs.writeFileSync(path.join(cd, 'mine.json'), JSON.stringify(spec));
      // `comtrader plot --spec` draws it
      const drawn = JSON.parse(execFileSync(ct, ['plot', '--spec', 'mine.json', '-o', 'mine.svg', '--json'], { cwd: cd }));
      check(drawn.ok && drawn.axes === 6 && fs.statSync(path.join(cd, 'mine.svg')).size > 1000, 'comtrader plot --spec draws the layout saved: ' + drawn.axes + ' axes');
      // and the page lays itself out as it again
      await b.json('(comtraderViewer.tabTo(""), 1)');
      check((await axes()) === 'P.a.v,P.b.v,P.c.v | L1.a.i,L1.b.i,L1.c.i | INV.a.i,INV.b.i,INV.c.i', 'the first tab lays itself out, as before: ' + await axes());
      await b.json('(comtraderViewer.setLayout(' + JSON.stringify(spec) + ', ""), 1)');
      check((await axes()) === 'P.a.v,P.c.v | L1.a.i,L1.b.i,L1.c.i,INV.a.i | INV.b.i,INV.c.i | P.b.v | ctl.p', 'the spec given back lays the page out as it was arranged: ' + await axes());
      await shot('axes');
      multi.srv.kill();
    }

    // ---- a live run: followed as it goes, frozen, measured, saved, followed again
    if (writer && fs.existsSync(writer)) {
      await b.eval('comtraderViewer.theme("light")');
      const ring = '/dev/shm/openhil.ct-test-' + process.pid;
      const live = await serve(['--live', ring], tmp);
      procs.push(live.srv);
      await b.go(live.url);
      check((await b.ready(30000)) === '1' && /waiting for/.test(await text('live')), 'comtrader view --live before the run starts: ' + await text('live'));
      // 4 kHz for 7 s, a fault on phase a at 2 s cleared at 2.1 s; the ring says 50 Hz
      const run = spawn(writer, [ring, '4000', '7', '2.0', '50'], { stdio: 'inherit' });
      procs.push(run);
      check(await until('comtraderViewer.S.live.info && comtraderViewer.S.live.size > 2000', 10000), 'the run starts: the page follows it');
      const L = (expr) => b.json('(() => { const S = comtraderViewer.S, L = S.live; return ' + expr + '; })()');
      const now = await L('({name: L.rec.name, rate: 1 / L.dt, t1: L.rec.t1, view: S.view, panels: S.panels.map(p => p.title + ":" + p.traces.map(t => t.ch + "/" + t.slot).join(","))})');
      check(now.name === 'bench' && Math.abs(now.rate - 4000) < 1e-6, 'it is the run the ring describes: ' + now.name + ', ' + now.rate + ' frames a second');
      check(now.panels.join(' | ') === 'V:BUS1.a.v/1,BUS1.b.v/2,BUS1.c.v/3 | A:L1.a.i/1,L1.b.i/2,L1.c.i/3', 'its voltages and its currents: ' + now.panels.join(' | '));
      // the run's groups, as the ring says them: its three-phase sets, and a layout that names a group
      check(await L('L.rec.sets.map(s => s.kind + ":" + s.ch.join(",")).join(" | ") === "v:BUS1.a.v,BUS1.b.v,BUS1.c.v | i:L1.a.i,L1.b.i,L1.c.i"'), 'its three-phase sets are the groups the ring says');
      await b.eval('comtraderViewer.setLayout({axes: [{type: "analog", title: "currents", signals: [{ref: "L1.i", label: "I"}]}, {type: "analog", title: "voltages", ylabel: "kV", scale: 0.001, ylim: [-200000, 200000], signals: [{ref: "BUS1.v"}]}]})');
      const laid = await L('S.panels.map(p => p.name + ":" + p.traces.map(t => t.ch + "/" + t.slot + "/" + t.name).join(","))');
      check(laid.join(' | ') === 'currents:L1.a.i/1/I A,L1.b.i/2/I B,L1.c.i/3/I C | voltages:BUS1.a.v/1/A,BUS1.b.v/2/B,BUS1.c.v/3/C', 'a layout naming the groups L1.i and BUS1.v: ' + laid.join(' | '));
      check(JSON.stringify(await L('S.panels[1].ylim')) === '[-200,200]', 'its limits in volts, drawn in kV as the axis scales them: ' + JSON.stringify(await L('S.panels[1].ylim')));
      await b.eval('comtraderViewer.setLayout(null)');
      check(Math.abs(now.view[1] - now.t1) < 0.05 && Math.abs(now.view[1] - now.view[0] - 0.2) < 1e-9, 'the window ends now: ' + now.view.map((v) => v.toFixed(3)).join(' to ') + ' s');
      await wait(300);
      const later = await L('({t1: L.rec.t1, view: S.view})');
      check(later.t1 > now.t1 + 0.2 && later.view[1] > now.view[1] + 0.2, 'and moves with the run');
      check(/^live/.test(await text('live')), 'the page says so: ' + await text('live'));
      // as a scope: each sweep is held on the trigger, so the picture and the axis stand still
      const sweepOf = () => L('(() => { const c = L.rec.cols.get("BUS1.a.v"), k = (L.tref - c.start) * c.rate, i = Math.floor(k); return { sweep: L.sweep, by: L.trigBy, tref: L.tref, view: S.view, t1: L.rec.t1, at: c.data[i] + (k - i) * (c.data[i + 1] - c.data[i]), rising: c.data[i + 1] > c.data[i], auto: document.getElementById("s-trig").options[0].textContent, choices: document.getElementById("s-trig").options.length }; })()');
      const sw1 = await sweepOf();
      check(sw1.sweep === 'trig' && sw1.by === 'BUS1.a.v' && sw1.choices === 8, 'the sweep is triggered, by the first voltage: ' + sw1.auto);
      check(Math.abs(sw1.at) < 0.01 * 187794 && sw1.rising, 'the trigger is where that voltage rises through zero: ' + sw1.at.toFixed(1) + ' V there');
      check(Math.abs(sw1.view[0] - (sw1.tref - 0.1)) < 1e-9 && Math.abs(sw1.view[1] - (sw1.tref + 0.1)) < 1e-9 && sw1.view[1] <= sw1.t1 + 1e-9, 'in the middle of the window, which is whole');
      const turns = (sw1.tref - 0.015) / 0.02;
      check(Math.abs(turns - Math.round(turns)) < 1e-3, 'at the same point of the wave in every sweep: ' + turns.toFixed(5) + ' cycles from the first');
      await wait(250);
      const sw2 = await sweepOf();
      const gone = (sw2.tref - sw1.tref) / 0.02;
      check(gone >= 5 && Math.abs(gone - Math.round(gone)) < 1e-3, 'a later sweep is a whole number of cycles on: ' + gone.toFixed(5));
      // a long window rolls; so does Roll; and another channel can hold the picture
      await b.eval('comtraderViewer.liveWindow(2)');
      await wait(150);
      const roll = await L('({sweep: L.sweep, tref: L.tref, t1: L.rec.t1, view: S.view, auto: document.getElementById("s-trig").options[0].textContent})');
      check(roll.sweep === 'roll' && Math.abs(roll.view[1] - roll.t1) < 0.03 && Math.abs(roll.view[1] - roll.view[0] - 2) < 1e-9, 'a 2 s window rolls, ending now: ' + roll.auto);
      await b.eval('comtraderViewer.liveWindow(0.2); comtraderViewer.liveTrigBy("roll")');
      await wait(150);
      check((await L('L.sweep')) === 'roll', 'Roll chosen: no trigger');
      await b.eval('comtraderViewer.liveTrigBy("L1.b.i")');
      await wait(150);
      const other = await L('({sweep: L.sweep, by: L.trigBy})');
      check(other.sweep === 'trig' && other.by === 'L1.b.i', 'another channel chosen holds the picture: ' + other.by);
      await b.eval('comtraderViewer.liveTrigBy("auto")');
      await wait(150);
      // every frame, in order: the samples the page holds are the writer's (phase b:
      // the writer's fault, which a slow machine may already be in, is on phase a)
      const held = await L('(() => { const c = L.cols[1], k = c.size - 50, t = c.start + k / c.rate; return [c.data[k], 187794 * Math.cos(2 * Math.PI * 50 * t - 2 * Math.PI / 3), L.first]; })()');
      check(held[2] === 0 && Math.abs(held[0] - held[1]) < 1e-3 * 187794 && (await L('L.size === L.next')), 'the frames it holds are the run\'s, none lost ' + JSON.stringify(await L('({first: L.first, size: L.size, next: L.next, reads: L.reads, how: L.how, held: ' + JSON.stringify(held) + '})')));
      await shot('live');

      // the RMS of a cycle, as the run goes: a panel under the voltages and one
      // under the currents, the engine's numbers, kept up with the frames
      await b.eval('comtraderViewer.setRms(true)');
      const names = () => L('S.panels.map((p) => (p.rms ? "rms " : "") + p.title).join(" | ")');
      check((await names()) === 'V | rms V | A | rms A' && (await b.json('document.getElementById("c-rms").checked')), 'RMS: a panel under the voltages and one under the currents: ' + await names());
      await wait(300);
      const rmsNow = await L('(() => { const d = L.rms.get("BUS1.b.v"); return { v: d.data[d.size - 1], size: d.size, held: L.size, cycle: d.cycle, lo: d.lo }; })()');
      check(Math.abs(rmsNow.v - 187794 / Math.SQRT2) < 1e-6 * 187794 && rmsNow.size === rmsNow.held && rmsNow.cycle === 80 && rmsNow.lo === 0,
            'the RMS of the last cycle, up to the last frame: ' + (rmsNow.v / 1e3).toFixed(2) + ' kV of ' + (187.794 / Math.SQRT2).toFixed(2) + ', from zero');
      await shot('live-rms');
      await b.eval('comtraderViewer.setRms(false)');
      check((await names()) === 'V | A' && (await L('L.rms.size')) === 0, 'and without it, the page as it was');
      await until('comtraderViewer.S.panels[1].hi > 0', 2000);      // (drawn again)

      // the phasors and the sequences, drawn as the run goes: under the voltages
      // and under the currents, magnitudes and angles, what `phasor --series`
      // measures (phases b and c: the writer's fault is on a)
      await b.eval('comtraderViewer.setMeasured("phasors", true); comtraderViewer.setMeasured("sequences", true)');
      const made = () => L('S.panels.map((p) => p.made || "wave").join(" ")');
      check((await made()) === 'wave mag ang seqmag seqang wave mag ang seqmag seqang' && (await b.json('document.getElementById("c-phasors").checked && document.getElementById("c-seq").checked')), 'Phasors and Sequences: their panels under the voltages and the currents: ' + await made());
      await b.eval('document.getElementById("c-table").click()');
      await wait(400);
      const drawn = await L('(() => { const o = { held: L.size, row: "" }; for (const p of S.panels) if (p.made) for (const t of p.traces) { o[t.ch + t.tag] = t.col.data[t.col.size - 1]; o.short = o.short || t.col.size !== L.size; } for (const r of document.querySelectorAll("#readout tbody tr")) if (/^BUS1\\.1\\.v mag/.test(r.children[0].textContent.trim())) o.row = r.children[6].textContent + " " + r.children[7].textContent; return o; })()');
      check(!drawn.short && Math.abs(drawn['BUS1.b.v mag'] - 187794 / Math.SQRT2) < 1e-6 * 187794 && Math.abs(drawn['BUS1.b.v ang'] + 120) < 1e-6 && Math.abs(drawn['BUS1.c.v ang'] - 120) < 1e-6 && drawn['BUS1.a.v ang'] === 0,
            'the phasors, up to the last frame: b ' + (drawn['BUS1.b.v mag'] / 1e3).toFixed(2) + ' kV at ' + drawn['BUS1.b.v ang'].toFixed(1) + '\u00b0 from BUS1.a.v, c at ' + drawn['BUS1.c.v ang'].toFixed(1) + '\u00b0');
      const v1 = drawn['BUS1.1.v mag'] / (187794 / Math.SQRT2);
      check((Math.abs(v1 - 1) < 1e-6 || (v1 > 0.84 && v1 < 1)) && Math.abs(drawn['BUS1.1.v ang']) < 1e-3 && /^1\d{5} 0\.0\u00b0$/.test(drawn.row),
            'the sequences: positive ' + (drawn['BUS1.1.v mag'] / 1e3).toFixed(2) + ' kV at ' + drawn['BUS1.1.v ang'].toFixed(1) + '\u00b0, negative ' + drawn['BUS1.2.v mag'].toPrecision(3) + ' V; in the table: ' + drawn.row);
      await shot('live-phasors');
      await b.eval('document.getElementById("c-table").click()');
      await b.eval('comtraderViewer.setMeasured("phasors", false); comtraderViewer.setMeasured("sequences", false)');
      check((await made()) === 'wave wave' && (await L('L.made.size')) === 0, 'and without them, the page as it was');
      await until('comtraderViewer.S.panels[1].hi > 0', 2000);      // (drawn again)

      // a calculation the page was built with (calcs/unbalance.cpp): a box by its
      // name, its output under the voltages and under the currents as the run goes
      const boxes = await b.json('Array.from(document.querySelectorAll("#calc-boxes input")).map((i) => i.value)');
      check(boxes.indexOf('unbalance') >= 0, 'the calculations the page was built with have their boxes: ' + boxes.join(', '));
      await b.eval('document.querySelector("#calc-boxes input[value=unbalance]").click()');
      check((await made()) === 'wave calc unbalance wave calc unbalance' && (await L('S.calcs.has("unbalance")')), 'unbalance: a panel under the voltages and one under the currents');
      await b.eval('document.getElementById("c-table").click()');
      await wait(400);
      const ub = await L('(() => { const p = S.panels.find((x) => x.made === "calc unbalance" && x.title === "%"), t = p && p.traces[0]; let cell = ""; for (const r of document.querySelectorAll("#readout tbody tr")) if (/^BUS1\\.v unbalance/.test(r.children[0].textContent.trim())) cell = r.children[6].textContent; return t ? { ch: t.ch + t.tag, v: t.col.data[t.col.size - 1], size: t.col.size, held: L.size, cell, head: Array.from(document.querySelectorAll("#readout th")).map((c) => c.textContent)[6] } : null; })()');
      check(ub && ub.ch === 'BUS1.v unbalance' && ub.size === ub.held && (ub.v < 1e-6 || (ub.v > 0 && ub.v < 17.7)) && ub.cell !== '' && ub.head === 'Last cycle',
            'its output, up to the last frame, and in the table: ' + (ub ? ub.ch + ' ' + ub.v.toPrecision(3) + ' %, "' + ub.cell + '" under ' + ub.head : 'no panel'));
      await shot('live-calc');
      await b.eval('document.getElementById("c-table").click()');
      await b.eval('comtraderViewer.setCalc("unbalance", false)');
      check((await made()) === 'wave wave' && (await L('L.calcs.size')) === 0, 'and without it, the page as it was');
      await until('comtraderViewer.S.panels[1].hi > 0', 2000);      // (drawn again)

      // the phasors of the last cycle, in the table, as the run goes: the engine's,
      // the angles from the first voltage (phases b and c: the fault is on a)
      await b.eval('document.getElementById("c-table").click()');
      check(await until('comtraderViewer.S.phasors && comtraderViewer.S.phasors.live && comtraderViewer.S.phasors.values.size === 6', 3000), 'with the table open, the phasors of the last cycle come');
      const ph = await L('(() => { const g = (n) => S.phasors.values.get("bench." + n); return { ref: S.phasors.ref, t: S.phasors.t, vb: g("BUS1.b.v"), vc: g("BUS1.c.v"), ib: g("L1.b.i"), head: Array.from(document.querySelectorAll("#readout th")).map((c) => c.textContent)[6], said: document.getElementById("times").textContent, row: Array.from(document.querySelectorAll("#readout tbody tr")[1].children).map((c) => c.textContent.trim()) }; })()');
      check(ph.ref === 'bench.BUS1.a.v' && Math.abs(ph.vb.rms - 187794 / Math.SQRT2) < 1e-4 * 187794 && Math.abs(ph.vb.angle + 120) < 0.05 && Math.abs(ph.vc.angle - 120) < 0.05,
            'the voltages: ' + (ph.vb.rms / 1e3).toFixed(2) + ' kV, b at ' + ph.vb.angle.toFixed(1) + '\u00b0 and c at ' + ph.vc.angle.toFixed(1) + '\u00b0 from ' + ph.ref);
      check(ph.t > 1.95 || (Math.abs(ph.ib.rms - 600 / Math.SQRT2) < 1e-3 * 600 && Math.abs(ph.ib.angle + 120 + 0.35 * 180 / Math.PI) < 0.05), 'a current: ' + ph.ib.rms.toFixed(1) + ' A at ' + (ph.ib.angle === null ? 'no angle' : ph.ib.angle.toFixed(1) + '\u00b0'));
      check(ph.head === 'Last cycle' && /angles from BUS1\.a\.v/.test(ph.said) && ph.row[0] === 'BUS1.b.v' && ph.row[6] === '132790' && ph.row[7] === '-120.0\u00b0', 'said in the table: ' + ph.row[0] + ' ' + ph.row[6] + ' ' + ph.row[7] + ' (' + ph.head + '; ' + ph.said + ')');
      await b.eval('document.getElementById("c-table").click()');

      // the fault's currents widen their scale at once; it comes back by itself
      // once they have been out of the window two seconds
      await until('comtraderViewer.S.live.rec.t1 > 2.15', 10000);
      const big = await L('S.panels[1].hi');
      check(big > 4000, 'the fault widens the currents\' scale at once: \u00b1' + Math.round(big) + ' A');
      const back = await until('comtraderViewer.S.panels[1].hi < 1000', 4000);
      check(back, 'and it comes back by itself: \u00b1' + Math.round(await L('S.panels[1].hi')) + ' A at ' + (await L('L.rec.t1')).toFixed(2) + ' s of the run');

      // past the fault: frozen, the stretch is a record and the engine finds the fault in it
      await until('comtraderViewer.S.live.rec.t1 > 2.6', 10000);
      // (the currents have stopped: what is not there has no angle)
      await b.eval('document.getElementById("c-table").click()');
      await until('comtraderViewer.S.phasors && comtraderViewer.S.phasors.live && comtraderViewer.S.phasors.t > 2.3', 3000);
      const stopped = await L('(() => { const v = S.phasors.values.get("bench.L1.b.i"); return { rms: v.rms, none: v.angle !== v.angle, cell: document.querySelectorAll("#readout tbody tr")[4].children[7].textContent }; })()');
      check(stopped.rms < 1e-6 && stopped.none && stopped.cell === '', 'a current that stopped has no angle: ' + stopped.rms + ' A, "' + stopped.cell + '"');
      await b.eval('document.getElementById("c-table").click()');
      await b.keys([' ']);
      check(await until('comtraderViewer.S.live.frozen && comtraderViewer.S.records.get("bench") && !comtraderViewer.S.records.get("bench").live', 10000), 'space freezes it: the stretch is a record');
      const fz = await L('(() => { const r = S.records.get("bench"); return { fault: r.analysis && r.analysis.fault && r.analysis.fault.type, onset: r.analysis && r.analysis.onset && r.analysis.onset.t, cleared: r.analysis && r.analysis.clearing && r.analysis.clearing.t, t0: r.t0, t1: r.t1, view: S.view, order: r.analog.join() }; })()');
      check(fz.fault === 'AG' && Math.abs(fz.onset - 2.0) < 0.003, 'the engine finds its fault: ' + fz.fault + ' at ' + (fz.onset || 0).toFixed(4) + ' s of the run');
      check(fz.cleared !== undefined && Math.abs(fz.cleared - 2.1) < 0.006, 'and its clearing: ' + (fz.cleared || 0).toFixed(4) + ' s');
      check(fz.t0 === 0 && fz.t1 > 2.6 && /^BUS1\.a\.v,BUS1\.b\.v,BUS1\.c\.v,L1\./.test(fz.order), 'the record keeps the run\'s time and the order of its channels');
      const frozenAt = fz.t1;
      await wait(500);
      check((await L('S.records.get("bench").t1')) === frozenAt && /^frozen/.test(await text('live')), 'frozen, it does not move: ' + await text('live'));
      // the RMS of the frozen stretch is the record's: the engine's column, the
      // fault's current in it
      await b.eval('comtraderViewer.setRms(true)');
      const rmsFz = await L('(() => { const p = S.panels.find((x) => x.rms && x.unit === "A"), tr = p && p.traces.find((t) => t.ch === "L1.a.i"); if (!tr) return null; const i = Math.round((2.08 - tr.col.start) * tr.col.rate); return { live: !!tr.col.live, v: S.ct.samples(tr.col, i, i + 1)[0], none: S.ct.samples(tr.col, 0, 1)[0] !== S.ct.samples(tr.col, 0, 1)[0], n: S.panels.filter((x) => x.rms).length }; })()');
      check(rmsFz && !rmsFz.live && rmsFz.n === 2 && Math.abs(rmsFz.v - 4200 / Math.SQRT2) < 1e-3 * 4200 && rmsFz.none,
            'frozen, the RMS is the record\'s: ' + (rmsFz ? Math.round(rmsFz.v) + ' A in the fault, none before the first whole cycle' : 'no RMS panel'));
      await b.eval('comtraderViewer.setRms(false)');
      // and so are its phasors and its sequences: in the fault, phase a's voltage
      // at 0.55 of the others' (positive 0.85, negative and zero 0.15 against it)
      await b.eval('comtraderViewer.setMeasured("phasors", true); comtraderViewer.setMeasured("sequences", true)');
      const mz = await L('(() => { const o = { live: false, n: 0 }; for (const p of S.panels) if (p.made) for (const t of p.traces) { const c = t.col, i = Math.round((2.08 - c.start) * c.rate); o[t.ch + t.tag] = S.ct.samples(c, i, i + 1)[0]; o.live = o.live || !!c.live; o.n++; } return o; })()');
      const kv = 187794 / Math.SQRT2, near = (v, want, tol) => Math.abs(v - want) < tol;
      check(mz.n === 24 && !mz.live && near(mz['BUS1.a.v mag'], 0.55 * kv, 1) && near(mz['L1.a.i mag'], 4200 / Math.SQRT2, 0.1) && near(mz['L1.a.i ang'], -1.25 * 180 / Math.PI, 0.01) && near(mz['L1.b.i ang'], -120 - 0.35 * 180 / Math.PI, 0.01),
            'frozen, the phasors are the record\'s: a at ' + (mz['BUS1.a.v mag'] / 1e3).toFixed(2) + ' kV, its current ' + Math.round(mz['L1.a.i mag']) + ' A at ' + mz['L1.a.i ang'].toFixed(1) + '\u00b0');
      check(near(mz['BUS1.1.v mag'], 0.85 * kv, 1) && near(mz['BUS1.2.v mag'], 0.15 * kv, 1) && near(mz['BUS1.0.v mag'], 0.15 * kv, 1) && near(Math.abs(mz['BUS1.2.v ang']), 180, 0.01) && near(Math.abs(mz['BUS1.0.v ang']), 180, 0.01) && near(mz['BUS1.1.v ang'], 0, 0.01),
            'and the sequences: ' + [mz['BUS1.1.v mag'], mz['BUS1.2.v mag'], mz['BUS1.0.v mag']].map((v) => (v / 1e3).toFixed(2)).join(', ') + ' kV, the negative at ' + mz['BUS1.2.v ang'].toFixed(1) + '\u00b0');
      await b.eval('comtraderViewer.setMeasured("phasors", false); comtraderViewer.setMeasured("sequences", false)');
      // and the calculation's output: the negative over the positive, 0.15 / 0.85
      await b.eval('comtraderViewer.setCalc("unbalance", true)');
      const uz = await L('(() => { const o = { live: false }; for (const p of S.panels) if (p.made === "calc unbalance") for (const t of p.traces) { const c = t.col, i = Math.round((2.08 - c.start) * c.rate); o[t.ch] = S.ct.samples(c, i, i + 1)[0]; o.live = o.live || !!c.live; } return o; })()');
      check(!uz.live && near(uz['BUS1.v'], 100 * 0.15 / 0.85, 1e-3) && uz['L1.i'] > 76 && uz['L1.i'] < 77,
            'frozen, the calculation is done on the record: ' + (uz['BUS1.v'] || 0).toFixed(3) + ' % of the voltages, ' + (uz['L1.i'] || 0).toFixed(1) + ' % of the currents');
      await b.eval('comtraderViewer.setCalc("unbalance", false)');
      // a cursor in the fault: the phasors of the cycle that ends there
      await b.eval('comtraderViewer.setView(1.9, 2.25)');
      await wait(200);
      const g2 = await L('({x0: S.geom.x0, x1: S.geom.x1, y: S.panels[1].y + S.panels[1].h / 2, view: S.view})');
      const box2 = await b.json('(() => { const r = document.getElementById("plot").getBoundingClientRect(); return [r.left, r.top]; })()');
      await b.click(box2[0] + g2.x0 + (2.08 - g2.view[0]) / (g2.view[1] - g2.view[0]) * (g2.x1 - g2.x0), box2[1] + g2.y);
      check(await until('document.querySelector("#readout tbody tr:nth-child(4) td:nth-child(7)").textContent !== ""'), 'a cursor in the fault: the phasors come');
      const row = await b.json('Array.from(document.querySelector("#readout tbody tr:nth-child(4)").cells).map(c => c.textContent.trim())');
      check(row[0] === 'L1.a.i' && Math.abs(Number(row[6]) - 4200 / Math.SQRT2) < 3, 'the faulted phase: ' + row[6] + ' A RMS (the writer\'s 4200 A peak)');
      await shot('frozen');
      // saved: one COMTRADE file, by the engine's own export
      await b.eval('comtraderViewer.liveSave()');
      const saved = await L('L.saved');
      check(saved && /^bench_0\.000s\.cff$/.test(saved.name) && saved.bytes > 6 * 4 * 4000 * 2.5, 'saved as one COMTRADE file: ' + (saved ? saved.name + ', ' + saved.bytes + ' bytes' : 'nothing'));
      // and on again
      await b.keys([' ']);
      check(await until('comtraderViewer.S.live.running && comtraderViewer.S.live.rec.t1 > ' + (frozenAt + 0.5), 10000), 'space again: the page follows the run from where it is now');
      check((await L('S.records.get("bench").live === true && S.A === null')), 'the frozen record is put away');
      const ended = await until('/ended/.test(document.getElementById("live").textContent)', 30000);
      check(ended, 'the run ends: ' + await text('live') + (ended ? '' : ' ' + JSON.stringify(await L('({state: L.state, quiet: performance.now() - L.heard, gone: !!L.gone, size: L.size, t1: L.rec.t1, reads: L.reads, how: L.how, st: document.getElementById("status").textContent})'))));
      // ended, what the page holds is frozen by itself: a record, analyzed, its fault shown
      check(await until('comtraderViewer.S.live.frozen && comtraderViewer.S.records.get("bench") && !comtraderViewer.S.records.get("bench").live', 10000) && /^the run ended at/.test(await text('live')),
            'and the page freezes by itself: ' + await text('live'));
      // (what it holds, since space followed it again, up to the run's last frame)
      const held2 = await L('(() => { const r = S.records.get("bench"); return [r.t0, r.t1]; })()');
      check(held2[0] > frozenAt - 1.01 && Math.abs(held2[1] - 7) < 0.01, 'a record of what it held, to the run\'s end: ' + held2.map((t) => t.toFixed(3)).join(' to ') + ' s');
      // the program starts again, another rate: the page takes the new run
      const run2 = spawn(writer, [ring, '2000', '3', '1.0', '50'], { stdio: 'inherit' });
      procs.push(run2);
      const again = await until('comtraderViewer.S.live.dt === 1 / 2000 && comtraderViewer.S.live.size > 500', 30000);
      check(again, 'the program starts again: the page follows the new run' + (again ? '' : ' ' + JSON.stringify(await L('({dt: L.dt, size: L.size, state: L.state, quiet: performance.now() - L.heard, gone: !!L.gone, running: L.running, run: L.info.run, next: L.next})')) + ' | ' + await text('live') + ' | ' + await text('status')));
      check((await L('L.first === 0 && L.rec.t1 < 3.1')), 'from its own beginning');
      // it ends: frozen by itself, the engine finds its fault, and the page shows it
      const ended2 = await until('comtraderViewer.S.live.frozen && comtraderViewer.S.live.ended && comtraderViewer.S.records.get("bench") && !comtraderViewer.S.records.get("bench").live', 30000);
      check(ended2 && /^the run ended at/.test(await text('live')), 'it ends, and the page freezes by itself: ' + await text('live'));
      const end = await L('(() => { const r = S.records.get("bench"), a = r.analysis || {}; return { fault: a.fault && a.fault.type, onset: a.onset && a.onset.t, cleared: a.clearing && a.clearing.t, view: S.view, said: document.getElementById("status").textContent }; })()');
      check(end.fault === 'AG' && Math.abs(end.onset - 1.0) < 0.003 && Math.abs(end.cleared - 1.1) < 0.006,
            'the engine reads it: ' + end.fault + ' at ' + (end.onset || 0).toFixed(4) + ' s, cleared at ' + (end.cleared || 0).toFixed(4) + ' s: ' + end.said);
      check(end.view[0] < 1.0 && end.view[0] > 0.9 && end.view[1] > 1.1 && end.view[1] < 1.2, 'and shows the fault: ' + end.view.map((t) => t.toFixed(3)).join(' to ') + ' s');
      await shot('ended');

      // ---- a continuous run that has been going for thirty days (frame numbers past 2^32):
      // the page, frozen because the last one ended, follows it by itself
      run2.kill();
      const OLD = 2592000, K0 = OLD * 4000;
      const run3 = spawn(writer, [ring, '4000', '8', '1.5', '50', String(OLD)], { stdio: 'inherit' });
      procs.push(run3);
      const longRun = await until('comtraderViewer.S.live.dt === 1 / 4000 && comtraderViewer.S.live.next > ' + (K0 + 2000), 10000);
      check(longRun, 'a run thirty days old: the page follows it' + (longRun ? '' : ' ' + JSON.stringify(await L('({dt: L.dt, next: L.next, first: L.first, size: L.size})')) + ' | ' + await text('live')));
      const far = await L('(() => { const c = L.cols[0], k = c.size - 50, t = c.start + k / c.rate; return { v: c.data[k], want: 187794 * Math.cos(2 * Math.PI * 50 * t), first: L.first, next: L.next, size: L.size, t1: L.rec.t1, view: S.view }; })()');
      check(far.first >= K0 - 16384 && far.first + far.size === far.next && Math.abs(far.v - far.want) < 1e-3 * 187794, 'from what the ring still holds on, none lost, the writer\'s values at frame ' + far.next);
      check(far.t1 > OLD && Math.abs(far.view[1] - far.t1) < 0.05 && Math.abs(far.view[1] - far.view[0] - 0.2) < 1e-6, 'its time is the run\'s: the window ends at ' + far.view[1].toFixed(3) + ' s');
      check(await until('/^live\\s+720:00:0\\d\\.\\d$/.test(document.getElementById("live").textContent)', 5000), 'said as a clock: ' + await text('live'));
      const sw3 = await L('({sweep: L.sweep, by: L.trigBy, tref: L.tref})');
      check(sw3.sweep === 'trig' && sw3.by === 'BUS1.a.v' && Math.abs((sw3.tref - 0.015) / 0.02 - Math.round((sw3.tref - 0.015) / 0.02)) < 1e-2, 'and triggered there as at the start: ' + sw3.tref.toFixed(6) + ' s');
      await shot('long');
      await until('comtraderViewer.S.live.rec.t1 > ' + (OLD + 2.1), 10000);
      await b.keys([' ']);
      check(await until('comtraderViewer.S.live.frozen && comtraderViewer.S.records.get("bench") && !comtraderViewer.S.records.get("bench").live', 10000), 'frozen: a record of that stretch');
      const fz3 = await L('(() => { const r = S.records.get("bench"); return { fault: r.analysis && r.analysis.fault && r.analysis.fault.type, onset: r.analysis && r.analysis.onset && r.analysis.onset.t, cleared: r.analysis && r.analysis.clearing && r.analysis.clearing.t, t0: r.t0, t1: r.t1, said: r.said }; })()');
      check(fz3.fault === 'AG' && Math.abs(fz3.onset - (OLD + 1.5)) < 0.003 && Math.abs(fz3.cleared - (OLD + 1.6)) < 0.006,
        'the engine finds the fault at its time of the run: ' + fz3.fault + ' at ' + (fz3.onset || 0).toFixed(4) + ' s, cleared at ' + (fz3.cleared || 0).toFixed(4) + ' s' + (fz3.fault ? '' : ' ' + JSON.stringify(fz3)));
      await b.eval('comtraderViewer.setView(' + (OLD + 1.4) + ', ' + (OLD + 1.75) + ')');
      await wait(200);
      const g3 = await L('({x0: S.geom.x0, x1: S.geom.x1, y: S.panels[1].y + S.panels[1].h / 2, view: S.view})');
      const box3 = await b.json('(() => { const r = document.getElementById("plot").getBoundingClientRect(); return [r.left, r.top]; })()');
      await b.click(box3[0] + g3.x0 + (OLD + 1.58 - g3.view[0]) / (g3.view[1] - g3.view[0]) * (g3.x1 - g3.x0), box3[1] + g3.y);
      check(await until('document.querySelector("#readout tbody tr:nth-child(4) td:nth-child(7)").textContent !== ""'), 'a cursor there: the phasors come');
      const row3 = await b.json('Array.from(document.querySelector("#readout tbody tr:nth-child(4)").cells).map(c => c.textContent.trim())');
      check(Math.abs(Number(row3[6]) - 4200 / Math.SQRT2) < 3, 'the faulted phase, thirty days in: ' + row3[6] + ' A RMS');
      await shot('long-frozen');
      await b.eval('comtraderViewer.liveSave()');
      const saved3 = await L('L.saved');
      check(saved3 && /^bench_25919\d\d\.\d{3}s\.cff$/.test(saved3.name) && saved3.bytes > 6 * 4 * 4000 * 2, 'saved: ' + (saved3 ? saved3.name + ', ' + saved3.bytes + ' bytes' : 'nothing'));
      // following again (a frozen page does not listen), the command ends
      await b.keys([' ']);
      await until('comtraderViewer.S.live.running', 5000);
      live.srv.kill();
      check(await until('/has stopped/.test(document.getElementById("status").textContent)', 10000), 'the command ended: the page keeps what it shows');
      fs.rmSync(ring, { force: true });
    }
    // ---- a process bus: the Sampled Values in a capture that grows, followed as a run is
    const busWriter = writer ? path.join(path.dirname(writer), 'test_bus_writer') : '';
    if (busWriter && fs.existsSync(busWriter)) {
      const cap = path.join(tmp, 'bus.pcap');
      const bus = await serve(['--bus', cap], tmp);
      procs.push(bus.srv);
      await b.go(bus.url);
      check((await b.ready(30000)) === '1' && await until('/^waiting: no capture at /.test(document.getElementById("live").textContent)', 5000), 'comtrader view --bus before the capture is there: ' + await text('live'));
      // MU01 at 4800 Hz for 4 s with no smpRate, a frame lost each second, VN invalid, a to ground at 2 s; MU02 beside
      // it, and the GOOSE of a protection: its pickup 20.3 ms after the fault, its trip 45.1 ms after it
      const run = spawn(busWriter, [cap, '4800', '4', '2.0', 'l2qt'], { stdio: 'inherit' });
      procs.push(run);
      const ended = new Promise((done) => run.once('exit', done));
      check(await until('comtraderViewer.S.live.info && comtraderViewer.S.live.size > 2000', 10000), 'the capture grows: the page follows the stream');
      const L = (expr) => b.json('(() => { const S = comtraderViewer.S, L = S.live; return ' + expr + '; })()');
      const now = await L('({name: L.rec.name, rate: 1 / L.dt, sv: L.info.sv, sets: L.rec.sets.map(s => s.kind + ":" + s.ch.join(",")).join(" | "), panels: S.panels.filter(p => p.kind === "analog").map(p => p.traces.map(t => t.ch).join(",")).join(" | "), said: document.getElementById("sv-said").textContent, others: (document.getElementById("sv-others") || {}).textContent || "", cmd: comtraderViewer.commandText() })');
      check(now.name === 'MU01' && Math.abs(now.rate - 4800) < 1e-6 && now.sv.rate_from === 'smpCnt\'s wrap' && now.sv.variant === 'F4800S1I4U4',
        'it is the stream the frames describe: ' + now.name + ', ' + now.rate + ' samples a second (from ' + now.sv.rate_from + '), ' + now.sv.variant);
      check(now.sets === 'i:IA,IB,IC | v:VA,VB,VC' && /IA,IB,IC/.test(now.panels) && /VA,VB,VC/.test(now.panels), 'its currents and its voltages, three-phase sets: ' + now.sets);
      check(/^Sampled Values MU01 \(APPID 0x4000\)/.test(now.said) && /MU02 \(APPID 0x4001\)/.test(now.others), 'said beside it, and the stream not followed: ' + now.said + ' | ' + now.others);
      check(now.cmd === 'comtrader view --bus ' + cap, 'the command that shows this: ' + now.cmd);
      const go = await L('({ digital: L.rec.digital.join(","), shown: Array.from(L.rec.shownD).join(","), rows: S.panels.filter(p => p.kind === "digital").map(p => p.rows.join(",")).join(" | "), said: Array.from(document.querySelectorAll(".goose-said")).map(e => e.textContent).join(" / ") })');
      check(go.digital === 'IED1_TRIP.1,IED1_TRIP.4' && go.rows.split(',').sort().join(',') === go.digital && /^GOOSE IED1_TRIP \(APPID 0x0001\): 2 booleans of its 4 members$/.test(go.said),
        'the GOOSE heard beside it: its booleans, a row each before they change: ' + go.rows + ' (' + go.said + ')');
      check(await until('/^live\\s/.test(document.getElementById("live").textContent)', 3000), 'and it is said to be live: ' + await text('live'));
      await shot('bus');
      await ended;
      await until('comtraderViewer.S.live.next >= 4 * 4800 - 1', 5000);
      const held = await L('(() => { const c = L.cols[0]; let nan = 0; for (let i = 0; i < L.size; i++) if (c.data[i] !== c.data[i]) nan++; let vn = 0; for (let i = 0; i < L.size; i++) if (L.cols[7].data[i] === L.cols[7].data[i]) vn++; return { first: L.first, size: L.size, next: L.next, nan, vn }; })()');
      check(held.first + held.size === 4 * 4800 && held.nan >= 3 && held.nan <= 4 && held.vn === 0,
        'every sample to the last, the lost ones NaN and VN, invalid, NaN: ' + held.size + ' samples from ' + held.first + ', ' + held.nan + ' lost');
      const ev = await L('({ ev: L.rec.events, changing: L.rec.changing.join(","), n: L.evn })');
      const at = (e, name) => (e && e[name] && e[name].transitions.length === 1 && e[name].transitions[0][1] === 1 ? e[name].transitions[0][0] : NaN);
      check(ev.n === 2 && Math.abs(at(ev.ev, 'IED1_TRIP.4') - 2.0203) < 2e-6 && Math.abs(at(ev.ev, 'IED1_TRIP.1') - 2.0451) < 2e-6 && ev.ev['IED1_TRIP.1'].initial === 0,
        'each change at the time its message says it was made, off the samples: the pickup at ' + at(ev.ev, 'IED1_TRIP.4').toFixed(6) + ' s, the trip at ' + at(ev.ev, 'IED1_TRIP.1').toFixed(6) + ' s');
      await b.keys([' ']);
      check(await until('comtraderViewer.S.live.frozen && comtraderViewer.S.records.get("MU01") && !comtraderViewer.S.records.get("MU01").live', 10000), 'frozen: a record of that stretch');
      const fg = await L('(() => { const r = S.records.get("MU01"), m = JSON.parse(new TextDecoder().decode(S.ct.readFile(L.dir + "/meta.json"))); return { ev: r.events, said: (r.analysis && r.analysis.digitals) || [], goose: m.goose, rows: S.panels.filter(p => p.kind === "digital").map(p => p.rows.join(",")).join(" | "), stamp: m.timestamps.first_sample, start: m.time.start }; })()');
      const after = (name) => { const d = fg.said.find((x) => x.name === name); return d ? d.after_onset_ms : NaN; };
      check(Math.abs(at(fg.ev, 'IED1_TRIP.4') - 2.0203) < 2e-6 && Math.abs(at(fg.ev, 'IED1_TRIP.1') - 2.0451) < 2e-6 && fg.rows.split(',').length === 2 &&
        fg.goose && fg.goose.length === 1 && fg.goose[0].gocbRef === 'IED1LD0/LLN0$GO$gcb01' && fg.goose[0].simulation === false,
        'frozen, the record has them, with the control block they are of (meta.goose): ' + fg.rows + ', ' + JSON.stringify(fg.goose && fg.goose[0]));
      check(Math.abs(after('IED1_TRIP.4') - 20.3) < 3 && Math.abs(after('IED1_TRIP.1') - 45.1) < 3,
        'and the engine sets them against the fault: the pickup ' + after('IED1_TRIP.4').toFixed(1) + ' ms after its onset, the trip ' + after('IED1_TRIP.1').toFixed(1) + ' ms');
      const fz = await L('(() => { const r = S.records.get("MU01"), m = JSON.parse(new TextDecoder().decode(S.ct.readFile(L.dir + "/meta.json"))); return { fault: r.analysis && r.analysis.fault && r.analysis.fault.type, onset: r.analysis && r.analysis.onset && r.analysis.onset.t, sv: m.sv, stamp: m.timestamps && m.timestamps.first_sample }; })()');
      check(fz.fault === 'AG' && Math.abs(fz.onset - 2.0) < 0.003, 'the engine finds the fault in it: ' + fz.fault + ' at ' + (fz.onset || 0).toFixed(4) + ' s');
      check(fz.sv && fz.sv.svID === 'MU01' && fz.sv.APPID === '0x4000' && fz.sv.smpRate === 4800 && fz.sv.lost === held.nan && fz.sv.samples === held.size && /^\d\d\/\d\d\/\d{4},\d\d:\d\d:\d\d\.\d{6}$/.test(fz.stamp || ''),
        'the record says what 61850 says of the stream (meta.sv), and its hour: ' + JSON.stringify(fz.sv) + ', ' + fz.stamp);
      // the same stretch, measured there and in the capture opened in the terminal
      const pd = path.join(tmp, 'busproj');
      fs.mkdirSync(pd);
      execFileSync(ct, ['init'], { cwd: pd });
      execFileSync(ct, ['open', cap, '--as', 'p'], { cwd: pd, stdio: 'ignore' });
      const told = JSON.parse(execFileSync(ct, ['stats', 'p.IA,p.VB', '--window', '2.01,2.09', '--metric', 'min,max,rms', '--json'], { cwd: pd, encoding: 'utf8' }));
      const here = await L('S.ct.run(["stats", "MU01.IA,MU01.VB", "--window", "2.01,2.09", "--metric", "min,max,rms", "--json"]).json');
      let same = true, worst = '';
      for (const ch of ['IA', 'VB']) for (const k of ['min', 'max', 'rms']) {
        const x = here && here['MU01.' + ch] && here['MU01.' + ch][k], y = told['p.' + ch] && told['p.' + ch][k];
        // (to what a float of 32 bits keeps: `open` writes the stream's values so)
        if (!(typeof x === 'number' && typeof y === 'number' && Math.abs(x - y) <= 1e-6 * Math.max(1, Math.abs(y)))) { same = false; worst = ch + ' ' + k + ': ' + x + ', the terminal ' + y; }
      }
      check(same, 'frozen, it is the capture opened: IA and VB from 2.01 to 2.09 s measure the same as `comtrader open` of it' + (same ? ' (IA max ' + told['p.IA'].max.toFixed(1) + ' A)' : ': ' + worst));
      // and the GOOSE's changes: the same instants as in the capture opened (its record of them has its own start)
      const hour = (stamp) => { const m = /^(\d\d)\/(\d\d)\/(\d{4}),(\d\d):(\d\d):(\d\d)\.(\d{6})$/.exec(stamp || ''); return m ? Date.UTC(+m[3], +m[2] - 1, +m[1], +m[4], +m[5], +m[6]) / 1000 + +m[7] / 1e6 : NaN; };
      const opened = JSON.parse(execFileSync(ct, ['events', 'p~goose', '--json'], { cwd: pd, encoding: 'utf8' })).channels;
      const start = hour(JSON.parse(fs.readFileSync(path.join(pd, '.comtrader', 'signals', 'p~goose', 'meta.json'), 'utf8')).timestamps.first_sample);
      // (the stretch's hour is its first sample's, and that sample is at `start` on the run's time)
      const off = ['IED1_TRIP.4', 'IED1_TRIP.1'].map((name) => (hour(fg.stamp) + at(fg.ev, name) - fg.start) - (start + at(opened, name)));
      check(off.every((d) => Math.abs(d) < 5e-6), 'its changes are at the instants `comtrader open` of the capture gives them: ' + off.map((d) => (d * 1e6).toFixed(1) + ' us').join(', ') + ' apart');
      await shot('bus-frozen');
      bus.srv.kill();
    }
    check(b.log.filter((l) => /^error/.test(l)).length === 0, 'nothing in the browser\'s console' + (b.log.length ? ': ' + b.log.slice(0, 3).join('; ') : ''));
  } finally {
    await b.stop();
    for (const p of procs) p.kill();
    fs.rmSync(tmp, { recursive: true, force: true });
  }
  console.log(failed === 0 ? 'all passed' : failed + ' FAILED');
  process.exit(failed === 0 ? 0 : 1);
})().catch((e) => { console.log('FAIL  ' + (e && e.stack ? e.stack : e)); process.exit(1); });
