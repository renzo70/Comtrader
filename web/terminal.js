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
  function print(text, cls) {
    log.appendChild(h('div', 'l' + (cls ? ' ' + cls : ''), text));
    down();
  }
  // a line made of parts: strings, or elements
  function printParts(parts, cls) {
    const d = h('div', 'l' + (cls ? ' ' + cls : ''));
    for (const p of parts) d.appendChild(typeof p === 'string' ? document.createTextNode(p) : p);
    log.appendChild(d);
    down();
    return d;
  }
  // a command that runs when clicked, as if typed
  function tryLink(cmd) {
    const a = h('a', 'try', cmd);
    a.href = '#';
    a.addEventListener('click', (e) => { e.preventDefault(); if (!busy) run(cmd); });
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
  const stampOf = (m) => Array.from(m, ([p, f]) => p + ':' + f.size + ':' + f.mtime).sort().join('\n');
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
      } else if (/\.(cfg|cff|cev|pl4)$/i.test(a)) {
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

  const history = [];
  let at = 0, busy = false;

  async function run(text, quiet) {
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
    line.hidden = false;
    input.value = '';
    input.focus();
    down();
  }

  async function runWords(words) {
    if (words.length === 0) return;
    const [first, ...args] = words;
    if (first === 'clear') { log.textContent = ''; return; }
    if (first === 'ls') return ls(args);
    if (first !== 'comtrader') {
      if (COMMANDS.indexOf(first) >= 0) return print('this terminal runs comtrader: comtrader ' + words.join(' '), 'err');
      return print(first + ': here only comtrader runs (and ls, clear). comtrader help lists its commands', 'err');
    }
    if (args[0] === 'view') return view(args.slice(1));
    const before = files(HOME);
    const r = ct.run(args);
    if (r.out) for (const l of r.out.replace(/\n$/, '').split('\n')) print(l);
    if (r.err) for (const l of r.err.replace(/\n$/, '').split('\n')) print(l, /^(error|usage)/i.test(l) ? 'err' : 'dim');
    const after = files(HOME);
    // what it wrote, to take
    const wrote = Array.from(after).filter(([p, f]) => theirs(p) && (!before.has(p) || before.get(p).mtime !== f.mtime || before.get(p).size !== f.size));
    for (const [p, f] of wrote) printParts(['  ', download(p), '  ' + human(f.size) + ', to download'], 'dim');
    // what it did to the project, to the viewer
    if (stampOf(before) !== stampOf(after)) {
      shown = shown.filter((n) => records().indexOf(n) >= 0);
      await V.follow(shown);
    }
  }

  // ------------------------------------------------------------- records dropped on the page
  const plainAlias = (name) => name.replace(/[.:, ]/g, '_');
  async function dropped(list) {
    if (busy || list.length === 0) return;
    const names = [];
    for (const f of list) {
      ct.writeFile(HOME + '/' + f.name, new Uint8Array(await f.arrayBuffer()));
      names.push(f.name);
    }
    print('(' + names.join(', ') + ': here, read in this page)', 'dim');
    const lower = new Set(names.map((n) => n.toLowerCase()));
    const have = new Set(records());
    for (const name of names) {
      const m = /^(.*)\.([^.]+)$/.exec(name), ext = m ? m[2].toLowerCase() : '';
      if (['cfg', 'cff', 'cev', 'pl4'].indexOf(ext) < 0) continue;
      if (ext === 'cfg' && !lower.has(m[1].toLowerCase() + '.dat') && !ct.exists(HOME + '/' + m[1] + '.dat') && !ct.exists(HOME + '/' + m[1] + '.DAT')) {
        print(name + ' needs its .dat: drop the two together', 'err');
        continue;
      }
      let alias = plainAlias(m[1]);
      for (let k = 2; have.has(alias); k++) alias = plainAlias(m[1]) + '_' + k;
      have.add(alias);
      const q = /[\s'"\\]/.test(name) ? "'" + name.replace(/'/g, "'\\''") + "'" : name;
      await run('comtrader open ' + q + ' --as ' + alias);
      if (records().indexOf(alias) >= 0) await run('comtrader view ' + alias);
    }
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
    if (busy) { e.preventDefault(); return; }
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
    print('');
    printParts(['Drop your own records here (.cfg with its .dat, .cff, .cev, .pl4). ', tryLink('comtrader help'), ' lists every command.']);
    const inst = h('a', 'inst', 'Install');
    inst.href = 'https://github.com/renzo70/Comtrader#install';
    inst.target = '_blank';
    inst.rel = 'noopener';
    printParts(['To run it on your computer, or give it to your agent: ', inst]);
    print('');
    document.body.dataset.term = '1';
    input.focus();
  }

  start().catch((e) => { print('error: ' + (e && e.message ? e.message : e), 'err'); document.body.dataset.term = 'failed'; });
  window.comtraderTerminal = { run, split };
})();
