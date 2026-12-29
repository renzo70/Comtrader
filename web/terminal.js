// The demonstrator's terminal: a command line in the page, beside the
// viewer. What is typed runs in the engine (engine.js: the commands
// compiled to WebAssembly) as it runs in a terminal, on a project in the
// engine's memory, and the viewer follows what the commands do to it, as it
// follows a project with `comtrader view`. Nothing leaves the page: the
// records dropped on it are read here, and what a command writes (a figure,
// a COMTRADE file) is given back as a download.
(function () {
  'use strict';

  const $ = (id) => document.getElementById(id);
  const V = window.comtraderViewer;
  const log = $('t-log'), input = $('t-in'), line = $('t-line'), scroller = $('t-scroll');
  const HOME = '/work';
  const PROMPT = '~ $ ';

  // An element, with its text always as text (what a command prints, the
  // names in a record, are never markup).
  function h(tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }
  const down = () => { scroller.scrollTop = scroller.scrollHeight; };
  // the terminal keeps its last lines, as a terminal keeps its scrollback
  const KEEP = 5000;
  function add(d) {
    log.appendChild(d);
    while (log.childNodes.length > KEEP) log.removeChild(log.firstChild);
    down();
  }
  function print(text, cls) {
    add(h('div', 'l' + (cls ? ' ' + cls : ''), text));
  }
  // a line made of parts: strings, or elements
  function printParts(parts, cls) {
    const d = h('div', 'l' + (cls ? ' ' + cls : ''));
    for (const p of parts) d.appendChild(typeof p === 'string' ? document.createTextNode(p) : p);
    add(d);
    return d;
  }
  // a command that runs when clicked, as if typed
  function tryLink(cmd) {
    const a = h('a', 'try', cmd);
    a.href = '#';
    a.addEventListener('click', (e) => { e.preventDefault(); if (!busy && !playing) run(cmd); });
    return a;
  }
  function reloadLink() {
    const a = h('a', '', 'Reload the page');
    a.href = '#';
    a.addEventListener('click', (e) => { e.preventDefault(); location.reload(); });
    return a;
  }
  const paint = () => new Promise((r) => requestAnimationFrame(() => setTimeout(r, 0)));

  // ------------------------------------------------------------- the line, as a shell splits it
  // Words split at blanks; '...' and "..." keep blanks, \ keeps the next character.
  function split(text) {
    const words = [];
    let cur = null, q = '';
    for (let i = 0; i < text.length; i++) {
      const c = text[i];
      if (q) {
        if (c === q) q = '';
        else if (c === '\\' && q === '"' && i + 1 < text.length) cur += text[++i];
        else cur += c;
      } else if (c === "'" || c === '"') {
        q = c;
        if (cur === null) cur = '';
      } else if (c === '\\' && i + 1 < text.length) {
        cur = (cur || '') + text[++i];
      } else if (/\s/.test(c)) {
        if (cur !== null) words.push(cur);
        cur = null;
      } else {
        cur = (cur || '') + c;
      }
    }
    if (q) throw new Error('a quote (' + q + ') is not closed');
    if (cur !== null) words.push(cur);
    return words;
  }

  // ------------------------------------------------------------- the engine's files
  let ct = null;
  // Every file under dir: path -> {size, mtime}.
  function files(dir, into) {
    const FS = ct.m.FS, all = into || new Map();
    for (const name of ct.list(dir)) {
      const path = dir + '/' + name, st = FS.stat(path);
      if (FS.isDir(st.mode)) files(path, all);
      else all.set(path, { size: st.size, mtime: +st.mtime });
    }
    return all;
  }
  // the project's own files: what the viewer follows (a figure written is not)
  const stampOf = (m) => Array.from(m).filter(([p]) => !theirs(p)).map(([p, f]) => p + ':' + f.size + ':' + f.mtime).sort().join('\n');
  // what a command wrote for the person: not the project's own files
  const theirs = (path) => path.indexOf(HOME + '/.comtrader/') !== 0 && path !== HOME + '/findings.jsonl';
  const human = (n) => (n < 1024 ? n + ' B' : n < 1048576 ? (n / 1024).toFixed(0) + ' kB' : (n / 1048576).toFixed(1) + ' MB');
  const TYPES = { png: 'image/png', svg: 'image/svg+xml', pdf: 'application/pdf', csv: 'text/csv', json: 'application/json', txt: 'text/plain' };
  function download(path) {
    const name = path.slice(path.lastIndexOf('/') + 1), ext = (/\.([^.]+)$/.exec(name) || ['', ''])[1].toLowerCase();
    const a = h('a', 'file', name);
    a.href = URL.createObjectURL(new Blob([ct.readFile(path)], { type: TYPES[ext] || 'application/octet-stream' }));
    a.download = name;
    return a;
  }

  // ------------------------------------------------------------- the commands
  let shown = [];          // the records `view` was asked for; none: as `comtrader view` chooses
  const records = () => {
    const r = ct.run(['status', '--json']);
    return Object.keys((r.json && r.json.records) || {});
  };

  // `view`: here the viewer is beside the terminal, always open; view says
  // what it shows.
  async function view(args) {
    const names = [], have = records();
    for (let i = 0; i < args.length; i++) {
      const a = args[i];
      if (a === '--spec' && i + 1 < args.length) {
        const spec = args[++i], path = spec[0] === '/' ? spec : HOME + '/' + spec;
        if (!ct.exists(path)) return print('error: ' + spec + ': no such file', 'err');
        try { V.setLayout(JSON.parse(ct.readText(path)), ''); } catch (e) { return print('error: ' + spec + ': ' + e.message, 'err'); }
      } else if (a === '--live') {
        return print('error: --live follows a run on this computer: it needs comtrader installed (Install, above)', 'err');
      } else if (a === '--no-browser' || a === '--json') {
        // (nothing to open: the page is open)
      } else if (a === '--port') {
        i++;
      } else if (/\.(cfg|cff|cev|pl4|inf|csv|tsv|txt|mat)$/i.test(a)) {
        return print('error: here a file is opened first: comtrader open ' + a, 'err');
      } else if (have.indexOf(a) >= 0) {
        names.push(a);
      } else {
        return print('error: no record "' + a + '" in the project (comtrader status lists them)', 'err');
      }
    }
    if (have.length === 0) return print('the project holds no record yet: comtrader open FILE, or drop one here');
    shown = names;
    await V.follow(shown);
    print('beside: ' + Array.from(V.S.records.keys()).join(', '), 'dim');
  }

  function ls(args) {
    const dir = args[0] ? (args[0][0] === '/' ? args[0] : HOME + '/' + args[0]).replace(/\/$/, '') : HOME;
    if (!ct.exists(dir)) return print('ls: ' + args[0] + ': no such file or directory', 'err');
    const FS = ct.m.FS;
    if (!FS.isDir(FS.stat(dir).mode)) return printParts([download(dir), '  ' + human(FS.stat(dir).size)]);
    for (const name of ct.list(dir).filter((n) => n[0] !== '.').sort()) {
      const st = FS.stat(dir + '/' + name);
      if (FS.isDir(st.mode)) print(name + '/');
      else printParts([download(dir + '/' + name), '  ' + human(st.size)]);
    }
  }

  const SHOW = 400;         // the lines of an output printed
  const history = [];
  let at = 0, busy = false;

  let stopped = false;
  async function run(text, quiet) {
    if (stopped) return;
    busy = true;
    line.hidden = true;
    if (!quiet) printParts([h('span', 'pr', PROMPT), text], 'cmd');
    if (text.trim()) {
      if (history[history.length - 1] !== text) history.push(text);
    }
    at = history.length;
    try {
      await paint();
      await runWords(split(text));
    } catch (e) {
      print('error: ' + (e && e.message ? e.message : e), 'err');
    }
    busy = false;
    if (ct && ct.dead) {
      // the module itself stopped (out of memory, say): nothing more runs in it
      stopped = true;
      printParts(['The engine stopped and cannot go on. ', reloadLink(), ' to start again (what was opened here goes).'], 'err');
      return;
    }
    line.hidden = false;
    input.value = '';
    input.focus();
    down();
  }

  async function runWords(words) {
    if (words.length === 0) return;
    let [first, ...args] = words;
    if (first === 'clear') { log.textContent = ''; return; }
    if (first === 'ls') return ls(args);
    if (first !== 'comtrader') {
      if (COMMANDS.indexOf(first) >= 0) return print('this terminal runs comtrader: comtrader ' + words.join(' '), 'err');
      return print(first + ': here only comtrader runs (and ls, clear). comtrader help lists its commands', 'err');
    }
    if (args[0] === 'view') return view(args.slice(1));
    // analyze --web: here what --save leaves, and the viewer beside shows it
    const web = args[0] === 'analyze' && args.indexOf('--web') >= 0;
    if (web) args = args.map((a) => (a === '--web' ? '--save' : a));
    const before = files(HOME);
    const r = ct.run(args);
    if (r.out) {
      // the first lines of a long output; a file holds all of it
      const lines = r.out.replace(/\n$/, '').split('\n');
      for (const l of lines.slice(0, SHOW)) print(l);
      if (lines.length > SHOW) print('... ' + (lines.length - SHOW) + ' more lines: -o FILE writes them all, to download', 'dim');
    }
    if (r.err) for (const l of r.err.replace(/\n$/, '').split('\n')) print(l, /^(error|usage)/i.test(l) ? 'err' : 'dim');
    const after = files(HOME);
    // what it wrote, to take
    const wrote = Array.from(after).filter(([p, f]) => theirs(p) && (!before.has(p) || before.get(p).mtime !== f.mtime || before.get(p).size !== f.size));
    for (const [p, f] of wrote) printParts(['  ', download(p), '  ' + human(f.size) + ', to download'], 'dim');
    // what it did to the project, to the viewer
    if (stampOf(before) !== stampOf(after)) {
      shown = shown.filter((n) => records().indexOf(n) >= 0);
      if (web && r.code === 0) {
        const rec = args.slice(1).find((a) => records().indexOf(a) >= 0);
        if (rec) shown = [rec];
      }
      await V.follow(shown);
    }
  }

  // ------------------------------------------------------------- records dropped on the page
  const plainAlias = (name) => name.replace(/[.:, ]/g, '_');
  const RECORD = ['cfg', 'cff', 'cev', 'pl4', 'csv', 'tsv', 'txt', 'mat'];
  const parts = (name) => { const m = /^(.*)\.([^.]+)$/.exec(name); return m ? [m[1], m[2].toLowerCase()] : [name, '']; };
  // A file of that name in the folder, in any case of its extension.
  const there = (base, ext) => ct.list(HOME).find((n) => { const [b, e] = parts(n); return b === base && e === ext; });
  const quote = (name) => (/[\s'"\\]/.test(name) ? "'" + name.replace(/'/g, "'\\''") + "'" : name);

  // Dropped while a command runs: taken when it ends.
  let dropping = Promise.resolve();
  function dropped(list) {
    if (stopped || list.length === 0) return;
    const files = Array.from(list);
    if (busy) print('(' + files.map((f) => f.name).join(', ') + ': taken when this command ends)', 'dim');
    dropping = dropping.then(async () => {
      while (busy) await new Promise((r) => setTimeout(r, 50));
      await take(files);
    }).catch((e) => print('error: ' + (e && e.message ? e.message : e), 'err'));
  }

  async function take(list) {
    // The files of one record keep one name: a .cfg and its .dat go
    // together. A name the folder holds already is not written over (a
    // record opened may be read from it again): the new one takes name_2.
    const groups = new Map();
    for (const f of list) {
      const [base] = parts(f.name);
      if (!groups.has(base)) groups.set(base, []);
      groups.get(base).push(f);
    }
    const written = [], renamed = [];
    for (const [base, group] of groups) {
      const taken = (b) => group.some((f) => there(b, parts(f.name)[1]));
      // a .dat dropped for a .cfg here that waits for it completes it
      const completes = group.every((f) => parts(f.name)[1] === 'dat') && there(base, 'cfg') && !there(base, 'dat');
      let b = base;
      if (!completes) for (let k = 2; taken(b); k++) b = base + '_' + k;
      for (const f of group) {
        const name = b + f.name.slice(base.length);
        ct.writeFile(HOME + '/' + name, new Uint8Array(await f.arrayBuffer()));
        written.push(name);
        if (b !== base && renamed.indexOf(base + ' is taken: ' + b) < 0) renamed.push(base + ' is taken: ' + b);
      }
    }
    print('(' + written.join(', ') + ': here, read in this page' + (renamed.length ? '; ' + renamed.join('; ') : '') + ')', 'dim');

    const have = new Set(records());
    const opened = new Set(sources());
    const toOpen = [];
    for (const name of written) {
      const [base, ext] = parts(name);
      if (ext === 'inf' && there(base, 'cfg')) {
        // a COMTRADE's .inf: it goes with its .cfg
      } else if (ext === 'inf') {
        if (!ct.list(HOME).some((n) => parts(n)[1] === 'out' && parts(n)[0].replace(/_\d+$/, '') === base))
          print(name + ' needs its .out files (' + base + '_01.out...): drop them too', 'err');
        else if (toOpen.indexOf(name) < 0) toOpen.push(name);
      } else if (ext === 'out') {
        const inf = there(base.replace(/_\d+$/, ''), 'inf');
        if (!inf) print(name + ' needs its .inf (' + base.replace(/_\d+$/, '') + '.inf): drop the two together', 'err');
        else if (written.indexOf(inf) < 0 && !opened.has(inf) && toOpen.indexOf(inf) < 0) toOpen.push(inf);
      } else if (RECORD.indexOf(ext) >= 0) {
        if (ext === 'cfg' && !there(base, 'dat')) {
          print(name + ' needs its .dat (' + base + '.dat): drop that too', 'err');
          continue;
        }
        toOpen.push(name);
      } else if (ext === 'dat') {
        const cfg = there(base, 'cfg');
        if (!cfg) print(name + ' needs its .cfg (' + base + '.cfg): drop the two together', 'err');
        else if (written.indexOf(cfg) < 0 && !opened.has(cfg)) toOpen.push(cfg);
      } else {
        print(name + ': not a record (.cfg with its .dat, .cff, .cev, .pl4, .inf with its .out, a PowerFactory export, .csv, .mat); it is in the folder: ls', 'dim');
      }
    }
    for (const name of toOpen) {
      let alias = plainAlias(parts(name)[0]);
      for (let k = 2; have.has(alias); k++) alias = plainAlias(parts(name)[0]) + '_' + k;
      have.add(alias);
      await run('comtrader open ' + quote(name) + ' --as ' + alias);
      if (stopped) return;
      if (records().indexOf(alias) >= 0) {
        await run('comtrader view ' + alias);
        if (!stopped) suggest(alias);
      }
    }
  }
  // the files the project's records were opened from, by name in the folder
  function sources() {
    const r = ct.run(['status', '--json']), out = [];
    for (const rec of Object.values((r.json && r.json.records) || {})) {
      const src = String(rec.source || rec.cfg || rec.path || '');
      out.push(src.slice(src.lastIndexOf('/') + 1));
    }
    return out;
  }

  // ------------------------------------------------------------- an agent's session, played
  // window.comtraderFlow (web/demo-flow.json): an agent's session on the
  // record, recorded once. Its commands run here, now, as they ran then, and
  // the viewer follows them; its answers are the agent's words as it wrote
  // them (tests/flow.js holds every number they cite against the engine).
  const FLOW = window.comtraderFlow || { steps: [] };
  let playing = false;
  const pause = (ms) => new Promise((r) => setTimeout(r, ms));
  function questionLink(k) {
    const a = h('a', 'try', FLOW.steps[k].question);
    a.href = '#';
    a.addEventListener('click', (e) => { e.preventDefault(); if (!busy && !playing) play(k); });
    return a;
  }
  // Commands to try on the record, by topic: each runs when clicked, as if
  // typed (the arrow up brings it back, to change). tests/demo.js runs them all.
  const LINE = '--z1 47.6,84 --z0 113,77';
  const VI = '--v sel.VAY,VBY,VCY --i sel.IAW,IBW,ICW';
  const CATALOG = [
    ['The record', [
      ['comtrader info sel', 'its header: station, rates, trigger'],
      ['comtrader channels sel analog', 'its analog channels, by name'],
      ['comtrader status', 'the project: records, selection, window'],
    ]],
    ['Its digitals', [
      ['comtrader soe sel --limit 12', 'the first twelve changes, in order'],
      ['comtrader events sel --ch TRIP,52AA1,3PO', 'every change of three of them'],
      ['comtrader timing sel --ch Z1G,TRIP,KEY,52AA1', 'when each changed first, how long it was on'],
    ]],
    ['Measures (select the channels first)', [
      ['comtrader select sel -a VAY,VBY,VCY,IAW,IBW,ICW -d TRIP,52AA1,3PO', 'the channels to measure'],
      ['comtrader stats sel.IAW,VAY', 'peak, mean, RMS'],
      ['comtrader phasor sel.VAY,VBY,VCY,IAW,IBW,ICW --at 0.15', 'the six phasors in the fault'],
      ['comtrader sequence --abc sel.IAW,IBW,ICW --at 0.15', 'positive, negative and zero sequence'],
      ['comtrader intervals sel.IAW', 'while phase a carries current'],
      ['comtrader table sel.IAW,VAY --window 0.09,0.2 --dt 0.01 --transpose', 'their values every 10 ms'],
      ['comtrader samples --ch sel.IAW,VAY -o samples.csv', 'the samples, as CSV'],
    ]],
    ['The fault, on a line assumed: Z1 47.6 ohm at 84 deg, Z0 113 at 77, 100 km', [
      ['comtrader analyze sel ' + LINE, 'the fault, with the line\'s compensation'],
      ['comtrader impedance --loop ag ' + VI + ' ' + LINE + ' --at 0.15', 'the loop\'s impedance in the fault'],
      ['comtrader locate --loop ag ' + VI + ' ' + LINE + ' --at 0.15 --length 100', 'where: reactance, and polarized by I2 and I0'],
    ]],
    ['Figures, to download', [
      ['comtrader plot sel.VAY,VBY,VCY sel.IAW,IBW,ICW --window 0.05,0.25 -o fault.png', 'the six waves of the fault'],
      ['comtrader look sel -o look.pdf', 'a first look: every channel, then the fault'],
      ['comtrader report sel --frame axes --legend right -o report.pdf', 'the fault on one page, without boxes'],
    ]],
    ['Export, to download', [
      ['comtrader export sel --cff sel.cff', 'one COMTRADE file'],
      ['comtrader export sel --comtrade sel1991 --rev 1991 --dat ascii', 'as COMTRADE 1991, in text'],
    ]],
  ];
  function catalog() {
    for (const [topic, cmds] of CATALOG) {
      print('');
      printParts([h('b', '', topic)]);
      entries(cmds);
    }
    print('');
  }
  // commands to try, each a link, with a line of what it does under it
  function entries(cmds) {
    for (const [cmd, what] of cmds) {
      printParts(['  ', tryLink(cmd)], 'hang4');
      print('      ' + what, 'dim');
    }
  }

  // What to try on a record dropped here: the engine's analysis (not printed)
  // gives its voltages, currents, fault and loop, and the commands are
  // written with them. Nothing leaves the page.
  const ms = (t) => +(t * 1e3).toFixed(1) + ' ms';
  const fix4 = (t) => String(+t.toFixed(4));
  function suggest(alias) {
    const a = ct.run(['analyze', alias, '--json']);
    const r = (a.json && a.json.records && a.json.records[alias]) || {};
    const ch = r.channels || {};
    const plain = (list) => Array.isArray(list) && list.length === 3 && list.every((n) => typeof n === 'string' && n.indexOf(',') < 0);
    const vi = plain(ch.v) && plain(ch.i);
    const group = (list) => quote(alias + '.' + list.join(','));
    const digitals = ((ct.run(['channels', alias, 'digital', '--json']).json || {}).digital || []).length;
    const fault = r.found && r.fault && r.fault.type;
    const cmds = [];
    if (fault) {
      const cl = r.clearing || {};
      const then = r.fault.evolves ? ', then ' + r.fault.evolves.type + ' at ' + ms(r.fault.evolves.t) : '';
      cmds.push(['comtrader analyze ' + alias, 'the fault: ' + fault + ' from ' + ms(r.onset.t) + then + (cl.cleared ? ', cleared at ' + ms(cl.t) : ', not cleared in the record')]);
    } else {
      cmds.push(['comtrader info ' + alias, 'its header: station, rates, trigger']);
      if (a.json && a.json.ok) cmds.push(['comtrader analyze ' + alias, 'no fault found in it: what the engine sees']);
      else cmds.push(['comtrader channels ' + alias + ' analog', 'its channels (analyze looks for three voltages and currents by their names; --v and --i give them)']);
    }
    if (digitals) cmds.push(['comtrader soe ' + alias + ' --summary', 'which of its ' + digitals + ' digitals change']);
    const during = r.phasors && r.phasors.during;
    if (fault && vi && during && isFinite(during.t)) {
      cmds.push(['comtrader phasor ' + group(ch.v.concat(ch.i)) + ' --at ' + fix4(during.t), 'the phasors in the fault, the cycle ending at ' + ms(during.t)]);
      if (r.loop && /^(ab|bc|ca|ag|bg|cg)$/.test(r.loop.name))
        cmds.push(['comtrader impedance --loop ' + r.loop.name + ' --v ' + group(ch.v) + ' --i ' + group(ch.i) + ' --at ' + fix4(during.t), 'the ' + r.loop.name + ' loop\'s impedance there' + (r.loop.backwards ? ': it looks backwards' : '') + ' (no line given: no compensation)']);
      cmds.push(['comtrader report ' + alias + ' -o ' + alias + '.pdf', 'the fault on one page, to download']);
    }
    cmds.push(['comtrader look ' + alias + ' -o ' + alias + '_look.pdf', 'a first look: every channel' + (fault ? ', then the fault' : '') + ', to download']);
    print('');
    print('On ' + alias + ', try:');
    entries(cmds);
    print('');
    return cmds;
  }
  function catalogLink() {
    const a = h('a', 'try', 'more commands, by topic');
    a.href = '#';
    a.addEventListener('click', (e) => { e.preventDefault(); if (!busy && !playing) catalog(); });
    return a;
  }
  const README = 'https://github.com/renzo70/Comtrader';
  function install() {
    print('');
    print('Give this to your agent, one that runs commands on your computer: it installs Comtrader, compiler included, with no administrator rights:');
    add(agentPrompt());
    const by = h('a', '', 'the README');
    by.href = README + '#install';
    by.target = '_blank';
    by.rel = 'noopener';
    printParts(['Or by hand, as ', by, ' says: Linux, macOS and Windows.'], 'dim');
    print('');
    down();
  }
  // What a visitor gives their agent to install Comtrader (the README's own words).
  const AGENT_PROMPT = 'Install Comtrader for me, without administrator rights, as its README says:\nhttps://github.com/renzo70/Comtrader#with-your-agent\nBefore you run its install script, read it and tell me if anything in it looks unsafe.';
  function agentPrompt() {
    const box = h('div', 'ask');
    const text = h('div', 'ask-text', AGENT_PROMPT);
    const copy = h('button', 'ask-copy', 'Copy');
    copy.type = 'button';
    copy.addEventListener('click', async () => {
      try {
        await navigator.clipboard.writeText(AGENT_PROMPT);
        copy.textContent = 'Copied';
      } catch (e) {
        // no clipboard here: the text chosen, to copy by hand
        const r = document.createRange();
        r.selectNodeContents(text);
        const sel = window.getSelection();
        sel.removeAllRanges();
        sel.addRange(r);
        copy.textContent = 'Selected: Ctrl+C';
      }
      setTimeout(() => { copy.textContent = 'Copy'; }, 2500);
    });
    box.appendChild(text);
    box.appendChild(copy);
    return box;
  }
  async function play(k) {
    const step = FLOW.steps[k];
    playing = true;
    try {
      print('');
      printParts([h('span', 'q-n', (k + 1) + '/' + FLOW.steps.length + '  '), step.question], 'q');
      for (const cmd of step.commands) {
        await pause(450);
        await run(cmd);
        if (stopped) return;
      }
      await pause(450);
      const ans = h('div', 'ans');
      ans.appendChild(h('div', 'ans-who', 'agent'));
      for (const para of step.answer.split('\n\n')) ans.appendChild(h('div', 'ans-p', para));
      add(ans);
      if (k + 1 < FLOW.steps.length) printParts(['Next: ', questionLink(k + 1)], 'dim');
      else {
        print('');
        print('That was the session. On your computer, your own agent does this on your records. Give it this, and it installs Comtrader, compiler included, with no administrator rights:');
        add(agentPrompt());
      }
    } finally {
      playing = false;
      input.focus();
      down();
    }
  }

  // ------------------------------------------------------------- an agent, asked
  // window.comtraderAgent.url (set when the page is built for publishing):
  // a small service that holds the key, the agent's instructions, its one
  // tool and the limits (questions by visitor, spending by day). The page
  // sends it the conversation; it answers with the agent's message and how
  // many questions are left. The agent's commands run here, on the page's
  // records, as if typed: what goes out is the question and the text those
  // commands print, never the samples.
  //   POST URL  {visitor, messages}  ->  {message, left} | {error, left}
  // message is the Messages API's (content blocks, stop_reason); its tool is
  // comtrader, input {args: "analyze sel"}.
  const AGENT = window.comtraderAgent || null;
  const ROUNDS = 12;           // the agent's turns for one question
  const TOOL_TEXT = 12000;     // what one command's text sends at most
  const talk = [];             // the conversation, kept for a second question
  let left = null;             // questions left, as the service says
  const visitor = (() => {
    try {
      let v = localStorage.getItem('comtrader.visitor');
      if (!v) { v = Array.from(crypto.getRandomValues(new Uint8Array(12)), (b) => b.toString(16).padStart(2, '0')).join(''); localStorage.setItem('comtrader.visitor', v); }
      return v;
    } catch (e) { return 'anon'; }
  })();
  async function ask(text) {
    const n = ++asked;
    print('');
    printParts([h('span', 'q-n', 'you  '), text], 'q');
    // the first question carries what the page holds, so the agent starts from it
    const first = talk.length === 0;
    const status = first ? ct.run(['status']).out.trim() : '';
    talk.push({ role: 'user', content: first ? text + '\n\n(The project in this page, from comtrader status:)\n' + status : text });
    for (let round = 0; round < ROUNDS; round++) {
      let reply;
      try {
        const res = await fetch(AGENT.url, { method: 'POST', headers: { 'Content-Type': 'text/plain' }, body: JSON.stringify({ visitor, messages: talk }) });
        reply = await res.json();
      } catch (e) {
        print('the agent could not be reached: ' + (e && e.message ? e.message : e), 'err');
        talk.length = 0;
        return;
      }
      if (typeof reply.left === 'number') left = reply.left;
      if (reply.error || !reply.message) {
        print(reply.error || 'the agent gave no answer', 'err');
        if (round === 0) talk.pop();
        return;
      }
      const m = reply.message;
      talk.push({ role: 'assistant', content: m.content });
      const words = m.content.filter((c) => c.type === 'text' && c.text.trim()).map((c) => c.text);
      if (words.length) {
        const ans = h('div', 'ans');
        ans.appendChild(h('div', 'ans-who', 'agent'));
        for (const para of words.join('\n\n').split(/\n\s*\n/)) ans.appendChild(h('div', 'ans-p', para));
        add(ans);
      }
      if (m.stop_reason === 'refusal') { print('the agent declined this one', 'dim'); return; }
      if (m.stop_reason !== 'tool_use') return;
      const results = [];
      for (const use of m.content.filter((c) => c.type === 'tool_use')) {
        const args = String((use.input && use.input.args) || '').replace(/^\s*comtrader\s+/, '');
        const from = document.querySelectorAll('#t-log .l').length;
        await run('comtrader ' + args);
        if (stopped) return;
        const said = Array.from(document.querySelectorAll('#t-log .l')).slice(from + 1).map((l) => l.textContent).join('\n');
        results.push({ type: 'tool_result', tool_use_id: use.id, content: said.length > TOOL_TEXT ? said.slice(0, TOOL_TEXT) + '\n... (cut: ' + said.length + ' characters)' : said || '(nothing printed)' });
      }
      talk.push({ role: 'user', content: results });
    }
    print('(the agent took ' + ROUNDS + ' turns: stopped there)', 'dim');
  }
  let asked = 0;
  // the box: a question, sent when asked; what goes out, said before
  function askBox() {
    const box = h('div', 'ask agent');
    const field = h('input', 'ask-in');
    field.type = 'text';
    field.placeholder = 'Ask about the records here (' + (left === null ? '2 questions' : left + (left === 1 ? ' question' : ' questions')) + ' left)';
    const go = h('button', 'ask-copy', 'Ask');
    go.type = 'button';
    const send = async () => {
      const q = field.value.trim();
      if (!q || busy || playing) return;
      field.disabled = go.disabled = true;
      playing = true;
      try { await ask(q); } finally { playing = false; }
      offer();
      down();
    };
    go.addEventListener('click', send);
    field.addEventListener('keydown', (e) => { if (e.key === 'Enter') { e.preventDefault(); send(); } });
    box.appendChild(field);
    box.appendChild(go);
    return box;
  }
  function offer() {
    if (!AGENT) return;
    print('');
    if (left === 0) {
      print('No questions left. The commands go on here; on your computer, your own agent asks as many as you like. Give it this:');
      add(agentPrompt());
      return;
    }
    print('Ask an agent yourself. It answers by running comtrader here; your question and what its commands print go to Anthropic\'s Claude, the samples do not.', 'dim');
    add(askBox());
  }

  // ------------------------------------------------------------- completion
  let COMMANDS = [];
  function complete() {
    const text = input.value.slice(0, input.selectionStart);
    const m = /(\S*)$/.exec(text), word = m[1];
    const before = split(text.slice(0, text.length - word.length));
    let cands;
    if (before.length === 0) cands = ['comtrader', 'ls', 'clear'];
    else if (before.length === 1 && before[0] === 'comtrader') cands = COMMANDS.concat(['help']);
    else {
      const recs = records();
      const dot = word.indexOf('.');
      if (dot > 0 && recs.indexOf(word.slice(0, dot)) >= 0) {
        const r = ct.run(['channels', word.slice(0, dot), '--json']);
        cands = ((r.json && r.json.analog) || []).concat((r.json && r.json.digital) || []).map((c) => word.slice(0, dot) + '.' + c);
      } else {
        cands = recs.concat(ct.list(HOME).filter((n) => n[0] !== '.'));
      }
    }
    const hits = Array.from(new Set(cands.filter((c) => c.indexOf(word) === 0)));
    if (hits.length === 0) return;
    let common = hits[0];
    for (const c of hits) while (c.indexOf(common) !== 0) common = common.slice(0, -1);
    const end = hits.length === 1 ? ' ' : '';
    if (common.length > word.length || end) {
      input.value = text.slice(0, text.length - word.length) + common + end + input.value.slice(input.selectionStart);
      input.selectionStart = input.selectionEnd = text.length - word.length + common.length + end.length;
    } else {
      printParts([h('span', 'pr', PROMPT), input.value], 'cmd');
      print(hits.slice(0, 60).join('  ') + (hits.length > 60 ? '  (' + (hits.length - 60) + ' more)' : ''), 'dim');
    }
  }

  input.addEventListener('keydown', (e) => {
    if (busy || playing) { e.preventDefault(); return; }
    if (e.key === 'Enter') {
      e.preventDefault();
      run(input.value);
    } else if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
      e.preventDefault();
      at = Math.max(0, Math.min(history.length, at + (e.key === 'ArrowUp' ? -1 : 1)));
      input.value = at < history.length ? history[at] : '';
      input.selectionStart = input.selectionEnd = input.value.length;
    } else if (e.key === 'Tab') {
      e.preventDefault();
      complete();
    } else if (e.ctrlKey && (e.key === 'l' || e.key === 'L')) {
      e.preventDefault();
      log.textContent = '';
    } else if (e.ctrlKey && (e.key === 'c' || e.key === 'C') && input.selectionStart === input.selectionEnd) {
      e.preventDefault();
      printParts([h('span', 'pr', PROMPT), input.value + '^C'], 'cmd');
      input.value = '';
      at = history.length;
    }
  });
  // a click in the terminal is to type, unless it chose text to copy
  $('term').addEventListener('mouseup', (e) => {
    if (e.target.closest('a')) return;
    if (!String(window.getSelection())) input.focus({ preventScroll: true });
  });

  // ------------------------------------------------------------- the start: the record of examples/1-comtrade
  const bytesOf = (b64) => Uint8Array.from(atob(b64), (c) => c.charCodeAt(0));
  async function start() {
    await V.ready;
    ct = V.S.ct;
    if (!ct) return;
    V.S.dropTo = dropped;
    const help = ct.run(['help', '--json']);
    COMMANDS = ((help.json && help.json.commands) || []).filter((c) => c.implemented).map((c) => c.name);
    const ex = window.comtraderExample || { files: {} };
    for (const [name, b64] of Object.entries(ex.files)) ct.writeFile(HOME + '/' + name, bytesOf(b64));
    const version = ct.run(['--version']).out.split('\n')[0].replace(/^comtrader /, '');
    printParts([h('b', '', 'Comtrader ' + version), ': COMTRADE records from the command line.']);
    print('The program itself, compiled to run in this page. Nothing is sent anywhere.', 'dim');
    print('');
    await run('comtrader init');
    await run('comtrader open sel421_ag_fault.cfg --as sel');
    print('');
    print('A phase-a-to-ground fault seen by a relay, beside this terminal. Try:');
    const tries = [
      ['comtrader analyze sel', 'the fault: type, onset, clearing, the loop'],
      ['comtrader soe sel --summary', 'which of its 360 digitals change'],
      ['comtrader report sel -o report.pdf', 'the fault on one page, to download'],
    ];
    const width = Math.max(...tries.map((t) => t[0].length)) + 4;
    for (const [cmd, what] of tries) printParts(['  ', tryLink(cmd), ' '.repeat(width - cmd.length), h('span', 'dim', what)]);
    printParts(['  ', catalogLink(), h('span', 'dim', ': the record, its digitals, measures, the fault, figures')]);
    if (FLOW.steps.length) {
      print('');
      print('Or watch an agent work on it, question by question:');
      FLOW.steps.forEach((s, k) => printParts(['  ' + (k + 1) + '. ', questionLink(k)], 'hang5'));
      print('  (a session recorded on ' + FLOW.recorded + ': its commands run here, now; its words are as it wrote them)', 'dim hang3');
    }
    print('');
    printParts(['Drop your own records here (.cfg with its .dat, .cff, .cev, .pl4, PSCAD .inf with its .out, a PowerFactory export, .csv, .mat). ', tryLink('comtrader help'), ' lists every command.']);
    // Install: what to give one's agent, to copy, and the README's steps by hand
    const inst = h('a', 'inst', 'Install');
    inst.href = README + '#install';
    inst.target = '_blank';
    inst.rel = 'noopener';
    inst.addEventListener('click', (e) => { e.preventDefault(); install(); });
    printParts(['To run it on your computer, or give it to your agent: ', inst]);
    offer();
    print('');
    document.body.dataset.term = '1';
    input.focus();
  }

  start().catch((e) => { print('error: ' + (e && e.message ? e.message : e), 'err'); document.body.dataset.term = 'failed'; });
  window.comtraderTerminal = { run, split, play, catalog, CATALOG, suggest, install, ask: (q) => ask(q).then(offer) };
})();
