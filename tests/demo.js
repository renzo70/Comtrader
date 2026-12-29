// The demonstrator, in a browser: commands typed in its terminal, what they
// print checked against the native command, and the viewer beside it
// following what they do to the project.
//
//     node tests/demo.js build-wasm/demo/index.html build/comtrader examples [--shots DIR]
//
// Needs Firefox (tests/web/bidi.js drives it, with no window).
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const { execFileSync } = require('child_process');
const { Browser } = require('./web/bidi.js');

const argv = process.argv.slice(2);
const shots = argv.indexOf('--shots') >= 0 ? path.resolve(argv[argv.indexOf('--shots') + 1]) : '';
const [page, ct, examples] = argv.filter((a, i) => a !== '--shots' && argv[i - 1] !== '--shots').slice(0, 3).map((p) => path.resolve(p));
const wait = (ms) => new Promise((r) => setTimeout(r, ms));

let failed = 0;
function check(ok, what) {
  if (!ok) failed++;
  console.log((ok ? 'ok    ' : 'FAIL  ') + what);
}

(async () => {
  const b = await Browser.start(9700 + Math.floor(Math.random() * 200), 1400, 900);
  const S = (expr) => b.json('(() => { const S = comtraderViewer.S; return ' + expr + '; })()');
  const until = async (expr, ms) => {
    const t = Date.now();
    for (;;) {
      if (await b.json('!!(' + expr + ')')) return true;
      if (Date.now() - t > (ms || 15000)) return false;
      await wait(100);
    }
  };
  const shot = async (name) => { if (shots) { fs.mkdirSync(shots, { recursive: true }); await b.shot(path.join(shots, name + '.png')); } };
  // the terminal's lines, from the n-th on
  const lines = (from) => b.json('Array.from(document.querySelectorAll("#t-log .l")).slice(' + (from || 0) + ').map(l => l.textContent)');
  const count = () => b.json('document.querySelectorAll("#t-log .l").length');
  const records = () => S('Array.from(S.records.keys()).join()');
  // type a command and Enter: what it printed (the line with the command first)
  const type = async (text) => {
    const n = await count();
    await b.keys(Array.from(text).concat(['\uE007']));
    await until('!document.getElementById("t-line").hidden && document.querySelectorAll("#t-log .l").length > ' + n, 30000);
    return lines(n);
  };
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'ct-demo-'));
  const native = (args) => execFileSync(ct, args, { cwd: tmp, encoding: 'utf8' });
  try {
    await b.go('file://' + page);
    check((await b.ready(30000)) === '1' && (await until('document.body.dataset.term', 30000)) &&
          (await b.json('document.body.dataset.term')) === '1', 'the demonstrator starts from the disk');
    const start = (await lines()).join('\n');
    check(/~ \$ comtrader open sel421_ag_fault\.cfg --as sel\nopened sel: 14 analog, 360 digital, 1000 samples @ 2000 Hz/.test(start),
          'the record of examples/1-comtrade is opened in the terminal, as typed');
    check((await records()) === 'sel' && (await S('S.records.get("sel").analysis.fault.type')) === 'AG', 'and shown beside it: its fault, AG');
    check((await b.json('document.activeElement && document.activeElement.id')) === 't-in', 'the terminal waits for a command');
    await shot('start');

    // what the terminal prints is what the command prints
    native(['init']);
    native(['open', path.join(examples, '1-comtrade/sel421_ag_fault.cfg'), '--as', 'sel']);
    native(['select', 'sel', '-a', 'all', '-d', 'all']);   // (the page has them in the store: the viewer read them)
    for (const cmd of ['phasor sel.IAW,VAY --at 0.06', 'soe sel --summary', 'analyze sel']) {
      const got = (await type('comtrader ' + cmd)).slice(1).join('\n');
      const want = native(cmd.split(' ')).replace(/\n$/, '');
      check(got === want, 'comtrader ' + cmd + ': the native command\'s text' + (got === want ? '' : '\n--- page\n' + got + '\n--- native\n' + want));
    }
    // a word as a shell takes it
    check((await b.json('JSON.stringify(comtraderTerminal.split("a \'b c\' \\"d\\\\\\"e\\" f\\\\ g"))')) === JSON.stringify(['a', 'b c', 'd"e', 'f g']), 'quotes and \\ as a shell takes them');

    // a file it writes is given to download
    const rep = await type('comtrader report sel -o report.pdf');
    check(/^wrote report\.pdf/.test(rep[1] || '') && (await b.json('Array.from(document.querySelectorAll("#t-log a.file")).map(a => a.textContent + ":" + a.download + ":" + /^blob:/.test(a.href)).join()')).indexOf('report.pdf:report.pdf:true') >= 0,
          'report -o report.pdf: written, and given to download');
    // analyze --save: kept in the project; the viewer reads it again
    const before = await S('S.records.get("sel").analyses.map(a => a.id).join()');
    await type('comtrader analyze sel --save');
    check(before === '' && (await until('comtraderViewer.S.records.get("sel") && comtraderViewer.S.records.get("sel").analyses.map(a => a.id).join() === "f1"')), 'analyze --save: the viewer follows the project (its analysis f1)');

    // the catalog: every command in it, clicked, runs without an error
    const catLink = 'Array.from(document.querySelectorAll("#t-log a.try")).filter((a) => a.textContent === "more commands, by topic")[0]';
    check(await b.json('!!' + catLink), 'the start offers more commands, by topic');
    await b.eval(catLink + '.click()');
    const cat = await b.json('comtraderTerminal.CATALOG.flatMap(([, c]) => c.map((x) => x[0]))');
    const topics = await b.json('comtraderTerminal.CATALOG.map(([t]) => t).filter((t) => Array.from(document.querySelectorAll("#t-log b")).some((e) => e.textContent === t)).length');
    check(cat.length >= 20 && topics === await b.json('comtraderTerminal.CATALOG.length'), 'clicked, it prints ' + cat.length + ' commands under ' + topics + ' topics');
    const failed = [];
    for (const cmd of cat) {
      const n = await count();
      await b.eval('Array.from(document.querySelectorAll("#t-log a.try")).filter((a) => a.textContent === ' + JSON.stringify(cmd) + ').pop().click()');
      await until('!document.getElementById("t-line").hidden && document.querySelectorAll("#t-log .l").length > ' + (n + 1), 30000);
      const out = await lines(n);
      if (out[0] !== '~ $ ' + cmd || out.length < 2 || out.some((l) => /^error|^usage/i.test(l))) failed.push(cmd + ' -> ' + out.slice(1, 3).join(' | '));
    }
    check(failed.length === 0, 'each of them, clicked, runs as typed and without an error' + (failed.length ? ':\n  ' + failed.join('\n  ') : ''));

    // what is not comtrader
    check(/this terminal runs comtrader: comtrader analyze sel/.test((await type('analyze sel'))[1] || ''), 'a command without comtrader: what to type');
    check(/here only comtrader runs/.test((await type('cat x'))[1] || ''), 'another program: only comtrader runs here');
    check(/a quote \("\) is not closed/.test((await type('comtrader note "open'))[1] || ''), 'a quote not closed');
    // the history and the completion
    await b.keys(['\uE013']);
    check((await b.json('document.getElementById("t-in").value')) === 'comtrader note "open', 'up: the last command again');
    await b.keys(['a'], ['\uE009']);
    await b.keys(['\uE017']);
    await b.keys(Array.from('comtrader ana').concat(['\uE004']));
    check((await b.json('document.getElementById("t-in").value')) === 'comtrader analyze ', 'tab completes a command');
    await b.keys(Array.from('sel.IA').concat(['\uE004']));
    check((await b.json('document.getElementById("t-in").value')) === 'comtrader analyze sel.IA', 'and, of several channels, what they share');
    await b.keys(['c'], ['\uE009']);
    check((await b.json('document.getElementById("t-in").value')) === '', 'ctrl-c: the line is dropped');

    // records dropped on the page (chosen with Open, the same): opened in the terminal, shown alone
    const r = await b.send('script.evaluate', { expression: 'document.getElementById("f-open")', target: { context: b.ctx }, awaitPromise: false });
    const ab = path.join(examples, '2-two-records/sel421_ab_1705');
    const n = await count();
    await b.send('input.setFiles', { context: b.ctx, element: { sharedId: r.result.sharedId }, files: [ab + '.cfg', ab + '.dat'] });
    check(await until('comtraderViewer.S.records.has("sel421_ab_1705") && !document.getElementById("t-line").hidden', 30000), 'a .cfg and its .dat dropped: opened');
    const said = (await lines(n)).join('\n');
    check(/~ \$ comtrader open sel421_ab_1705\.cfg --as sel421_ab_1705\nopened sel421_ab_1705/.test(said) && /~ \$ comtrader view sel421_ab_1705/.test(said),
          'with the commands that do it, in the terminal');
    check((await records()) === 'sel421_ab_1705', 'and the viewer shows it alone');
    // and what to try on it, written with its own channels and fault; each, clicked, runs
    const from = said.split('\n').indexOf('On sel421_ab_1705, try:');
    const tries = said.split('\n').slice(from + 1).filter((l) => /^  comtrader /.test(l)).map((l) => l.trim());
    check(from >= 0 && tries.indexOf('comtrader phasor sel421_ab_1705.VAY,VBY,VCY,IAW,IBW,ICW --at 0.14') >= 0 &&
          tries.indexOf('comtrader impedance --loop ab --v sel421_ab_1705.VAY,VBY,VCY --i sel421_ab_1705.IAW,IBW,ICW --at 0.14') >= 0 &&
          /the fault: AB from 80 ms, cleared at 388 ms/.test(said),
          'and what to try on it, with its channels and its fault: ' + tries.length + ' commands');
    const wrong = [];
    for (const cmd of tries) {
      const m = await count();
      await b.eval('Array.from(document.querySelectorAll("#t-log a.try")).filter((a) => a.textContent === ' + JSON.stringify(cmd) + ').pop().click()');
      await until('!document.getElementById("t-line").hidden && document.querySelectorAll("#t-log .l").length > ' + (m + 1), 30000);
      const out = await lines(m);
      if (out[0] !== '~ $ ' + cmd || out.length < 2 || out.some((l) => /^error|^usage/i.test(l))) wrong.push(cmd + ' -> ' + out.slice(1, 3).join(' | '));
    }
    check(wrong.length === 0, 'each of them, clicked, runs without an error' + (wrong.length ? ':\n  ' + wrong.join('\n  ') : ''));
    await type('comtrader view sel sel421_ab_1705');
    check((await records()) === 'sel,sel421_ab_1705', 'view sel sel421_ab_1705: both');
    await shot('two');
    await type('comtrader rm sel421_ab_1705');
    check(await until('comtraderViewer.S.records.size === 1 && comtraderViewer.S.records.has("sel")'), 'rm: the viewer follows');
    const ls = await type('ls');
    check(ls.slice(1).map((l) => l.split(/\s+/)[0]).join() === 'fault.png,findings.jsonl,look.fault.pdf,look.json,look.pdf,report.json,report.pdf,samples.csv,sel.cff,sel1991.cfg,sel1991.dat,sel421_ab_1705.cfg,sel421_ab_1705.dat,sel421_ab_1705.json,sel421_ab_1705.pdf,sel421_ab_1705_look.fault.pdf,sel421_ab_1705_look.json,sel421_ab_1705_look.pdf,sel421_ag_fault.cfg,sel421_ag_fault.dat', 'ls: the files here: ' + ls.slice(1).join(' | '));

    // a long output: its first lines, and how to have all of it
    const many = await type('comtrader samples --ch sel.IAW');
    check(many.length === 402 && /^\.\.\. 601 more lines: -o FILE writes them all/.test(many[401]), 'a long output: the first 400 lines, and -o for the rest');

    // dropped again, of a name the folder holds: written apart, not over it
    const setFiles = async (list) => {
      const el = await b.send('script.evaluate', { expression: 'document.getElementById("f-open")', target: { context: b.ctx }, awaitPromise: false });
      const k = await count();
      await b.send('input.setFiles', { context: b.ctx, element: { sharedId: el.result.sharedId }, files: list });
      await until('document.querySelectorAll("#t-log .l").length > ' + k + ' && !document.getElementById("t-line").hidden', 30000);
      await wait(300);
      await until('!document.getElementById("t-line").hidden', 30000);
      return (await lines(k)).join('\n');
    };
    let got = await setFiles([ab + '.cfg', ab + '.dat']);
    check(/sel421_ab_1705_2\.cfg, sel421_ab_1705_2\.dat: here, read in this page; sel421_ab_1705 is taken: sel421_ab_1705_2\)/.test(got) && /opened sel421_ab_1705_2:/.test(got) && (await records()) === 'sel421_ab_1705_2',
          'a name the folder holds: the new files are name_2, opened: ' + got.split('\n')[0]);
    // a .cfg alone waits for its .dat; the .dat dropped after it opens the two
    fs.copyFileSync(path.join(examples, '1-comtrade/sel421_ag_fault.cfg'), path.join(tmp, 'solo.cfg'));
    fs.copyFileSync(path.join(examples, '1-comtrade/sel421_ag_fault.dat'), path.join(tmp, 'solo.dat'));
    fs.writeFileSync(path.join(tmp, 'notes.txt'), 'notes\n');
    got = await setFiles([path.join(tmp, 'solo.cfg')]);
    check(/solo\.cfg needs its \.dat \(solo\.dat\): drop that too/.test(got), 'a .cfg alone: it needs its .dat');
    got = await setFiles([path.join(tmp, 'solo.dat')]);
    check(/opened solo:/.test(got) && (await records()) === 'solo', 'and its .dat after it: the two opened');
    got = await setFiles([path.join(tmp, 'notes.txt')]);
    check(/notes\.txt: not a record/.test(got), 'another file: not a record, and kept in the folder');

    // analyze --web: what --save leaves, shown beside
    got = (await type('comtrader analyze sel --web')).join('\n');
    check(!/error/.test(got) && (await until('comtraderViewer.S.records.size === 1 && comtraderViewer.S.records.has("sel")')), 'analyze --web: the record beside, no error');

    // an agent's session (web/demo-flow.json): a question clicked plays its
    // commands here and then the agent's answer; the last one leaves the PDF
    const flow = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'web', 'demo-flow.json'), 'utf8'));
    const answers = () => b.json('document.querySelectorAll("#t-log .ans").length');
    const n0 = await answers();
    await b.json('(Array.from(document.querySelectorAll("#t-log a.try")).find(a => a.textContent === ' + JSON.stringify(flow.steps[0].question) + ').click(), 1)');
    check(await until('document.querySelectorAll("#t-log .ans").length > ' + n0 + ' && !document.getElementById("t-line").hidden', 30000), 'a question clicked: the agent\'s answer');
    got = (await lines()).join('\n');
    const words = await b.json('Array.from(document.querySelectorAll("#t-log .ans-p")).map(p => p.textContent).join("\\n\\n")');
    check(got.indexOf('~ $ ' + flow.steps[0].commands[0]) >= 0 && words === flow.steps[0].answer,
          'its commands ran here, and its words are the recorded ones');
    check(/Next: What did the relay do/.test(got), 'and the next question offered');
    const last = flow.steps.length - 1;
    await b.json('(comtraderTerminal.play(' + last + '), 1)');
    check(await until('document.querySelectorAll("#t-log .ans").length > ' + (n0 + 1) + ' && !document.getElementById("t-line").hidden', 30000), 'the last question: its answer');
    got = (await lines()).join('\n');
    check(/report\.pdf\s+\d+ kB, to download/.test(got) && /That was the session/.test(got), 'and the report, to download');
    const ask = await b.json('(document.querySelector("#t-log .ask-text") || {}).textContent');
    check(/^Install Comtrader for me, without administrator rights/.test(ask || '') && /github\.com\/renzo70\/Comtrader#with-your-agent\nBefore you run its install script, read it and tell me if anything in it looks unsafe\.$/.test(ask || ''),
          'and what to give one\'s agent, to copy');

    // Install: what to give one's agent, to copy, and the README for doing it by hand
    const boxes = await b.json('document.querySelectorAll("#t-log .ask-text").length');
    await b.eval('Array.from(document.querySelectorAll("#t-log a.inst")).pop().click()');
    check(await until('document.querySelectorAll("#t-log .ask-text").length === ' + (boxes + 1)), 'Install clicked: the text for one\'s agent, to copy');
    check(await b.json('/^Install Comtrader for me/.test(Array.from(document.querySelectorAll("#t-log .ask-text")).pop().textContent) && Array.from(document.querySelectorAll("#t-log a")).some((a) => a.textContent === "the README" && /#install$/.test(a.href))'),
          'and the README, to do it by hand');

    await b.keys(Array.from('clear').concat(['\uE007']));
    check((await until('document.querySelectorAll("#t-log .l").length === 0')), 'clear');
  } catch (e) {
    check(false, 'the test ran to its end: ' + (e && e.stack ? e.stack : e));
  } finally {
    await b.stop();
    fs.rmSync(tmp, { recursive: true, force: true });
  }
  console.log(failed ? failed + ' failed' : 'all passed');
  process.exit(failed ? 1 : 0);
})();
