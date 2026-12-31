// Comtrader's viewer: the records of a project, drawn, with a cursor that
// reads them. It never changes the project: what is found here with the
// cursor is measured with the commands, and the page says which.
//
// The engine (engine.js, the commands and the library in WebAssembly) holds
// the records and answers; this file draws and listens. Records come from
// files dropped on the page, or from the program that serves it
// (`comtrader view`: the project's own files, kept up to date).
(function () {
  'use strict';

  // ------------------------------------------------------------- helpers
  const $ = (id) => document.getElementById(id);

  // An element: h('div', {class: 'x', text: 'y', onclick: f}, child, ...).
  // Names and values from a record always go in as text, never as markup.
  function h(tag, attrs, ...kids) {
    const e = document.createElement(tag);
    for (const [k, v] of Object.entries(attrs || {})) {
      if (v === undefined || v === null || v === false) continue;
      if (k === 'text') e.textContent = v;
      else if (k === 'class') e.className = v;
      else if (k === 'style') e.style.cssText = v;
      else if (k.slice(0, 2) === 'on') e.addEventListener(k.slice(2), v);
      else e.setAttribute(k, v === true ? '' : v);
    }
    for (const kid of kids) {
      if (kid === undefined || kid === null || kid === false) continue;
      e.appendChild(typeof kid === 'string' ? document.createTextNode(kid) : kid);
    }
    return e;
  }

  // A number in four significant figures, without an exponent where one is not needed.
  function sig(v, n) {
    if (v === undefined || v === null || Number.isNaN(v)) return '';
    if (v === 0) return '0';
    const a = Math.abs(v);
    if (a >= 1e6 || a < 1e-3) return v.toExponential((n || 4) - 1);
    const digits = Math.max(0, (n || 4) - 1 - Math.floor(Math.log10(a)));
    return v.toFixed(Math.min(digits, 6));
  }

  // A long time (a run that has been going for hours) reads as a clock: h:mm:ss.
  const LONG = 1000;
  const fmtClock = (t, digits) => {
    const scale = Math.pow(10, digits), units = Math.round(Math.abs(t) * scale);
    const frac = units % scale, sec = (units - frac) / scale;
    const two = (v) => String(v).padStart(2, '0');
    return (t < 0 ? '-' : '') + Math.floor(sec / 3600) + ':' + two(Math.floor(sec % 3600 / 60)) + ':' + two(sec % 60) +
      (digits ? '.' + String(frac).padStart(digits, '0') : '');
  };
  const fmtTime = (t) => (Math.abs(t) >= LONG ? fmtClock(t, 4) : t.toFixed(4) + ' s');
  // The pointer's time: of the record, or while a run goes, from the sweep's instant.
  const fmtAt = (t) => {
    const L = S.live;
    if (!L || !L.running || !L.info || !L.size) return fmtTime(t);
    const d = t - L.tref, ms = Math.abs(d) < 2;
    return (d > 0 ? '+' : d < 0 ? '\u2212' : '') + Math.abs(ms ? d * 1e3 : d).toFixed(ms ? 3 : 4) + (ms ? ' ms' : ' s') + (L.sweep === 'trig' ? ' from the trigger' : ' from now');
  };
  // A number as it is, without the zeros that say nothing: 50, 2000, 15625.5
  const plain = (v) => String(Number(Number(v).toPrecision(7)));
  // The time bases a record names (DESIGN 21), the longest step first: its
  // "clocks", or none when it has the one time of a record of one rate.
  const clocksOf = (meta) => (meta && meta.clocks && typeof meta.clocks === 'object'
    ? Object.entries(meta.clocks).map(([name, c]) => ({ name, start: c.start || 0, step: c.step, samples: c.samples }))
      .filter((c) => c.step > 0).sort((a, b) => b.step - a.step)
    : []);

  // ------------------------------------------------------------- state
  const S = {
    ct: null,          // the engine
    served: null,      // {k, manifest, cache} when a program serves the page
    records: new Map(),// name -> record (see loadRecord)
    panels: [],        // what is drawn (buildPanels)
    extent: null,      // [t0, t1] of everything shown
    view: null,        // [t0, t1] on screen
    hover: null,       // time under the pointer
    A: null, B: null,  // the cursors
    autoY: false,
    rms: false,        // under each panel of voltages or currents, the RMS of a cycle
    meas: { phasors: false, sequences: false },   // and the phasors' magnitudes and angles; the sequences'
    calcs: new Set(),  // and the calculations the page was built with that are asked for, by name

    tab: '',           // the page shown: '' all, '=' the figure given (--spec), '+N' a tab made here, else a page's name
    tabShown: new Map(), // tab + record -> what was chosen on it
    mine: [],          // the tabs made here: [{id: '+N', name}], in their order; the page's only, never the project's
    nextTab: 1,
    axesEdit: false,   // the side's channels as the table of the axes ("Axes")
    axnum: false,
    held: new Map(),   // the scales set by hand: a panel's key -> [lo, hi]
    colors: null,
    geom: null,        // the last layout
    freq: new Map(),   // record -> the frequency given here, for one that does not say its own
    phasors: null,     // {t, ref, values} of the cycle to cursor A
    span: null,        // {a, b, values} of the stretch between the cursors: what `stats --window` says of it
    dirty: true,
    nextIn: 1,
    dropTo: null,      // a page that holds the viewer and takes the files dropped on it (the demonstrator's terminal)
  };

  function status(text, bad) {
    const s = $('status');
    s.textContent = text || '';
    s.className = bad ? 'bad' : '';
  }

  // ------------------------------------------------------------- records
  const inSet = (set, ch) => set.indexOf(ch);

  // The analyses of a record kept in the project (findings.jsonl: `analyze
  // --save`, `capture`), as the flags that give each again: of the same
  // channels, the last one kept.
  function savedAnalyses(name) {
    const ct = S.ct, path = ct.m.FS.cwd() + '/findings.jsonl', found = new Map();
    if (!ct.exists(path)) return [];
    for (const line of ct.readText(path).split('\n')) {
      let f = null;
      try { f = JSON.parse(line); } catch (e) { continue; }   // (not an entry, or one being written)
      if (!f || f.subject !== name || f.source !== 'comtrader analyze' || !Array.isArray(f.args)) continue;
      const args = f.args.map(String);
      const key = ['--v', '--i', '--window'].map((n) => (args.indexOf(n) < 0 ? '' : args[args.indexOf(n) + 1])).join(' ');
      found.delete(key);
      found.set(key, { id: String(f.id || ''), args });
    }
    return Array.from(found.values());
  }
  // The place an analysis is of, from the names of its channels: what its
  // three voltages have in common (grid.B2A.v, grid.B2B.v, ...: grid.B2), or
  // its first current.
  function placeOf(a) {
    const of = (a && a.channels) || {}, v = of.v || [];
    let n = 0;
    while (v.length === 3 && n < v[0].length && v[1][n] === v[0][n] && v[2][n] === v[0][n]) n++;
    return (v.length === 3 && v[0].slice(0, n).replace(/[^A-Za-z0-9]+$/, '')) || (of.i && of.i[0]) || v[0] || '';
  }

  // What the page knows of a record, asked of the engine once.
  // The converter's leg a digital is a switch of, or undefined: it is drawn
  // as a modulation, not among the contacts.
  const legOf = (rec, ch) => rec.pwm.find((l) => l.up === ch || l.dn === ch);
  function loadRecord(name) {
    const ct = S.ct;
    const root = ct.m.FS.cwd();
    const meta = JSON.parse(ct.readText(root + '/.comtrader/signals/' + name + '/meta.json'));
    const chans = ct.ask(['channels', name]);
    const rec = {
      name, meta,
      analog: chans.analog || [],
      digital: chans.digital || [],
      units: {},
      f0: meta.line_frequency || 0,
      events: {}, analysis: null, analyses: [], sets: [], cols: new Map(),
      shownA: new Set(), shownD: new Set(), pwm: [], shownP: new Set(), t0: 0, t1: 0, said: '',
    };
    for (const ch of rec.analog) rec.units[ch] = (meta.analog && meta.analog[ch] && meta.analog[ch].unit) || '';
    if (rec.digital.length > 0) {
      try { const ev = ct.ask(['events', name]); rec.events = ev.channels || {}; rec.pwm = ev.pwm || []; } catch (e) { rec.said = e.message; }
    }
    // the fault, if the record holds one: its channels are the first shown
    const given = S.freq.get(name) ? ['--freq', String(S.freq.get(name))] : [];
    rec.freqArgs = given;
    if (S.freq.get(name)) rec.f0 = S.freq.get(name);
    // those kept in the project, or the one its channels' names give
    const saved = savedAnalyses(name);
    for (const { id, args } of saved.length > 0 ? saved : [{ id: '', args: [] }]) {
      const all = args.concat(args.indexOf('--freq') < 0 ? given : []);
      const an = ct.run(['analyze', name, '--json'].concat(all));
      if (an.json && an.json.ok && an.json.records && an.json.records[name]) {
        const r = an.json.records[name];
        rec.analyses.push({ id, args: all, a: r, place: placeOf(r), text: ct.run(['analyze', name].concat(all)).out });
      } else {
        rec.said = (an.json && an.json.error) || an.err || rec.said;
      }
    }
    if (rec.analyses.length > 0) rec.analysis = rec.analyses[0].a;
    // its frequency, as the analysis measured it on the signals
    if (!rec.f0 && rec.analysis) rec.f0 = rec.analysis.frequency || 0;
    const a = rec.analysis;
    if (a && a.frequency) rec.f0 = a.frequency;
    const addSet = (kind, ch, main) => {
      const had = rec.sets.find((s) => s.ch.some((c) => ch.indexOf(c) >= 0));
      if (!had) rec.sets.push({ kind, ch, main });
    };
    for (const { a: r } of rec.analyses)
      for (const kind of ['v', 'i']) if (r.channels && r.channels[kind]) addSet(kind, r.channels[kind], true);
    for (const { a: r } of rec.analyses)
      for (const kind of ['v', 'i'])
        for (const ch of (r.channels && r.channels.other && r.channels.other[kind]) || []) addSet(kind, ch, false);
    // shown at first: the fault's voltages and currents, or the first channels of the record
    const first = rec.sets.filter((s) => s.main);
    if (first.length > 0) for (const s of first) for (const ch of s.ch) if (rec.analog.indexOf(ch) >= 0) rec.shownA.add(ch);
    if (rec.shownA.size === 0) for (const ch of rec.analog.slice(0, 6)) rec.shownA.add(ch);
    // the digitals that change, the ones the analysis names first
    const named = a && a.digitals ? a.digitals.map((d) => d.name) : [];
    rec.changing = Object.keys(rec.events).filter((n) => rec.events[n].transitions.length > 0 && !legOf(rec, n));
    rec.changing.sort((p, q) => {
      const ip = named.indexOf(p), iq = named.indexOf(q);
      if ((ip >= 0) !== (iq >= 0)) return ip >= 0 ? -1 : 1;
      if (ip >= 0 && ip !== iq) return ip - iq;
      return rec.events[p].transitions[0][0] - rec.events[q].transitions[0][0];
    });
    for (const n of rec.changing.slice(0, 8)) rec.shownD.add(n);
    for (const l of rec.pwm.slice(0, 6)) rec.shownP.add(l.name);
    const from = S.live && S.live.rec;
    if (from && from.name === name && rec.pwm.length === 0) {      // a stretch of a live run: the legs it had
      rec.pwm = from.pwm;
      rec.shownP = new Set(from.shownP);
    }
    rec.first = { a: new Set(rec.shownA), d: new Set(rec.shownD), p: new Set(rec.shownP) };
    tabShow(rec);
    // its stretch of time, from a channel (or, with none, from the header)
    let t0 = Infinity, t1 = -Infinity;
    for (const ch of rec.shownA) {
      try {
        const c = column(rec, ch);
        t0 = Math.min(t0, c.start);
        t1 = Math.max(t1, c.start + (c.size - 1) / c.rate);
      } catch (e) { rec.said = e.message; rec.shownA.delete(ch); }
    }
    // (a record of several clocks: what all of them cover, whichever is shown)
    for (const c of clocksOf(meta)) {
      if (!(c.samples > 0 && c.step > 0)) continue;
      t0 = Math.min(t0, c.start || 0);
      t1 = Math.max(t1, (c.start || 0) + (c.samples - 1) * c.step);
    }
    if (!(t1 > t0)) { t0 = 0; t1 = meta.duration || 1; }
    rec.t0 = t0;
    rec.t1 = t1;
    S.records.set(name, rec);     // (a record read again keeps its place among the others)
    return rec;
  }

  function column(rec, ch) {
    let c = rec.cols.get(ch);
    if (!c) {
      c = S.ct.column(rec.name, ch);
      rec.cols.set(ch, c);
    }
    return c;
  }

  // The RMS of the cycle that ends at each sample of a channel, as a column
  // of its own: the engine's (what a figure's "transform": "rms" draws), made
  // once for a record, kept up as the frames come for a run. Null when the
  // record's frequency is not known; throws when it is shorter than a cycle.
  function rmsColumn(rec, ch) {
    const src = column(rec, ch);
    const cycle = rec.f0 > 0 ? Math.round(src.rate / rec.f0) : 0;
    if (cycle < 2) return null;
    if (rec.live) {
      const L = S.live;
      let d = L.rms.get(ch);
      if (d && (d.cycle !== cycle || d.src !== src)) { S.ct.freeColumn(d); d = null; }
      if (!d) {
        d = S.ct.liveColumn(L.cap, src.rate, ch, src.unit);
        d.src = src;
        d.cycle = cycle;
        L.rms.set(ch, d);
        liveRmsFill(d, 0, src.size);
      }
      return d;
    }
    const key = 'rms\n' + cycle + '\n' + ch;
    let c = rec.cols.get(key);
    if (!c) {
      c = S.ct.rms(src, cycle);
      rec.cols.set(key, c);
    }
    return c;
  }

  // A column measured from a record's channels, sample by sample: the
  // phasor of the cycle that ends there, as `phasor --series` measures it.
  // kind: mag, ang (of one channel), m1, m2, m0, a1, a2, a0 (of the positive,
  // negative and zero sequence of three); the angles, from channel `ref`.
  // The engine's: made once for a record, kept up as the frames come for a
  // run. Null when the record's frequency is not known.
  const KIND = { mag: 0, ang: 1, m1: 2, m2: 3, m0: 4, a1: 5, a2: 6, a0: 7 };
  function madeColumn(rec, kind, chs, ref) {
    const a = column(rec, chs[0]);
    if (!(rec.f0 > 0) || Math.round(a.rate / rec.f0) < 2) return null;
    const angle = kind === 'ang' || kind[0] === 'a';
    const what = { kind: KIND[kind], a, b: chs.length === 3 ? column(rec, chs[1]) : null, c: chs.length === 3 ? column(rec, chs[2]) : null, ref: angle ? column(rec, ref) : null };
    const key = 'made\n' + kind + '\n' + rec.f0 + '\n' + chs.join('\n') + '\n\n' + (angle ? ref : '');
    const unit = angle ? '°' : a.unit;
    if (rec.live) {
      const L = S.live;
      let d = L.made.get(key);
      if (d && d.src !== a) { S.ct.freeColumn(d); d = null; }
      if (!d) {
        d = S.ct.liveColumn(L.cap, a.rate, key, unit);
        Object.assign(d, { what, f0: rec.f0, src: a, angle });
        L.made.set(key, d);
        liveMadeFill(d, 0, a.size);
      }
      return d;
    }
    let c = rec.cols.get(key);
    if (!c) {
      c = Object.assign(S.ct.measured(what, rec.f0), { channel: key, unit });
      rec.cols.set(key, c);
    }
    return c;
  }
  // The columns a calculation of the page's (S.ct.calcs(), calcs/) gives
  // from channels of a record, one for each of its outputs: made once for a
  // record; for a run, begun on what it holds and kept up as the frames come
  // (what the calculation remembers is the run so far).
  function calcColumns(rec, which, chs) {
    const calc = S.ct.calcs()[which], src = chs.map((ch) => column(rec, ch)), f0 = rec.f0 > 0 ? rec.f0 : 0;
    const key = 'calc\n' + calc.name + '\n' + f0 + '\n' + chs.join('\n');
    const named = (c, k) => Object.assign(c, { channel: key + '\n#' + k, unit: calc.outputs[k].unit });
    if (rec.live) {
      const L = S.live;
      let g = L.calcs.get(key);
      if (g && g.src.some((c, k) => c !== src[k])) { liveCalcDrop(g); g = null; }
      if (!g) {
        g = { which, f0, src, cols: calc.outputs.map((o, k) => named(S.ct.liveColumn(L.cap, src[0].rate, '', ''), k)), handle: S.ct.liveCalc(which, src[0].rate, f0) };
        L.calcs.set(key, g);
        liveCalcFill(g, 0, src[0].size);
      }
      return g.cols;
    }
    let cols = rec.cols.get(key);
    if (!cols) {
      cols = S.ct.calc(which, src, f0).map(named);
      rec.cols.set(key, cols);
    }
    return cols;
  }
  // The name of a sequence of three channels: theirs, with 1, 2 or 0 where
  // they differ (BUS1.a.v, BUS1.b.v, BUS1.c.v: BUS1.1.v; VA, VB, VC: V1).
  function seqName(ch, digit) {
    const [x, y, z] = ch, n = Math.min(x.length, y.length, z.length);
    let a = 0, e = 0;
    while (a < n && x[a] === y[a] && x[a] === z[a]) a++;
    while (e < n - a && x[x.length - 1 - e] === y[y.length - 1 - e] && x[x.length - 1 - e] === z[z.length - 1 - e]) e++;
    return x.slice(0, a) + digit + x.slice(x.length - e);
  }

  // A column's samples come from the engine, or, for a live run, from the
  // page's own memory (see "a live run").
  const envOf = (col, t0, t1, n) => S.ct.envelope(col, t0, t1, n).data;
  const samplesOf = (col, i0, i1) => (col.live ? col.data.subarray(i0, i1) : S.ct.samples(col, i0, i1));

  // The sample of a column nearest to a time, or NaN outside it.
  function valueAt(col, t) {
    if (t === null || t === undefined) return NaN;
    const i = Math.round((t - col.start) * col.rate);
    if (i < 0 || i >= col.size) return NaN;
    return samplesOf(col, i, i + 1)[0];
  }

  function stateAt(ev, t) {
    if (t === null || t === undefined || !ev) return NaN;
    let s = ev.initial;
    for (const [tt, v] of ev.transitions) {
      if (tt > t) break;
      s = v;
    }
    return s;
  }

  // ------------------------------------------------------------- a layout
  // The spec of a figure (the JSON `comtrader plot --spec` draws, DESIGN §14)
  // lays the page out too: its analog axes are the panels, in its order, with
  // its signals, labels, colours, gains, scales, limits and heights. So a
  // case is looked at here -- a record of it, or its run as it goes -- as it
  // is drawn on paper. A signal with no record ("P.a.v", not "run1.P.a.v")
  // is that channel of every record shown; one of a record that is not shown
  // is taken by its channel alone (a layout made on another record of the
  // case). What only the figure draws (the RMS of a cycle, a phasor, one
  // column against another) stays in the figure. Channels asked for in the
  // side that the layout does not name get their own panels, as without one.
  function setLayout(spec, why) {
    let axes = null, left = 0;
    const num = (v, d) => (typeof v === 'number' && isFinite(v) ? v : d);
    if (spec && Array.isArray(spec.axes) && !(spec.x && (spec.x.column || spec.x.cdf))) {
      axes = [];
      for (const a of spec.axes) {
        const sigs = Array.isArray(a.signals) ? a.signals.filter((g) => g && typeof g.ref === 'string') : [];
        if (a.type === 'digital') { axes.push({ digital: true, signals: sigs.map((g) => ({ ref: g.ref })) }); continue; }
        if (sigs.length === 0 || a.right || sigs.some((g) => g.transform || g.phasor || g.x)) { left++; continue; }
        axes.push({
          title: typeof a.title === 'string' ? a.title : '', ylabel: typeof a.ylabel === 'string' ? a.ylabel : '',
          scale: num(a.scale, 1), weight: Math.min(4, Math.max(0.3, num(a.height, 1))),
          // the limits in the data's units, as plot takes them; the page draws in the unit shown (x scale)
          ylim: Array.isArray(a.ylim) && a.ylim.length >= 2 && a.ylim[1] > a.ylim[0]
            ? [a.ylim[0] * num(a.scale, 1), a.ylim[1] * num(a.scale, 1)].sort((x, y) => x - y) : null,
          signals: sigs.map((g) => ({ ref: g.ref, label: typeof g.label === 'string' ? g.label : '', color: /^#[0-9a-f]{6}$/i.test(g.color || '') ? g.color : '', gain: num(g.gain, 1) })),
        });
      }
      if (!axes.some((a) => !a.digital)) axes = null;
    }
    const key = JSON.stringify(axes);
    if (key === S.layoutKey) return;
    S.layoutKey = key;
    S.spec = axes;
    for (const k of Array.from(S.tabShown.keys())) if (k[0] === '=') S.tabShown.delete(k);
    S.tab = axes ? '=' : S.tab === '=' ? '' : S.tab;
    S.layout = tabLayout();
    for (const rec of S.records.values()) { if (axes) layoutShow(rec); else tabShow(rec); }
    if (S.records.size > 0) refreshAll();
    if (why) status(why, true);
    else if (spec && !axes) status('the layout given has no axis of waveforms: the page lays itself out', true);
    else if (axes) status('laid out as the figure: ' + axes.filter((a) => !a.digital).length + ' axes' + (left ? ' (' + left + ' more only the figure draws)' : ''));
  }
  // The channel of a record a layout's signal names, or null.
  function layoutChannel(rec, ref, list) {
    if (list.indexOf(ref) >= 0) return ref;
    const dot = ref.indexOf('.');
    if (dot <= 0) return null;
    const of = ref.slice(0, dot), ch = ref.slice(dot + 1);
    if (list.indexOf(ch) < 0) return null;
    return of === rec.name || !S.records.has(of) ? ch : null;
  }
  // The channels of a record a layout's signal stands for: the channel it
  // names, or the members of the group it names (P.v: P.a.v, P.b.v, P.c.v,
  // each called by its phase, after the signal's label when it has one).
  function layoutRefs(rec, g, list) {
    const ch = layoutChannel(rec, g.ref, list);
    if (ch !== null) return [{ ch, label: g.label, color: g.color, slot: g.slot || 0 }];
    const groups = (rec.meta && rec.meta.groups) || {};
    let name = g.ref;
    if (!groups[name]) {
      const dot = g.ref.indexOf('.');
      const of = dot > 0 ? g.ref.slice(0, dot) : '';
      name = of === rec.name || (of && !S.records.has(of)) ? g.ref.slice(dot + 1) : '';
    }
    const grp = groups[name];
    if (!grp || !grp.channels) return [];
    const ac3 = grp.set === 'ac3';
    return Object.keys(grp.channels).map((m, i) => ({ ch: grp.channels[m], m, i }))
      .filter((x) => list.indexOf(x.ch) >= 0)
      .map((x) => {
        const phase = ac3 ? x.m.toUpperCase() : x.m;
        return { ch: x.ch, label: g.label ? g.label + ' ' + phase : phase, color: g.color, slot: ac3 && !g.color ? x.i + 1 : 0 };
      });
  }
  // ------------------------------------------------------------- the pages of a case
  // A run of CTP says what is looked at together (meta.json's `pages`, a
  // `record NAME { }` of the case): each page is a tab over the waveforms,
  // after one with all the run records. A tab is a layout as a figure's is;
  // it keeps what is chosen on it, and the time, the cursors and the zoom
  // stay as one goes from one to another. A record without pages has no tabs.
  const MANY = 48;                         // channels the first tab shows at most: the side has the rest
  function pagesOf() {
    const pages = new Map();
    for (const rec of S.records.values())
      for (const p of Array.isArray(rec.meta.pages) ? rec.meta.pages : []) {
        if (!p || typeof p.name !== 'string' || !p.name || p.name === '=' || !Array.isArray(p.show)) continue;
        if (!pages.has(p.name)) pages.set(p.name, []);
        const list = pages.get(p.name);
        for (const s of p.show) if (typeof s === 'string' && list.indexOf(s) < 0) list.push(s);
      }
    return pages;
  }
  // A signal that is only ever 0 or 1 (a relay's trip) needs no tall panel.
  function twoState(rec, ch) {
    const st = rec.meta.analog && rec.meta.analog[ch] && rec.meta.analog[ch].stats;
    if (rec.live || rec.units[ch] || !st || !((st.min === 0 || st.min === 1) && (st.max === 0 || st.max === 1))) return false;
    try {
      const col = column(rec, ch);
      for (let i = 0; i < col.size; i += 65536) if (samplesOf(col, i, Math.min(col.size, i + 65536)).some((v) => v !== 0 && v !== 1)) return false;
      return true;
    } catch (e) { return false; }
  }
  function tabLayout() {
    if (S.tab === '=') return S.spec;
    const own = S.mine.find((m) => m.id === S.tab);
    if (own && own.axes) return own.axes;      // arranged here (axisSet)
    const show = S.tab ? pagesOf().get(S.tab) : null;
    if (!show) return null;
    const recs = Array.from(S.records.values()), isDig = (s) => recs.some((r) => r.digital.indexOf(s) >= 0);
    const axes = show.filter((s) => !isDig(s)).map((s) => ({
      title: s, ylabel: '', scale: 1, weight: recs.some((r) => twoState(r, s)) ? 0.35 : 1, ylim: null, signals: [{ ref: s, label: '', color: '', gain: 1 }],
    }));
    axes.push({ digital: true, signals: show.filter(isDig).map((s) => ({ ref: s })) });
    axes.page = true;
    return axes;
  }
  // What a record shows on the tab: what was chosen there, or what it starts with.
  function tabShow(rec) {
    const kept = S.tabShown.get(S.tab + '\n' + rec.name);
    const some = (set, has) => new Set(Array.from(set).filter(has));
    if (kept) {
      rec.shownA = some(kept.a, (c) => rec.analog.indexOf(c) >= 0);
      rec.shownD = some(kept.d, (c) => rec.digital.indexOf(c) >= 0);
      rec.shownP = some(kept.p, (n) => rec.pwm.some((l) => l.name === n));
      return;
    }
    if (S.layout) return layoutShow(rec);
    const first = rec.first || { a: rec.shownA, d: rec.shownD, p: rec.shownP };
    rec.shownA = new Set((rec.meta.pages || []).length ? rec.analog.slice(0, MANY) : first.a);
    rec.shownD = new Set(first.d);
    rec.shownP = new Set(first.p);
  }
  function tabTo(tab) {
    if (tab === S.tab) return;
    for (const rec of S.records.values())
      S.tabShown.set(S.tab + '\n' + rec.name, { a: new Set(rec.shownA), d: new Set(rec.shownD), p: new Set(rec.shownP) });
    S.tab = tab;
    S.layout = tabLayout();
    for (const rec of S.records.values()) tabShow(rec);
    refreshAll();
    $('plotwrap').scrollTop = 0;
  }
  // ---- inside another page (?embed=1: a console beside the run), which may
  // ask for an instant or a signal by name, as an answer of a command gives it
  // The channels a name stands for: one, or a group's; with its case or without.
  function channelsOf(rec, name) {
    const all = rec.analog.concat(rec.digital), g = rec.meta.groups || {};
    const ends = (k) => k === name || k.endsWith('.' + name);
    const one = all.filter(ends);
    if (one.length) return one.slice(0, 1);
    const group = Object.keys(g).find(ends);
    return group ? Object.values(g[group].channels).filter((c) => all.indexOf(c) >= 0) : [];
  }
  const hasSignal = (name) => Array.from(S.records.values()).some((r) => channelsOf(r, name).length > 0);
  function showSignal(name) {
    for (const rec of S.records.values()) {
      const chs = channelsOf(rec, name);
      if (!chs.length) continue;
      for (const c of chs) (rec.analog.indexOf(c) >= 0 ? rec.shownA : rec.shownD).add(c);
      refreshAll();
      return true;
    }
    return false;
  }
  // The cursor at that instant, the run stopped on it. False: it is not held.
  function goTo(t) {
    const L = S.live;
    if (L && L.running) {
      if (!L.rec || t < L.rec.t0 || t > L.rec.t1) return false;
      liveToggle();
    }
    if (!S.view || t < S.extent[0] || t > S.extent[1]) return false;
    const span = S.view[1] - S.view[0];
    S.A = snap(t);
    S.B = null;
    setView(t - 0.3 * span, t + 0.7 * span);
    askPhasors();
    updateReadout();
    return true;
  }
  // ---- the tabs made here: what one chooses to look at together, from one
  // record or from several (a tab of each record is one such). A new tab starts
  // with what is shown; it keeps what is chosen on it, like a page of a case.
  // They live in the page: the project is never written.
  const isMine = (tab) => S.mine.some((m) => m.id === tab);
  function tabNew() {
    const id = '+' + S.nextTab++;
    S.mine.push({ id, name: 'Tab ' + (S.mine.length + 1) });
    for (const rec of S.records.values())
      S.tabShown.set(id + '\n' + rec.name, { a: new Set(rec.shownA), d: new Set(rec.shownD), p: new Set(rec.shownP) });
    tabTo(id);
    tabRename(id);
  }
  function tabClose(id) {
    const at = S.mine.findIndex((m) => m.id === id);
    if (at < 0) return;
    if (S.tab === id) tabTo(at > 0 ? S.mine[at - 1].id : '');
    S.mine.splice(at, 1);
    for (const k of Array.from(S.tabShown.keys())) if (k.startsWith(id + '\n')) S.tabShown.delete(k);
    S.tabsKey = null;
    renderTabs();
    const on = $('tabs').querySelector('[aria-selected="true"]');
    if (on) on.focus();
  }
  // Its name, typed on the tab itself: Enter keeps it, Escape leaves it.
  function tabRename(id) {
    const m = S.mine.find((x) => x.id === id), tab = $('tabs').querySelector('[data-tab="' + id + '"]');
    if (!m || !tab) return;
    const box = h('input', { type: 'text', value: m.name, class: 'tabname', 'aria-label': 'Name of the tab', size: String(Math.max(6, m.name.length)) });
    let done = false;
    const end = (keep) => {
      if (done) return;
      done = true;
      const v = box.value.trim();
      if (keep && v) m.name = v;
      S.tabsKey = null;
      renderTabs();
      const on = $('tabs').querySelector('[data-tab="' + id + '"]');
      if (on) on.focus();
    };
    box.addEventListener('keydown', (e) => {
      e.stopPropagation();
      if (e.key === 'Enter') end(true);
      else if (e.key === 'Escape') end(false);
    });
    box.addEventListener('input', () => { box.size = Math.max(6, box.value.length); });
    box.addEventListener('blur', () => end(true));
    tab.replaceWith(box);
    box.focus();
    box.select();
  }
  function renderTabs() {
    const pages = pagesOf(), bar = $('tabs');
    const some = pages.size > 0 || S.mine.length > 0 || S.records.size > 0;
    const tabs = some ? [['', 'All', pages.size ? 'All that the run records' : 'What the page shows of each record']]
      .concat(Array.from(pages.keys()).map((n) => [n, n, pages.get(n).join(', ')]), S.spec ? [['=', 'Figure', 'The figure given (--spec)']] : [],
        S.mine.map((m) => [m.id, m.name, 'A tab made here: double click to rename it'])) : [];
    const key = JSON.stringify([tabs, S.tab]);
    if (key === S.tabsKey) return;
    S.tabsKey = key;
    const held = bar.contains(document.activeElement);
    bar.hidden = tabs.length === 0;
    bar.textContent = '';
    for (const [tab, text, title] of tabs) {
      const mine = isMine(tab), on = tab === S.tab;
      bar.appendChild(h('button', { type: 'button', role: 'tab', text, title, 'data-tab': tab, 'aria-selected': String(on), 'aria-controls': 'plot', tabindex: on ? '0' : '-1', onclick: () => tabTo(tab), ondblclick: mine ? () => tabRename(tab) : null }));
      if (mine) bar.appendChild(h('button', { type: 'button', class: 'tabx', text: '×', title: 'Close the tab', 'aria-label': 'Close ' + text, tabindex: '-1', onclick: () => tabClose(tab) }));
    }
    if (tabs.length) bar.appendChild(h('button', { type: 'button', class: 'tabnew', text: '+', title: 'A new tab, with what is shown: then choose its channels (Channels)', 'aria-label': 'New tab', onclick: tabNew }));
    if (tabs.length) bar.appendChild(h('button', { type: 'button', class: 'tabsave', text: 'Save layout…', title: 'What is shown, axis by axis, as a figure\'s spec (.json): comtrader plot --spec draws it, and dropped here (or comtrader view --spec) it lays the page out again', onclick: layoutSave }));
    const on = bar.querySelector('[aria-selected="true"]');
    if (on) { on.scrollIntoView({ block: 'nearest', inline: 'nearest' }); if (held) on.focus(); }
  }
  function tabKey(e) {
    if (e.target.getAttribute('role') !== 'tab') return;
    const id = e.target.getAttribute('data-tab');
    if (isMine(id) && (e.key === 'Delete' || e.key === 'F2')) {
      e.preventDefault();
      e.stopPropagation();
      if (e.key === 'Delete') tabClose(id); else tabRename(id);
      return;
    }
    const all = Array.from($('tabs').querySelectorAll('[role="tab"]')), at = all.findIndex((b) => b.getAttribute('aria-selected') === 'true');
    const to = { ArrowLeft: at - 1, ArrowRight: at + 1, Home: 0, End: all.length - 1 }[e.key];
    if (to === undefined) return;
    e.preventDefault();
    e.stopPropagation();
    all[(to + all.length) % all.length].click();
  }

  // What a record shows at first under a layout: what the layout names of it.
  function layoutShow(rec) {
    if (!S.layout) return;
    const a = new Set(), d = new Set(), legs = new Set();
    let digital = false;
    for (const ax of S.layout) {
      if (ax.digital) digital = true;
      for (const g of ax.signals)
        for (const r of layoutRefs(rec, g, ax.digital ? rec.digital : rec.analog)) {
          const leg = ax.digital && legOf(rec, r.ch);
          if (leg) legs.add(leg.name); else (ax.digital ? d : a).add(r.ch);
        }
    }
    if (a.size > 0 || S.layout.page) rec.shownA = a;
    if (digital && !rec.live) { rec.shownD = d; rec.shownP = legs; }
  }

  // ------------------------------------------------------------- axes arranged here
  // The page lays its axes out by itself (a three-phase set an axis, the rest
  // by unit). One may say the axes each signal is drawn on, one or several,
  // and make new ones: "Axes", over the channels in the side, makes of them a
  // table with a column for each axis and a box where a signal is drawn (and
  // a last column for a new axis). What is arranged is a
  // layout as a figure's, kept on a tab of one's own (the first change makes
  // one, from what is shown); "Save layout" writes it as a figure's spec,
  // which `comtrader plot --spec` draws and `comtrader view --spec`, or
  // dropping it here, lays out again. The project is not written.
  const axesShown = () => S.panels.filter((p) => p.kind === 'analog' && !p.made);
  // The numbers of the axes a channel is drawn on (1 the first from the top).
  function axesOf(rec, ch) {
    const on = [];
    axesShown().forEach((p, i) => { if (p.rec === rec && p.traces.some((tr) => tr.ch === ch)) on.push(i + 1); });
    return on;
  }
  // An axis shown, as a layout's: its signals, each with its colour. It is what
  // a change is made on (axisSet) and what is saved (layoutSpec).
  function axisFrom(p) {
    const scale = p.scale || 1;
    return {
      title: p.name || '', ylabel: p.ylabel || '', scale, weight: p.weight || 1, ylim: p.ylim || null,
      signals: p.traces.map((tr) => ({ ref: tr.rec.name + '.' + tr.ch, label: tr.label || '', color: tr.color || '', gain: (tr.k || scale) / scale, slot: tr.slot })),
    };
  }
  const axesNow = () => axesShown().map(axisFrom);
  // The channel drawn on the axis `n` (its number, from the top) or, with
  // `on` false, taken off it; n = 0 is a new axis, the last. A signal may be on
  // several axes; taken off the last one it is on, it is hidden.
  function axisSet(recName, ch, n, on) {
    const rec = S.records.get(recName);
    if (!rec || rec.analog.indexOf(ch) < 0) return false;
    const shown = axesShown(), axes = axesNow(), ref = rec.name + '.' + ch;
    if (n !== 0 && (!shown[n - 1] || shown[n - 1].rec !== rec)) {
      status('an axis holds the signals of one record: ' + ch + ' is of ' + rec.name, true);
      return false;
    }
    const at = (a) => a.signals.findIndex((g) => g.ref === ref);
    const next = new Set(rec.shownA);            // what the record shows, after
    if (on === false) {
      if (n === 0 || at(axes[n - 1]) < 0) return true;
      axes[n - 1].signals.splice(at(axes[n - 1]), 1);
      if (!axes.some((a) => at(a) >= 0)) next.delete(ch);
    } else {
      if (n > 0 && at(axes[n - 1]) >= 0) return true;
      // its colour: the one it is drawn with, or its phase's
      let slot = 0;
      for (const p of shown) for (const tr of p.traces) if (!slot && tr.rec === rec && tr.ch === ch) slot = tr.slot;
      for (const set of rec.sets) if (!slot) slot = inSet(set.ch, ch) + 1;
      const sig = { ref, label: '', color: '', gain: 1, slot };
      if (n > 0) {
        // on an axis that says its unit (a figure's "kV"), a signal of another: the axis says the units of both
        const target = axes[n - 1], first = shown[n - 1].traces[0];
        if (target.ylabel && first && (rec.units[first.ch] || '') !== (rec.units[ch] || '')) {
          for (const g of target.signals) g.gain *= target.scale;
          Object.assign(target, { ylabel: '', scale: 1, ylim: null });
        }
        target.signals.push(sig);
      } else axes.push({ title: '', ylabel: '', scale: 1, weight: 1, ylim: null, signals: [sig] });
      next.add(ch);
    }
    const kept = axes.filter((a) => a.signals.length > 0);
    let m = S.mine.find((x) => x.id === S.tab);
    if (!m) {
      // a tab of one's own, with what is shown: the tab left stays as it was
      m = { id: '+' + S.nextTab++, name: 'Tab ' + (S.mine.length + 1), axes: kept };
      S.mine.push(m);
      for (const r of S.records.values())
        S.tabShown.set(m.id + '\n' + r.name, { a: r === rec ? next : new Set(r.shownA), d: new Set(r.shownD), p: new Set(r.shownP) });
      tabTo(m.id);
      status('arranged on a tab of its own, ' + m.name + ': double click its name to change it');
      return true;
    }
    rec.shownA = next;
    m.axes = kept;
    S.layout = kept;
    refreshAll();
    return true;
  }
  // What is shown as a figure's spec: the axes in their order, each signal by
  // its record and channel, in the colours a figure is drawn with on paper
  // (viewer.css's light series; the first three are the phases').
  const PAPER = ['#c0392b', '#2e86c1', '#239b56', '#f2a600', '#ee7fac', '#f47230', '#6a4ce2', '#17a589'];
  function layoutSpec() {
    const axes = [];
    for (const p of S.panels) {
      if (p.kind === 'digital') {     // a thin axis, a row a channel, as `look` draws them
        axes.push({ type: 'digital', height: 0.12 * (p.rows.length + 1), signals: p.rows.map((n) => ({ ref: p.rec.name + '.' + n, label: n, color: '#222222' })) });
        continue;
      }
      if (p.kind !== 'analog' || p.made) continue;
      const ax = axisFrom(p), a = { type: 'analog' };
      let scale = ax.scale, ylabel = ax.ylabel;
      // the unit as the page shows it (kV from 10 kV, MV from 10 MV), which the figure is told
      const units = new Set(p.traces.map((tr) => tr.rec.units[tr.ch] || ''));
      if (!ylabel && scale === 1 && units.size === 1 && p.unit && p.full) {
        const top = Math.max(Math.abs(p.full[0]), Math.abs(p.full[1]));
        const div = top >= 1e7 ? 1e6 : top >= 1e4 ? 1e3 : 1;
        if (div > 1) { scale = 1 / div; ylabel = (div === 1e6 ? 'M' : 'k') + p.unit; }
      }
      if (ax.title) a.title = ax.title;
      if (ylabel) a.ylabel = ylabel;
      if (scale !== 1) a.scale = scale;
      if (ax.ylim) a.ylim = [ax.ylim[0] / ax.scale, ax.ylim[1] / ax.scale];
      a.height = ax.weight;
      a.signals = ax.signals.map((g) => {
        // on paper: its name and the colour of its place, when the layout says neither
        const out = { ref: g.ref, label: g.label || g.ref.slice(p.rec.name.length + 1), color: g.color || PAPER[(g.slot - 1) % 8] };
        if (Math.abs(g.gain - 1) > 1e-12) out.gain = g.gain;
        return out;
      });
      axes.push(a);
    }
    const own = S.mine.find((m) => m.id === S.tab), spec = {};
    if (own) spec.title = own.name;
    spec.axes = axes;
    return spec;
  }
  function layoutSave() {
    const spec = layoutSpec();
    if (!spec.axes.some((a) => a.type === 'analog')) return status('nothing is shown to lay out', true);
    const own = S.mine.find((m) => m.id === S.tab), first = S.records.values().next().value;
    const stem = ((own && own.name) || (first && first.name) || 'layout').replace(/[^A-Za-z0-9._-]+/g, '_');
    const url = URL.createObjectURL(new Blob([JSON.stringify(spec, null, 2) + '\n'], { type: 'application/json' }));
    const a = h('a', { href: url, download: stem + '.json' });
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
    status('saved ' + stem + '.json: comtrader plot --spec ' + stem + '.json -o FIGURE.pdf draws it; dropped here, it lays the page out again');
  }

  // ------------------------------------------------------------- panels
  // One panel for each three-phase set shown, one for the other channels of
  // each unit (eight to a panel), one for each record's digitals. A channel
  // keeps its colour whatever else is shown: the phase's in a set (a, b, c:
  // the first three), its place among its unit's channels otherwise.
  function buildPanels() {
    const panels = [];
    let t0 = Infinity, t1 = -Infinity;
    for (const rec of S.records.values()) {
      t0 = Math.min(t0, rec.t0);
      t1 = Math.max(t1, rec.t1);
      const done = new Set();
      if (S.layout) {
        // the layout's axes first, in its order
        for (const ax of S.layout) {
          if (ax.digital) continue;
          const traces = [], here = new Set();     // (a signal may be on several axes: once on each)
          ax.signals.forEach((g) => {
            for (const r of layoutRefs(rec, g, rec.analog)) {
              if (!rec.shownA.has(r.ch) || here.has(r.ch)) continue;
              here.add(r.ch);
              done.add(r.ch);
              traces.push({ rec, ch: r.ch, slot: r.slot || traces.length + 1, color: r.color, name: r.label || r.ch, label: r.label, k: g.gain * ax.scale });
            }
          });
          // (signals of two units on one axis, as one puts them: both said)
          const units = Array.from(new Set(traces.map((tr) => rec.units[tr.ch] || ''))).filter(Boolean).join(', ');
          if (traces.length > 0) panels.push({ kind: 'analog', rec, unit: rec.units[traces[0].ch], title: ax.ylabel || units, name: ax.title, ylabel: ax.ylabel, scale: ax.scale, ylim: ax.ylim, weight: ax.weight, traces, key: rec.name + '/' + S.tab + '/axis ' + S.layout.indexOf(ax) });
        }
      }
      for (const set of rec.sets) {
        const traces = [];
        set.ch.forEach((ch, k) => {
          if (!rec.shownA.has(ch) || done.has(ch)) return;
          done.add(ch);
          traces.push({ rec, ch, slot: k + 1 });
        });
        if (traces.length > 0) panels.push({ kind: 'analog', rec, unit: rec.units[traces[0].ch], title: rec.units[traces[0].ch] || '', traces, key: rec.name + '/set ' + set.ch[0] });
      }
      const byUnit = new Map();
      for (const ch of rec.analog) {
        if (rec.sets.some((s) => inSet(s.ch, ch) >= 0) || done.has(ch)) continue;
        const u = rec.units[ch];
        if (!byUnit.has(u)) byUnit.set(u, []);
        byUnit.get(u).push(ch);
      }
      for (const [u, list] of byUnit) {
        for (let at = 0; at < list.length; at += 8) {
          const traces = [];
          list.slice(at, at + 8).forEach((ch, k) => {
            if (rec.shownA.has(ch)) traces.push({ rec, ch, slot: k + 1 });
          });
          if (traces.length > 0) panels.push({ kind: 'analog', rec, unit: u, title: u || '', traces, key: rec.name + '/' + u + ' ' + at });
        }
      }
      // a converter's legs, each converter its panel
      for (const group of new Set(rec.pwm.map((l) => l.group))) {
        const all = rec.pwm.filter((l) => l.group === group);
        for (let at = 0; at < all.length; at += 8) {
          const legs = all.slice(at, at + 8).map((leg, k) => ({ leg, slot: k + 1 })).filter((x) => rec.shownP.has(x.leg.name));
          if (legs.length > 0) panels.push({ kind: 'pwm', rec, title: group, legs });
        }
      }
      const rows = rec.changing.concat(rec.digital.filter((n) => rec.changing.indexOf(n) < 0)).filter((n) => rec.shownD.has(n));
      if (S.layout && S.layout.page) {      // a page's, in its order
        const at = (n) => { const k = S.layout[S.layout.length - 1].signals.findIndex((g) => g.ref === n); return k < 0 ? Infinity : k; };
        rows.sort((a, b) => (at(a) === at(b) ? 0 : at(a) - at(b)));
      }
      if (rows.length > 0) panels.push({ kind: 'digital', rec, title: 'digitals', rows });
    }
    for (const p of panels) {
      if (p.kind !== 'analog') continue;
      p.traces = p.traces.filter((tr) => {
        try { tr.col = column(tr.rec, tr.ch); return true; } catch (e) { status(e.message, true); tr.rec.shownA.delete(tr.ch); return false; }
      });
      p.full = rangeOf(p, t0, t1);
    }
    // What is measured of the voltages and of the currents, in panels of its
    // own under theirs: the RMS of a cycle; the phasors' magnitudes and their
    // angles; the sequences' of each three-phase set. The same channels, in
    // their colours; the magnitudes from zero, the angles from the first
    // voltage shown of the record (or its first channel).
    const calcsOn = S.ct.calcs().map((c, which) => Object.assign({ which }, c)).filter((c) => S.calcs.has(c.name));
    if (S.rms || S.meas.phasors || S.meas.sequences || calcsOn.length > 0) {
      const said = S.rmsSaid;
      S.rmsSaid = '';
      const refOf = new Map();
      for (const p of panels) {
        if (p.kind !== 'analog') continue;
        for (const tr of p.traces) {
          const v = tr.rec.sets.some((x) => x.kind === 'v' && x.ch[0] === tr.ch), had = refOf.get(tr.rec);
          if (!had || (v && !had.v)) refOf.set(tr.rec, { ch: tr.ch, v });
        }
      }
      if (S.live && (S.meas.phasors || S.meas.sequences)) S.ct.liveFresh();
      const noFreq = (rec) => { S.rmsSaid = rec.name + ' does not say its frequency: give it under Channels'; };
      for (let at = panels.length - 1; at >= 0; at--) {
        const p = panels[at];
        if (p.kind !== 'analog' || !/^[kM]?[VA]$/.test(p.unit || '')) continue;
        const under = [];
        const panel = (made, name, traces, more) => {
          if (traces.length === 0) return;
          const r = Object.assign({ kind: 'analog', made, rec: p.rec, unit: p.unit, title: p.title, name, weight: 0.6 * (p.weight || 1), traces, key: p.key + '/' + made }, more);
          r.full = rangeOf(r, t0, t1);
          under.push(r);
        };
        if (S.rms) {
          const traces = [];
          for (const tr of p.traces) {
            let col = null;
            try { col = rmsColumn(tr.rec, tr.ch); } catch (e) { continue; }
            if (!col) { noFreq(tr.rec); continue; }
            traces.push({ rec: tr.rec, ch: tr.ch, slot: tr.slot, color: tr.color, name: tr.name, k: tr.k, col, rms: true, made: 'rms', tag: ' RMS' });
          }
          panel('rms', 'RMS of a cycle', traces, { rms: true, zero: true });
        }
        if (S.meas.phasors) {
          const mag = [], ang = [];
          for (const tr of p.traces) {
            const ref = refOf.get(tr.rec).ch;
            let m = null, a = null;
            try { m = madeColumn(tr.rec, 'mag', [tr.ch]); a = madeColumn(tr.rec, 'ang', [tr.ch], ref); } catch (e) { continue; }
            if (!m || !a) { noFreq(tr.rec); continue; }
            mag.push({ rec: tr.rec, ch: tr.ch, slot: tr.slot, color: tr.color, name: tr.name, k: tr.k, col: m, made: 'mag', tag: ' mag' });
            ang.push({ rec: tr.rec, ch: tr.ch, slot: tr.slot, color: tr.color, name: tr.name, col: a, made: 'ang', tag: ' ang' });
          }
          panel('mag', 'Phasors: magnitude (RMS)', mag, { zero: true });
          panel('ang', 'Phasors: angle from ' + refOf.get(p.rec).ch, ang, { unit: '°', title: '°', ylim: [-200, 200] });
        }
        if (S.meas.sequences) {
          const mag = [], ang = [];
          for (const rec of new Set(p.traces.map((tr) => tr.rec))) {
            for (const set of rec.sets) {
              const of = set.ch.map((ch) => p.traces.find((tr) => tr.rec === rec && tr.ch === ch));
              if (set.ch.length !== 3 || of.some((tr) => !tr)) continue;
              const ref = refOf.get(rec).ch;
              ['1', '2', '0'].forEach((d, i) => {
                let m = null, a = null;
                try { m = madeColumn(rec, 'm' + d, set.ch); a = madeColumn(rec, 'a' + d, set.ch, ref); } catch (e) { return; }
                if (!m || !a) { noFreq(rec); return; }
                const ch = seqName(set.ch, d);
                mag.push({ rec, ch, slot: 4 + i, name: ch, k: of[0].k, col: m, made: 'm' + d, tag: ' mag', angCol: a });
                ang.push({ rec, ch, slot: 4 + i, name: ch, col: a, made: 'a' + d, tag: ' ang' });
              });
            }
          }
          panel('seqmag', 'Sequences: magnitude (RMS)', mag, { zero: true });
          panel('seqang', 'Sequences: angle from ' + refOf.get(p.rec).ch, ang, { unit: '°', title: '°', ylim: [-200, 200] });
        }
        // a calculation of the page's: of each channel when it takes one, of
        // each three-phase set when it takes three; its outputs, a panel to a unit
        for (const calc of calcsOn) {
          const sets = [];      // {rec, chs, label}
          if (calc.inputs.length === 1) for (const tr of p.traces) sets.push({ rec: tr.rec, chs: [tr.ch], label: tr.ch });
          else if (calc.inputs.length === 3) {
            for (const rec of new Set(p.traces.map((tr) => tr.rec))) {
              for (const set of rec.sets) {
                if (set.ch.length !== 3 || set.ch.some((ch) => !p.traces.some((tr) => tr.rec === rec && tr.ch === ch))) continue;
                sets.push({ rec, chs: set.ch, label: seqName(set.ch, '').replace(/([._ -])\1+/g, '$1').replace(/^[._ -]+|[._ -]+$/g, '') || set.ch[0] });
              }
            }
          } else { S.rmsSaid = calc.name + ' takes ' + calc.inputs.length + ' channels: it is asked for on the command line'; continue; }
          const byUnit = new Map();
          let slot = 0;
          for (const g of sets) {
            let cols = null;
            try { cols = calcColumns(g.rec, calc.which, g.chs); } catch (e) { S.rmsSaid = calc.name + ': ' + e.message; continue; }
            calc.outputs.forEach((o, k) => {
              if (!byUnit.has(o.unit)) byUnit.set(o.unit, []);
              const tag = ' ' + (calc.outputs.length === 1 ? calc.name : o.name);
              byUnit.get(o.unit).push({ rec: g.rec, ch: g.label, slot: ++slot, name: g.label + tag, col: cols[k], made: 'calc', tag });
            });
          }
          for (const [unit, traces] of byUnit) panel('calc ' + calc.name + (byUnit.size > 1 ? ' ' + unit : ''), calc.name, traces, { unit, title: unit });
        }
        panels.splice(at + 1, 0, ...under);
      }
      if (S.rmsSaid) status(S.rmsSaid, true); else if (said) status('');
    }
    // (a run's measured columns that nothing shows any more are let go)
    if (S.live && S.live.rms) {
      const used = new Set();
      for (const p of panels) if (p.made && p.rec.live) for (const tr of p.traces) { used.add(tr.col); if (tr.angCol) used.add(tr.angCol); }
      for (const [ch, d] of Array.from(S.live.rms)) if (!used.has(d)) { S.ct.freeColumn(d); S.live.rms.delete(ch); }
      for (const [key, d] of Array.from(S.live.made)) if (!used.has(d)) { S.ct.freeColumn(d); S.live.made.delete(key); }
      for (const [key, g] of Array.from(S.live.calcs)) if (!g.cols.some((c) => used.has(c))) { liveCalcDrop(g); S.live.calcs.delete(key); }
    }
    S.panels = panels.filter((p) => p.kind !== 'analog' || p.traces.length > 0);
    const had = S.extent;
    S.extent = t1 > t0 ? [t0, t1] : [0, 1];
    if (!S.view || !had || had[0] !== S.extent[0] || had[1] !== S.extent[1]) S.view = S.extent.slice();
    document.body.classList.toggle('has', S.records.size > 0);
    if (S.live && S.live.running) liveFollow();
    S.dirty = true;
  }

  // The range a panel needs for a stretch of time: about zero for signals
  // that cross it, with a little air.
  function rangeOf(p, t0, t1) {
    let lo = Infinity, hi = -Infinity;
    for (const tr of p.traces) {
      const e = envOf(tr.col, t0, t1, 1), k = tr.k || 1;
      const a = Math.min(e[0] * k, e[1] * k), b = Math.max(e[0] * k, e[1] * k);
      if (a < lo) lo = a;
      if (b > hi) hi = b;
    }
    return aired(p.zero ? Math.min(lo, 0) : lo, hi);
  }
  function aired(lo, hi) {
    if (!(hi >= lo)) return [-1, 1];
    if (lo < 0 && hi > 0) {
      const m = Math.max(-lo, hi) * 1.08;
      return [-m, m];
    }
    const pad = (hi - lo) * 0.08 || Math.abs(hi) * 0.08 || 1;
    return [lo - pad, hi + pad];
  }

  // ------------------------------------------------------------- drawing
  function readColors() {
    const cs = getComputedStyle(document.body);
    const v = (n) => cs.getPropertyValue(n).trim();
    S.colors = {
      surface: v('--surface-1'), text: v('--text-primary'), text2: v('--text-secondary'),
      grid: v('--grid'), line: v('--line'), digital: v('--digital'), digital2: v('--digital-2'), accent: v('--accent'),
      cursorA: v('--cursor-a'), cursorB: v('--cursor-b'),
      series: [1, 2, 3, 4, 5, 6, 7, 8].map((k) => v('--series-' + k)),
    };
  }
  const colorOf = (slot) => S.colors.series[(slot - 1) % 8];
  // How light a colour is (0 black, 1 white), for #rgb and #rrggbb; -1 if it is written another way.
  function lightOf(c) {
    let m = /^#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/i.exec(c || '');
    if (!m) {
      const t = /^#([0-9a-f])([0-9a-f])([0-9a-f])$/i.exec(c || '');
      if (!t) return -1;
      m = [0, t[1] + t[1], t[2] + t[2], t[3] + t[3]];
    }
    const lin = (h) => { const v = parseInt(h, 16) / 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(m[1]) + 0.7152 * lin(m[2]) + 0.0722 * lin(m[3]);
  }
  // A trace's colour: its place's, or the one its layout gives it -- unless
  // that would not show on this surface (a figure's black on the dark one).
  function strokeOf(tr) {
    if (!tr.color) return colorOf(tr.slot);
    const a = lightOf(tr.color), b = lightOf(S.colors.surface);
    if (a < 0 || b < 0) return tr.color;
    return (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05) >= 1.8 ? tr.color : S.colors.text;
  }

  // The plot is drawn by the engine (Comtrader/view/Scope.cpp): the page
  // gives it the scene (panels, traces, colours, marks) and each frame's
  // window, cursors and pointer, and puts the pixels it gives on the canvas.
  // What the engine draws a figure with, it draws the page with.
  const changesText = new WeakMap();
  function sceneOf() {
    const C = S.colors, recs = [], index = new Map();
    for (const rec of S.records.values()) {
      if (!S.panels.some((p) => p.rec === rec)) continue;
      index.set(rec, recs.length);
      recs.push({ name: rec.name, marks: marksOf(rec) });
    }
    // (a digital's changes are many, and the same from one frame to the next)
    const changes = (ev) => {
      if (!changesText.has(ev)) changesText.set(ev, '{"has":true,"initial":' + (ev.initial ? 1 : 0) + ',"tr":[' + ev.transitions.map(([t, v]) => '[' + t + ',' + (v ? 1 : 0) + ']').join() + ']}');
      return changesText.get(ev);
    };
    const panels = S.panels.map((p) => JSON.stringify(p.kind === 'analog' ? {
      kind: 'analog', rec: index.get(p.rec), title: p.title || '', name: p.name || '', weight: p.weight || 1,
      ylim: p.ylim || null, full: p.full || null, live: !!p.rec.live,
      traces: p.traces.map((tr) => ({ col: tr.col.id, color: strokeOf(tr), k: tr.k || 1, name: tr.name || tr.ch })),
    } : {
      kind: p.kind, rec: index.get(p.rec), title: p.title || '', weight: 0.6, t0: p.rec.t0, t1: p.rec.t1, dt: stepOf(p.rec),
    }).slice(0, -1) + (p.kind === 'digital' ? ',"rows":[' + p.rows.map((name) => {
      const ev = p.rec.events[name], n = '{"name":' + JSON.stringify(name) + ',';
      return n + (ev ? changes(ev).slice(1) : '"has":false}');
    }).join() + ']}' : p.kind === 'pwm' ? ',"legs":[' + p.legs.map(({ leg, slot }) => {
      const up = p.rec.events[leg.up], dn = p.rec.events[leg.dn], head = '{"name":' + JSON.stringify(leg.name) + ',"color":"' + colorOf(slot) + '",';
      if (!up) {      // its switches are columns of samples (a live run's)
        return head + '"period":' + leg.period + ',"upCol":' + column(p.rec, leg.up).id + ',"dnCol":' + (leg.dn ? column(p.rec, leg.dn).id : -1) + '}';
      }
      return head + '"up":' + changes(up) + (dn ? ',"dn":' + changes(dn) : '') + '}';
    }).join() + ']}' : '}'));
    return JSON.stringify({
      colors: { surface: C.surface, text: C.text, text2: C.text2, grid: C.grid, line: C.line, digital: C.digital, digital2: C.digital2, accent: C.accent, cursorA: C.cursorA, cursorB: C.cursorB },
      names: S.records.size > 1, records: recs,
    }).slice(0, -1) + ',"panels":[' + panels.join() + ']}';
  }
  // the step of a record's samples, from a channel read; 0 if none is
  function stepOf(rec) {
    for (const c of rec.cols.values()) if (c.rate > 0) return 1 / c.rate;
    return 0;
  }
  function sendScene() {
    if (!S.colors) readColors();
    const scene = sceneOf();
    if (scene !== S.scene) { S.ct.scene(scene); S.scene = scene; }
  }

  const xOf = (t) => S.geom.x0 + (t - S.view[0]) / (S.view[1] - S.view[0]) * (S.geom.x1 - S.geom.x0);
  const tOf = (x) => S.view[0] + (x - S.geom.x0) / (S.geom.x1 - S.geom.x0) * (S.view[1] - S.view[0]);

  // The marks of a record's analyses: where the fault begins, the trip, where
  // it is cleared. With several (the two ends of a line), each says its
  // place; what two of them see within a millisecond is one mark.
  function marksOf(rec) {
    const all = [], found = rec.analyses.filter((x) => x.a.found);
    for (const { a, place } of found) {
      const add = (t, what, named) => all.push({ t, what, place: named && found.length > 1 ? place : '' });
      if (a.onset) add(a.onset.t, 'onset', true);
      if (a.trip && a.trip.t !== undefined) add(a.trip.t, a.trip.channel, false);
      if (a.clearing && a.clearing.cleared) add(a.clearing.t, 'cleared', true);
    }
    all.sort((p, q) => p.t - q.t);
    const out = [];
    for (const m of all) {
      const same = out.find((o) => o.what === m.what && Math.abs(o.t - m.t) < 1e-3);
      if (same) same.place = '';
      else out.push(m);
    }
    return out.map((m) => ({ t: m.t, label: m.what + (m.place ? ' ' + m.place : '') }));
  }

  // On a screen of many pixels a computer may not draw sixty frames a second:
  // then, only while the window of time moves, a frame has half the pixels
  // across (never fewer than the screen's own units); a moment after it
  // stops it is drawn in full. A computer that keeps up always draws in full.
  const pace = {
    cost: 0, view: '', moved: -1e9, timer: 0,
    dpr(full, now) {
      const view = S.view.join();
      if (view !== this.view) {
        // (one step is not a movement: a second within a tenth of a second is)
        if (now - this.moved < 100) this.going = true;
        this.view = view;
        this.moved = now;
      } else if (now - this.moved > 90) this.going = false;
      if (!this.going || full < 1.5 || this.cost < 11) return full;
      clearTimeout(this.timer);
      this.timer = setTimeout(() => { this.going = false; redraw(); }, 110);
      return Math.max(1, full / 2);
    },
    took(full, ms) { if (full && this.going) this.cost = this.cost ? 0.7 * this.cost + 0.3 * ms : ms; },
  };

  function draw() {
    S.dirty = false;
    if (S.records.size === 0) return;
    if (!S.colors) readColors();
    const wrap = $('plotwrap'), cv = $('plot');
    const W = wrap.clientWidth, Hc = wrap.clientHeight, full = window.devicePixelRatio || 1;
    const began = performance.now(), dpr = pace.dpr(full, began);
    sendScene();
    // While a run goes the axis counts from the sweep's own instant (the
    // trigger, or now when it rolls): its numbers stand still, as a scope's.
    const sweep = S.live && S.live.running && S.live.info && S.live.size ? S.live : null;
    const f = S.ct.frame(JSON.stringify({
      W, H: Hc, dpr, view: S.view, A: S.A, B: S.B, hover: S.hover, autoY: S.autoY,
      read: $('readout').hidden,     // the values beside the cursors, when the table that says them is shut
      band: bandOf(S.drag),
      held: S.panels.map((p, i) => (S.held.has(p.key) ? [i].concat(S.held.get(p.key)) : null)).filter(Boolean),
      sweep: sweep ? { tref: sweep.tref, trig: sweep.sweep === 'trig', by: sweep.trigBy } : null,
    }));
    const g = f.geometry;
    if (cv.width !== f.width || cv.height !== f.height) {
      cv.width = f.width;
      cv.height = f.height;
    }
    cv.style.height = g.H + 'px';
    cv.getContext('2d').putImageData(new ImageData(f.pixels, f.width, f.height), 0, 0);
    pace.took(dpr === full, performance.now() - began);
    S.geom = { W: g.W, H: g.H, dpr, x0: g.x0, x1: g.x1, yAxis: g.yAxis, read: g.read };
    S.panels.forEach((p, i) => { Object.assign(p, { y: g.panels[i].y, h: g.panels[i].h, lo: g.panels[i].lo, hi: g.panels[i].hi }); });
    if (S.axesEdit || S.axnum) { S.axnum = S.axesEdit; axisNumbers(); }
  }

  function frame() {
    if (S.dirty) {
      try { draw(); } catch (e) { status(e.message, true); S.dirty = false; }
    }
    requestAnimationFrame(frame);
  }
  const redraw = () => { S.dirty = true; };


  // ------------------------------------------------------------- the side: records and channels
  function slotOf(rec, ch) {
    for (const p of S.panels)
      if (p.kind === 'analog')
        for (const tr of p.traces) if (tr.rec === rec && tr.ch === ch) return tr.slot;
    return 0;
  }
  function traceOf(rec, ch) {
    for (const p of S.panels)
      if (p.kind === 'analog')
        for (const tr of p.traces) if (tr.rec === rec && tr.ch === ch) return tr;
    return null;
  }

  function paintKeys() {
    for (const key of document.querySelectorAll('#side .key')) {
      const rec = S.records.get(key.dataset.rec);
      if (key.dataset.leg !== undefined) {
        const of = S.panels.filter((p) => p.kind === 'pwm' && p.rec === rec).map((p) => p.legs.find((x) => x.leg.name === key.dataset.leg)).find(Boolean);
        key.style.borderTopColor = of ? colorOf(of.slot) : 'transparent';
        continue;
      }
      const tr = rec ? traceOf(rec, key.dataset.ch) : null;
      key.style.borderTopColor = tr ? strokeOf(tr) : 'transparent';
    }
    axisCells();
  }
  // The table of the axes ("Axes" in the side): under each axis of the record,
  // counted from the top, a box that is on where the signal is drawn; a last
  // column for a new axis. A box put on draws the signal there too (a signal
  // may be on several axes); put off, takes it off that one, and off its last
  // one hides it.
  function axisCells() {
    // (the side a little wider when the axes are many: a column is 18 px)
    const most = S.axesEdit ? Math.max(0, ...Array.from(S.records.values()).map((r) => axesShown().filter((p) => p.rec === r).length)) : 0;
    $('side').style.width = most > 4 ? (270 + (most - 4) * 18) + 'px' : '';
    if (!S.axesEdit) return;
    for (const heads of document.querySelectorAll('#side .heads')) {
      const rec = S.records.get(heads.dataset.rec);
      if (!rec) continue;
      const all = axesShown(), mine = all.map((p, i) => (p.rec === rec ? i + 1 : 0)).filter(Boolean);
      const top = heads.querySelector('.cells');
      top.textContent = '';
      mine.forEach((n, k) => top.appendChild(h('span', { text: String(k + 1), title: 'Axis ' + (k + 1) + ': ' + all[n - 1].traces.map((tr) => tr.ch).join(', ') })));
      top.appendChild(h('span', { text: '+', title: 'A new axis, the last' }));
      for (const cells of heads.parentElement.querySelectorAll('.chan .cells[data-ch]')) {
        const ch = cells.dataset.ch, at = rec.shownA.has(ch) ? axesOf(rec, ch) : [];
        cells.textContent = '';
        mine.concat([0]).forEach((n, k) => {
          const box = h('input', { type: 'checkbox', 'aria-label': n ? ch + ' on axis ' + (k + 1) : ch + ' on a new axis' });
          box.checked = n !== 0 && at.indexOf(n) >= 0;
          box.addEventListener('change', () => {
            axisSet(rec.name, ch, n, box.checked);
            paintKeys();
            // the box of that column again, for the keyboard to go on from
            const row = Array.from(heads.parentElement.querySelectorAll('.chan .cells[data-ch]')).find((c) => c.dataset.ch === ch);
            const again = row && (row.querySelectorAll('input')[k] || row.querySelector('input'));
            if (again) again.focus();
          });
          cells.appendChild(box);
        });
      }
    }
  }
  // The number of each axis at its corner of the plot, while the table is open.
  function axisNumbers() {
    const wrap = $('plotwrap');
    for (const old of wrap.querySelectorAll('.axnum')) old.remove();
    if (!S.axesEdit || !S.geom) return;
    const count = new Map();
    for (const p of axesShown()) {
      const k = (count.get(p.rec) || 0) + 1;
      count.set(p.rec, k);
      const n = h('div', { class: 'axnum', text: String(k) });
      n.style.left = (S.geom.x0 + 6) + 'px';
      n.style.top = (p.y + 4) + 'px';
      wrap.appendChild(n);
    }
  }

  function renderSide() {
    const side = $('side');
    side.textContent = '';
    side.classList.toggle('axes', S.axesEdit);
    for (const rec of S.records.values()) {
      const box = h('div', { class: 'rec' }, h('h2', { text: rec.name }));
      const facts = h('div', { class: 'facts' });
      // what `analyze` concluded, as a card: a row a fact, its name and what it is
      let card = facts;
      const fact = (label, value) => card.appendChild(h('div', {}, h('span', { class: 'k', text: label }), ' ', h('b', { text: value })));
      const head = [];
      if (rec.live) facts.appendChild(h('div', {}, h('b', { text: 'live' }), ': the run as it goes. Freeze it to measure.'));
      // a stream of a process bus: what it is, and what else the bus carries
      const sv = rec.live && S.live && S.live.info && S.live.info.sv;
      if (sv) {
        facts.appendChild(h('div', { id: 'sv-said', text: 'Sampled Values ' + sv.svID + ' (APPID ' + sv.APPID + ')' + (sv.variant ? ', ' + sv.variant : '') +
          (sv.synchronized ? '' : ', not synchronized: its hour is the capture\'s') }));
        const others = S.live.info.others || [];
        if (others.length) facts.appendChild(h('div', { id: 'sv-others', text: 'also on the bus, not followed: ' + others.join(', ') + ' (--sv ID follows another)' }));
        gooseLines(S.live).forEach((line) => facts.appendChild(h('div', { class: 'goose-said', text: line })));
      }
      if (rec.f0) head.push(plain(rec.f0) + ' Hz');
      const clocks = clocksOf(rec.meta);
      if (clocks.length > 1) head.push('sampled at ' + clocks.map((c) => plain(1 / c.step) + ' Hz (' + c.name + ')').join(' and '));
      else if (rec.meta.sample_rate) head.push('sampled at ' + plain(rec.meta.sample_rate) + ' Hz');
      else if (clocks.length === 1) head.push('sampled at ' + plain(1 / clocks[0].step) + ' Hz');
      else if (rec.meta.time && rec.meta.time.step > 0) head.push('sampled at ' + plain(1 / rec.meta.time.step) + ' Hz');
      if (head.length) facts.appendChild(h('div', { text: head.join(', ') }));
      for (const { a, place } of rec.analyses) {
        if (rec.analyses.length > 1) facts.appendChild(h('h3', { text: place }));
        card = facts.appendChild(h('div', { class: 'card' }));
        if (!a.found) {
          card.appendChild(h('div', { text: 'no fault found' + (a.reason ? ': ' + a.reason : '') }));
          continue;
        }
        // at the card's edge, the colours of the phases the fault took (AG: a's; BC: b's over c's)
        const took = ['A', 'B', 'C'].map((l, k) => ((a.fault.type || '').indexOf(l) >= 0 ? 'var(--series-' + (k + 1) + ')' : '')).filter(Boolean);
        card.classList.add('fault');
        if (took.length) card.style.setProperty('--phases', 'linear-gradient(' + took.map((c, k) => c + ' ' + (100 * k / took.length) + '% ' + (100 * (k + 1) / took.length) + '%').join(', ') + ')');
        fact('fault', a.fault.type + (a.fault.from ? ' (from the ' + a.fault.from + ')' : ''));
        if (a.onset) fact('onset', fmtTime(a.onset.t) + ', first in ' + a.onset.channel);
        if (a.clearing && a.clearing.cleared) fact('cleared', fmtTime(a.clearing.t) + ', ' + sig(a.clearing.duration_ms, 3) + ' ms');
        else if (a.clearing) fact('cleared', 'not in this record');
        if (a.trip && a.trip.t !== undefined) fact('trip', a.trip.channel + ' at ' + fmtTime(a.trip.t));
        if (a.loop && a.loop.z) fact('loop ' + a.loop.name, sig(a.loop.z.mag) + ' ohm at ' + a.loop.z.deg.toFixed(1) + ' deg' + (a.loop.side ? ', ' + a.loop.side : ''));
      }
      if (rec.analyses.length === 0 && rec.said) facts.appendChild(h('div', { text: rec.said }));
      if (!rec.meta.line_frequency) {
        // a record that does not say its frequency (a simulation's): the one
        // measured on its signals, or the one given here
        const on = !S.freq.get(rec.name) && rec.analysis && rec.analysis.frequency_measured_on;
        const pick = h('div', { class: 'pick' }, 'frequency ');
        for (const f of [50, 60]) {
          pick.appendChild(h('button', { type: 'button', 'aria-pressed': (S.freq.get(rec.name) || (on ? rec.f0 : 0)) === f ? 'true' : 'false', text: f + ' Hz', onclick: () => {
            S.freq.set(rec.name, f);
            if (rec.live) { rec.f0 = f; if (S.rms || S.meas.phasors || S.meas.sequences || S.calcs.size > 0) refreshAll(); else renderSide(); return; }   // (it goes with the stretch when it is frozen)
            S.ct.forget();
            const view = S.view;
            for (const r of S.records.values()) r.cols.clear();
            loadRecord(rec.name);
            refreshAll();
            if (view) setView(view[0], view[1]);
            askPhasors();
          } }));
        }
        if (on) pick.title = 'measured on ' + on;
        facts.appendChild(pick);
      }
      box.appendChild(facts);
      // what `analyze` prints in the terminal, whole
      for (const { text, place, args, id } of rec.analyses)
        box.appendChild(h('details', {}, h('summary', { text: 'analyze' + (rec.analyses.length > 1 ? ' ' + place : '') + (id ? ' (' + id + ')' : ''), title: ['comtrader analyze', rec.name].concat(args).join(' ') }), h('pre', { text })));

      // the channels, each with its box; or, with "Axes", the table of where each is drawn
      const axesBtn = h('button', { type: 'button', class: 'axes', 'aria-pressed': String(S.axesEdit), text: 'Axes', title: 'Choose the axis each signal is drawn on: a column for each axis, counted from the top of the plot, and one more for a new axis', onclick: () => { S.axesEdit = !S.axesEdit; renderSide(); redraw(); } });
      box.appendChild(h('h3', { class: 'withbtn' }, 'Analog', axesBtn));
      const heads = h('div', { class: 'chan heads' }, h('span', { class: 'name' }), h('span', { class: 'cells' }), h('span', { class: 'unit' }));
      heads.dataset.rec = rec.name;
      // (a list of channels is a block of its own: where the column is wide, it goes in two)
      const analog = box.appendChild(h('div', { class: 'chans' }));
      if (S.axesEdit) analog.appendChild(heads);
      for (const ch of rec.analog) {
        const input = h('input', { type: 'checkbox' });
        input.checked = rec.shownA.has(ch);
        input.addEventListener('change', () => {
          if (input.checked) rec.shownA.add(ch); else rec.shownA.delete(ch);
          buildPanels();
          if (input.checked && !rec.shownA.has(ch)) input.checked = false;   // it could not be read
          renderReadout();
          paintKeys();
        });
        const key = h('span', { class: 'key' });
        key.dataset.rec = rec.name;
        key.dataset.ch = ch;
        // "Axes": in place of the one box, a box under each axis (axisCells fills them)
        const cells = h('span', { class: 'cells' });
        cells.dataset.ch = ch;
        const row = S.axesEdit
          ? h('div', { class: 'chan' }, key, h('span', { class: 'name', text: ch, title: ch }), cells, h('span', { class: 'unit', text: rec.units[ch] }))
          : h('label', { class: 'chan' }, input, key, h('span', { class: 'name', text: ch, title: ch }), h('span', { class: 'unit', text: rec.units[ch] }));
        analog.appendChild(row);
      }

      if (rec.pwm.length > 0) {
        box.appendChild(h('h3', { text: 'PWM' }));
        const legs = box.appendChild(h('div', { class: 'chans' }));
        for (const leg of rec.pwm) {
          const input = h('input', { type: 'checkbox' });
          input.checked = rec.shownP.has(leg.name);
          input.addEventListener('change', () => {
            if (input.checked) rec.shownP.add(leg.name); else rec.shownP.delete(leg.name);
            buildPanels();
            renderReadout();
            paintKeys();
          });
          const key = h('span', { class: 'key' });
          key.dataset.rec = rec.name;
          key.dataset.leg = leg.name;
          legs.appendChild(h('label', { class: 'chan' }, input, key, h('span', { class: 'name', text: leg.name, title: [leg.up, leg.dn].filter(Boolean).join(', ') }), h('span', { class: 'unit', text: fmtHz(1 / leg.period) })));
        }
      }
      if (rec.digital.length > 0) {
        box.appendChild(h('h3', { text: 'Digitals' }));
        const list = h('div', { class: 'chans' });
        const find = h('input', { class: 'find', type: 'search', placeholder: rec.changing.length + ' change, of ' + rec.digital.length + ': find one', 'aria-label': 'Find a digital channel of ' + rec.name });
        const fill = () => {
          list.textContent = '';
          const q = find.value.trim().toUpperCase();
          // (of a run as it goes, all of them: the one awaited has not changed yet)
          const names = q ? rec.digital.filter((n) => n.toUpperCase().indexOf(q) >= 0) : rec.live ? rec.digital : rec.changing;
          for (const n of names.slice(0, 80)) {
            const input = h('input', { type: 'checkbox' });
            input.checked = rec.shownD.has(n);
            input.addEventListener('change', () => {
              if (input.checked) rec.shownD.add(n); else rec.shownD.delete(n);
              buildPanels();
              renderReadout();
            });
            const changes = rec.events[n] ? rec.events[n].transitions.length : 0;
            list.appendChild(h('label', { class: 'chan' }, input, h('span', { class: 'name', text: n, title: n }), h('span', { class: 'unit', text: changes ? String(changes) : '' })));
          }
          if (names.length > 80) list.appendChild(h('div', { class: 'more', text: (names.length - 80) + ' more: narrow the search' }));
          if (names.length === 0) list.appendChild(h('div', { class: 'more', text: q ? 'none of that name' : 'none changes in this record' }));
        };
        find.addEventListener('input', fill);
        fill();
        box.appendChild(find);
        box.appendChild(list);
      }
      side.appendChild(box);
    }
    paintKeys();
  }

  // ------------------------------------------------------------- the table: values at the pointer and at the cursors
  let cells = [];   // {tr | {rec, name}, td: {p, a, b, d, rms, ang}}
  // An angle as it is said: within -180..180, to a tenth of a degree.
  const turnOf = (deg) => { const v = deg - 360 * Math.round(deg / 360); return (Math.abs(v) < 0.05 ? 0 : v).toFixed(1) + '°'; };
  // A sequence's magnitude and angle for the table: of the last cycle while
  // its run goes, of the cycle that ends at cursor A otherwise.
  function seqAt(tr) {
    const m = tr.col, a = tr.angCol;
    if (tr.rec.live && S.live && S.live.running) return m.size > 0 ? { rms: m.data[m.size - 1], angle: a.data[a.size - 1] } : null;
    if (S.A === null) return null;
    const rms = valueAt(m, S.A);
    return rms === rms ? { rms, angle: valueAt(a, S.A) } : null;
  }

  function renderReadout() {
    const box = $('readout');
    box.textContent = '';
    cells = [];
    if (S.panels.length === 0) return;
    const caption = h('caption', {}, h('span', { id: 'times' }),
      h('button', { type: 'button', id: 'b-copy', title: 'The command that measures what cursor A points at', onclick: copyCommand, text: 'Copy the command' }),
      h('button', { type: 'button', title: 'Take the cursors away (Esc)', onclick: () => { S.A = S.B = null; S.phasors = null; S.span = null; updateReadout(); redraw(); }, text: 'Clear cursors' }));
    const table = h('table', {}, caption,
      h('thead', {}, h('tr', {}, ...['Channel', 'Unit', 'Pointer', 'A', 'B', 'B − A', S.live && S.live.running ? 'Last cycle' : 'RMS, cycle to A', 'Angle'].map((t) => h('th', { scope: 'col', text: t, class: t === 'A' ? 'ca' : t === 'B' ? 'cb' : '' })))));
    const body = h('tbody');
    const listed = new Set();          // a signal on two axes is a row, not two
    for (const p of S.panels) {
      if (p.kind === 'analog') {
        for (const tr of p.traces) {
          const id = tr.rec.name + '\n' + tr.ch + (tr.tag || '');
          if (listed.has(id)) continue;
          listed.add(id);
          const td = {};
          const key = h('span', { class: 'key' });
          key.style.borderTopColor = strokeOf(tr);
          const row = h('tr', {}, h('td', {}, key, ' ' + (S.records.size > 1 ? tr.rec.name + '.' : '') + tr.ch + (tr.tag || '')), h('td', { class: 'u', text: tr.col.unit }));
          for (const k of ['p', 'a', 'b', 'd', 'rms', 'ang']) row.appendChild(td[k] = h('td'));
          body.appendChild(row);
          cells.push({ tr, td });
        }
      } else if (p.kind === 'pwm') {
        p.legs.forEach(({ leg, slot }, k) => {
          const td = {};
          const key = h('span', { class: 'key' });
          key.style.borderTopColor = colorOf(slot);
          const row = h('tr', {}, h('td', {}, key, ' ' + (S.records.size > 1 ? p.rec.name + '.' : '') + leg.name), h('td', { class: 'u', text: 'duty' }));
          for (const q of ['p', 'a', 'b', 'd', 'rms', 'ang']) row.appendChild(td[q] = h('td'));
          body.appendChild(row);
          cells.push({ leg, slot, panel: p, k, td });
        });
      } else {
        for (const name of p.rows) {
          const td = {};
          const row = h('tr', {}, h('td', {}, h('span', { class: 'dkey' }), ' ' + (S.records.size > 1 ? p.rec.name + '.' : '') + name), h('td', { class: 'u', text: '' }));
          for (const k of ['p', 'a', 'b', 'd', 'rms', 'ang']) row.appendChild(td[k] = h('td'));
          body.appendChild(row);
          cells.push({ dig: { rec: p.rec, name }, td });
        }
      }
    }
    table.appendChild(body);
    box.appendChild(table);
    // Under it, what each signal does from A to B: `comtrader stats --window A,B`,
    // a row a signal of a record (not what the page makes of them, nor a run as it goes).
    spanCells = [];
    const between = h('table', { id: 'between', hidden: '' },
      h('caption', {}, h('span', { id: 'span-said' }),
        h('button', { type: 'button', id: 'b-copy-span', title: 'The command that measures the stretch from A to B', onclick: () => copyText(spanCommand()), text: 'Copy the command' })),
      h('thead', {}, h('tr', {}, ...['Channel', 'Unit', 'Min', 'Max', 'Mean', 'RMS'].map((t) => h('th', { scope: 'col', text: t })))));
    const rows = h('tbody');
    for (const c of cells) {
      if (!c.tr || c.tr.made || c.tr.rec.live) continue;
      const td = {};
      const key = h('span', { class: 'key' });
      key.style.borderTopColor = strokeOf(c.tr);
      const row = h('tr', {}, h('td', {}, key, ' ' + (S.records.size > 1 ? c.tr.rec.name + '.' : '') + c.tr.ch), h('td', { class: 'u', text: c.tr.col.unit }));
      for (const k of ['min', 'max', 'mean', 'rms']) row.appendChild(td[k] = h('td'));
      rows.appendChild(row);
      spanCells.push({ name: c.tr.rec.name + '.' + c.tr.ch, td });
    }
    between.appendChild(rows);
    box.appendChild(between);
    updateReadout();
    askSpan();
  }

  // A leg shown at an instant, as the engine has it: {duty, frequency, state}.
  const legAt = (c, t) => (t === null ? null : S.ct.leg(S.panels.indexOf(c.panel), c.k, t));
  const dutyText = (v) => (v.duty !== v.duty ? 'blocked' : v.duty.toFixed(3));
  const fmtHz = (f) => (f >= 1e3 ? Number(sig(f / 1e3, 3)) + ' kHz' : Number(sig(f, 3)) + ' Hz');

  function updateReadout() {
    const times = $('times');
    if (!times) return;
    const parts = [];
    if (S.hover !== null) parts.push('Pointer ' + fmtAt(S.hover));
    if (S.A !== null) parts.push('A ' + fmtTime(S.A));
    if (S.B !== null) parts.push('B ' + fmtTime(S.B));
    let f0 = 0;
    for (const rec of S.records.values()) if (!f0) f0 = rec.f0;
    if (S.A !== null && S.B !== null) {
      const d = S.B - S.A;
      parts.push('B − A ' + sig(d * 1e3, 4) + ' ms' + (f0 ? ' (' + sig(d * f0, 3) + ' cycles)' : ''));
    }
    const going = S.live && S.live.running;
    if (going && S.phasors && S.phasors.live && S.phasors.ref) parts.push('the last cycle: angles from ' + S.phasors.ref.slice(S.live.rec.name.length + 1));
    times.textContent = parts.length ? parts.join('   ·   ') : going ? 'The run as it goes. Freeze it to place cursors.' : 'Click on the plot for cursor A, shift-click for B.';
    // in the bar, each cursor's letter in its colour, as its line on the plot
    const said = $('cursors');
    said.textContent = '';
    if (S.A !== null) said.append(h('span', { class: 'ca', text: 'A' }), ' ' + fmtTime(S.A));
    if (S.A !== null && S.B !== null) said.append('   ', h('span', { class: 'cb', text: 'B' }), ' ' + fmtTime(S.B) + '   Δ ' + sig((S.B - S.A) * 1e3, 4) + ' ms');
    if (cells.some((c) => c.leg)) sendScene();
    // the stretch from A to B: its table, when there are both
    const between = $('between');
    if (between) {
      const two = S.A !== null && S.B !== null && S.A !== S.B && spanCells.length > 0;
      between.hidden = !two;
      if (two) {
        const a = Math.min(S.A, S.B), b = Math.max(S.A, S.B);
        const got = S.span && S.span.a === a && S.span.b === b ? S.span.values : null;
        $('span-said').textContent = 'From ' + (S.A <= S.B ? 'A to B' : 'B to A') + ': ' + sig((b - a) * 1e3, 4) + ' ms';
        for (const c of spanCells) {
          const v = got && got.get(c.name);
          for (const k of ['min', 'max', 'mean', 'rms']) c.td[k].textContent = v ? sig(v[k]) : '';
        }
      }
    }
    for (const c of cells) {
      if (c.leg) {
        const p = legAt(c, S.hover), a = legAt(c, S.A), b = legAt(c, S.B);
        c.td.p.textContent = p ? dutyText(p) : '';
        c.td.a.textContent = a ? dutyText(a) : '';
        c.td.b.textContent = b ? dutyText(b) : '';
        c.td.d.textContent = a && b ? sig(b.duty - a.duty, 3) : '';
      } else if (c.tr) {
        const p = valueAt(c.tr.col, S.hover), a = valueAt(c.tr.col, S.A), b = valueAt(c.tr.col, S.B);
        const said = c.tr.col.unit === '°' ? (v) => (v === v ? turnOf(v).slice(0, -1) : '') : sig;
        c.td.p.textContent = said(p);
        c.td.a.textContent = said(a);
        c.td.b.textContent = said(b);
        c.td.d.textContent = said(b - a);
        const ph = S.phasors && (S.phasors.live ? !!c.tr.rec.live : S.phasors.t === S.A) && !c.tr.made ? S.phasors.values.get(c.tr.rec.name + '.' + c.tr.ch) : c.tr.angCol ? seqAt(c.tr) : null;
        // (a calculation's output, while its run goes: what it gives now)
        const now = c.tr.made === 'calc' && c.tr.rec.live && S.live && S.live.running && c.tr.col.size > 0 ? c.tr.col.data[c.tr.col.size - 1] : NaN;
        c.td.rms.textContent = ph ? sig(ph.rms) : sig(now);
        c.td.ang.textContent = ph && ph.angle === ph.angle ? turnOf(ph.angle) : '';
      } else {
        const ev = c.dig.rec.events[c.dig.name];
        const show = (v) => (v !== v ? '' : String(v));
        c.td.p.textContent = show(stateAt(ev, S.hover));
        c.td.a.textContent = show(stateAt(ev, S.A));
        c.td.b.textContent = show(stateAt(ev, S.B));
      }
    }
  }

  // The phasors of the cycle that ends at cursor A, as `comtrader phasor --at`
  // gives them; the angles from the first voltage shown (or the first channel).
  let phasorTimer = 0;
  function askPhasors() {
    askSpan();
    clearTimeout(phasorTimer);
    if (S.A === null) { S.phasors = null; return; }
    const at = S.A;
    phasorTimer = setTimeout(() => {
      const values = new Map();
      let ref = null;
      for (const rec of S.records.values()) {
        const refs = [];
        if (rec.live) continue;   // measured once frozen: then it is a record
        for (const p of S.panels) if (p.kind === 'analog' && !p.made && p.rec === rec) for (const tr of p.traces) if (refs.indexOf(rec.name + '.' + tr.ch) < 0) refs.push(rec.name + '.' + tr.ch);
        if (refs.length === 0) continue;
        const r = S.ct.run(['phasor', refs.join(','), '--at', String(at), '--json'].concat(rec.freqArgs));
        if (!r.json || !r.json.ok) continue;
        for (const name of refs) {
          const v = r.json[name];
          if (!v) continue;
          values.set(name, { rms: v.rms, angle: v.angle_deg });
          const ch = name.slice(rec.name.length + 1);
          const isV = rec.sets.some((s) => s.kind === 'v' && s.ch[0] === ch);
          if (ref === null || (isV && !ref.v)) ref = { angle: v.angle_deg, v: isV, name };
        }
      }
      if (ref) for (const v of values.values()) v.angle = ((v.angle - ref.angle + 540) % 360) - 180;
      S.phasors = { t: at, values, ref: ref ? ref.name : '' };
      updateReadout();
    }, 60);
  }

  // What each signal does from one cursor to the other (least, most, mean and
  // RMS), as `comtrader stats --window` gives it: over its own samples there.
  let spanTimer = 0, spanCells = [];
  function spanRefs(rec) {
    const refs = [];
    for (const c of spanCells) if ((!rec || c.name.indexOf(rec.name + '.') === 0) && refs.indexOf(c.name) < 0) refs.push(c.name);
    return refs;
  }
  function askSpan() {
    clearTimeout(spanTimer);
    if (S.A === null || S.B === null || S.A === S.B) { S.span = null; return; }
    const a = Math.min(S.A, S.B), b = Math.max(S.A, S.B);
    if (S.span && S.span.a === a && S.span.b === b && spanCells.every((c) => S.span.values.has(c.name))) return;
    spanTimer = setTimeout(() => {
      const values = new Map();
      for (const rec of S.records.values()) {
        const refs = rec.live ? [] : spanRefs(rec);
        if (refs.length === 0) continue;
        const r = S.ct.run(['stats', refs.join(','), '--window', a + ',' + b, '--metric', 'min,max,mean,rms', '--json']);
        if (!r.json || !r.json.ok) continue;
        for (const name of refs) if (r.json[name]) values.set(name, r.json[name]);
      }
      S.span = { a, b, values };
      updateReadout();
    }, 60);
  }
  function spanCommand() {
    const a = Math.min(S.A, S.B), b = Math.max(S.A, S.B);
    return 'comtrader stats ' + spanRefs(null).join(',') + ' --window ' + Number(a.toFixed(6)) + ',' + Number(b.toFixed(6)) + ' --metric min,max,mean,rms';
  }

  function commandText() {
    if (S.live) return 'comtrader view ' + (S.live.bus ? '--bus ' : '--live ') + S.live.name;
    const refs = [];
    for (const p of S.panels) if (p.kind === 'analog' && !p.made) for (const tr of p.traces) if (refs.indexOf(tr.rec.name + '.' + tr.ch) < 0) refs.push(tr.rec.name + '.' + tr.ch);
    let freq = '';
    for (const rec of S.records.values()) if (!freq && rec.freqArgs.length) freq = ' ' + rec.freqArgs.join(' ');
    if (S.A !== null && refs.length > 0) return 'comtrader phasor ' + refs.join(',') + ' --at ' + Number(S.A.toFixed(6)) + freq;
    const first = S.records.values().next().value;
    return ['comtrader analyze', first ? first.name : ''].concat(first && first.analyses.length > 0 ? first.analyses[0].args : []).join(' ');
  }
  function copyCommand() { copyText(commandText()); }
  function copyText(text) {
    const done = () => status('copied: ' + text);
    if (navigator.clipboard && navigator.clipboard.writeText) navigator.clipboard.writeText(text).then(done, () => status(text));
    else status(text);
  }

  // ------------------------------------------------------------- the pointer
  function showTip(clientX, clientY) {
    const tip = $('tip'), wrap = $('plotwrap');
    if (S.hover === null || S.drag) { tip.hidden = true; return; }
    tip.textContent = '';
    tip.appendChild(h('div', { class: 't', text: fmtAt(S.hover) }));
    let rows = 0, more = 0;
    const on = [];
    for (const c of cells) {
      if (c.leg) {
        const v = legAt(c, S.hover);
        if (!v) continue;
        const key = h('span', { class: 'key' });
        key.style.borderTopColor = colorOf(c.slot);
        tip.appendChild(h('div', { class: 'row' }, key, h('span', { class: 'v', text: dutyText(v) }),
          h('span', { class: 'n', text: c.leg.name + ' duty' + (v.frequency ? ', ' + fmtHz(v.frequency) : '') })));
        continue;
      }
      if (!c.tr) {
        if (stateAt(c.dig.rec.events[c.dig.name], S.hover) === 1) on.push(c.dig.name);
        continue;
      }
      const v = valueAt(c.tr.col, S.hover);
      if (v !== v) continue;
      if (rows >= 12) { more++; continue; }
      rows++;
      const key = h('span', { class: 'key' });
      key.style.borderTopColor = strokeOf(c.tr);
      tip.appendChild(h('div', { class: 'row' }, key, h('span', { class: 'v', text: sig(v) + ' ' + c.tr.col.unit }), h('span', { class: 'n', text: c.tr.ch + (c.tr.tag || '') })));
    }
    if (more) tip.appendChild(h('div', { class: 't', text: more + ' more in the table below' }));
    // the digitals that are 1 at that instant, in one line
    if (on.length) tip.appendChild(h('div', { class: 'on' }, h('span', { class: 'dkey' }), ' ' + on.slice(0, 10).join(' ') + (on.length > 10 ? ' +' + (on.length - 10) : '')));
    tip.hidden = false;
    // beside the pointer, on the side that has room, and inside the plot
    const r = wrap.getBoundingClientRect();
    let x = clientX - r.left + 18, y = clientY - r.top + wrap.scrollTop + 18;
    if (x + tip.offsetWidth > wrap.clientWidth - 8) x = clientX - r.left - tip.offsetWidth - 18;
    y = Math.min(y, wrap.scrollTop + wrap.clientHeight - tip.offsetHeight - 8);
    tip.style.left = Math.max(4, x) + 'px';
    tip.style.top = Math.max(wrap.scrollTop + 4, y) + 'px';
  }

  // The time under a pointer: that of the nearest sample of the first trace
  // (a cursor between two samples would read one and be measured at the other).
  function snap(t) {
    const first = S.panels.find((p) => p.kind === 'analog' && p.traces.length > 0);
    if (first) {
      const col = first.traces[0].col;
      const i = Math.min(col.size - 1, Math.max(0, Math.round((t - col.start) * col.rate)));
      t = col.start + i / col.rate;
    }
    return Math.min(S.extent[1], Math.max(S.extent[0], t));
  }
  const timeAt = (x) => snap(tOf(x));

  function setView(t0, t1) {
    const full = S.extent[1] - S.extent[0];
    let span = Math.min(Math.max(t1 - t0, 1e-6), full * 1.1);
    let a = t0 + (t1 - t0 - span) / 2;
    a = Math.min(Math.max(a, S.extent[0] - full * 0.05), S.extent[1] + full * 0.05 - span);
    S.view = [a, a + span];
    redraw();
  }
  function zoom(factor, about) {
    if (S.live && S.live.running) return liveWindow(S.live.win * factor);
    const [t0, t1] = S.view;
    const c = about === undefined || about === null ? (t0 + t1) / 2 : about;
    setView(c - (c - t0) * factor, c + (t1 - c) * factor);
  }
  function showFault() {
    for (const rec of S.records.values()) {
      const a = rec.analysis;
      if (!a || !a.found || !a.onset) continue;
      const cyc = 1 / (rec.f0 || 50);
      const end = a.clearing && a.clearing.cleared ? a.clearing.t : a.onset.t + 6 * cyc;
      setView(a.onset.t - 3 * cyc, end + 4 * cyc);
      return;
    }
  }

  // ---- the scale of one panel, set by hand: a box drawn in it, or the wheel
  // and a drag over the numbers of its axis. The time is every panel's; the
  // height is only its own (volts and amperes share none).
  const panelAt = (y) => S.panels.find((p) => p.kind === 'analog' && y >= p.y && y <= p.y + p.h);
  const valueOf = (p, y) => p.lo + (p.y + p.h - y) / p.h * (p.hi - p.lo);
  function hold(p, lo, hi) {
    // (no closer than the numbers can tell apart, no further than is of use)
    const most = 100 * Math.max(Math.abs(p.full[0]), Math.abs(p.full[1]), p.full[1] - p.full[0]);
    if (!(hi - lo > 1e-9 * Math.max(Math.abs(lo), Math.abs(hi))) || !(hi - lo <= most)) return;
    S.held.set(p.key, [lo, hi]);
    redraw();
  }
  // What a drag with shift chooses: [xa, xb], and [.., ya, yb] when it is a box.
  function bandOf(d) {
    if (!d || !d.band) return null;
    const p = d.panel;
    if (!p || Math.abs(d.yNow - d.y) <= 12) return [d.x, d.xNow];
    const y = Math.min(p.y + p.h, Math.max(p.y, d.yNow));
    // up and down only: the height, and the time as it is
    return (Math.abs(d.xNow - d.x) <= 12 ? [S.geom.x0, S.geom.x1] : [d.x, d.xNow]).concat([d.y, y]);
  }
  function showAll() {
    S.held.clear();
    if (S.live && S.live.running) liveRescale(); else if (S.extent) setView(S.extent[0], S.extent[1]);
    redraw();
  }

  // The cursor whose flag is at (x, y): the flags are in the strip over the
  // first panel (the engine's TOP), and a drag by one moves its cursor. The
  // nearer of two; B, drawn over A, where they are one on the other.
  const FLAGS = 22;
  function flagAt(x, y) {
    if (!S.geom || !S.view || y < 0 || y > FLAGS) return '';
    let which = '', best = 9.5;
    for (const k of ['A', 'B']) {
      if (S[k] === null) continue;
      const far = Math.abs(x - (S.geom.x0 + (S[k] - S.view[0]) / (S.view[1] - S.view[0]) * (S.geom.x1 - S.geom.x0)));
      if (far <= best) { best = far; which = k; }
    }
    return which;
  }

  function wirePlot() {
    const cv = $('plot');
    const local = (e) => { const r = cv.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; };
    cv.addEventListener('pointermove', (e) => {
      if (!S.geom || S.records.size === 0) return;
      const [x, y] = local(e);
      cv.classList.toggle('axis', S.drag ? !!S.drag.axis : x < S.geom.x0 && !!panelAt(y));
      cv.classList.toggle('flag', S.drag ? !!S.drag.cursor : !!flagAt(x, y));
      if (S.drag && S.drag.cursor) {
        // a cursor taken by its flag goes with the pointer, from sample to sample, and no further than what is shown
        const t = timeAt(Math.min(S.geom.x1, Math.max(S.geom.x0, x)));
        S.drag.moved = true;
        if (t !== S[S.drag.cursor]) { S[S.drag.cursor] = t; askPhasors(); updateReadout(); redraw(); }
        return;
      }
      if (S.drag && S.drag.axis) {
        const d = S.drag, dv = (y - d.y) / d.axis.h * (d.lim[1] - d.lim[0]);
        if (Math.abs(y - d.y) > 3) d.moved = true;
        if (d.moved) hold(d.axis, d.lim[0] + dv, d.lim[1] + dv);
        return;
      }
      if (S.drag) {
        S.drag.xNow = x;
        S.drag.yNow = y;
        if (Math.abs(x - S.drag.x) > 3 || (S.drag.band && Math.abs(y - S.drag.y) > 3)) S.drag.moved = true;
        if (S.drag.moved && !S.drag.band) {
          const dt = (S.drag.x - x) / (S.geom.x1 - S.geom.x0) * (S.drag.view[1] - S.drag.view[0]);
          setView(S.drag.view[0] + dt, S.drag.view[1] + dt);
          cv.classList.add('grab');
        }
        redraw();
      }
      S.hover = x >= S.geom.x0 && x <= S.geom.x1 ? timeAt(x) : null;
      S.pointer = S.hover === null ? null : [x, e.clientX, e.clientY];
      updateReadout();
      showTip(e.clientX, e.clientY);
      redraw();
    });
    cv.addEventListener('pointerleave', () => { S.hover = null; S.pointer = null; $('tip').hidden = true; updateReadout(); redraw(); });
    cv.addEventListener('pointerdown', (e) => {
      if (!S.geom || e.button !== 0 || S.records.size === 0) return;
      const [x, y] = local(e);
      if (x < S.geom.x0) {
        const p = panelAt(y);
        if (!p) return;
        cv.setPointerCapture(e.pointerId);
        S.drag = { axis: p, y, lim: [p.lo, p.hi], moved: false };
        return;
      }
      if (x > S.geom.x1) return;
      cv.setPointerCapture(e.pointerId);
      cv.focus({ preventScroll: true });
      const flag = flagAt(x, y);
      if (flag) {
        S.drag = { cursor: flag };
        S.hover = null;
        $('tip').hidden = true;
        redraw();
        return;
      }
      S.drag = { x, xNow: x, y, yNow: y, view: S.view.slice(), moved: false, band: e.shiftKey, panel: panelAt(y) };
      $('tip').hidden = true;
    });
    cv.addEventListener('pointerup', (e) => {
      const d = S.drag;
      S.drag = null;
      cv.classList.remove('grab');
      if (!d || d.axis) return;
      if (d.cursor) { askPhasors(); updateReadout(); redraw(); return; }   // (a press on a flag and no more leaves its cursor where it is)
      const [x, y] = local(e);
      d.xNow = x;
      d.yNow = y;
      if (!d.moved) {
        // a click: cursor A, or B with shift
        if (e.shiftKey) S.B = timeAt(x); else S.A = timeAt(x);
        askPhasors();
      } else if (d.band) {
        const box = bandOf(d), a = tOf(Math.min(box[0], box[1])), b = tOf(Math.max(box[0], box[1]));
        if (box.length === 4) hold(d.panel, valueOf(d.panel, Math.max(box[2], box[3])), valueOf(d.panel, Math.min(box[2], box[3])));
        if (b > a && (box.length === 2 || Math.abs(d.xNow - d.x) > 12)) setView(a, b);
      }
      updateReadout();
      redraw();
    });
    cv.addEventListener('pointercancel', () => { S.drag = null; cv.classList.remove('grab'); redraw(); });
    cv.addEventListener('dblclick', (e) => {
      if (!S.geom || S.records.size === 0) return;
      const [x, y] = local(e);
      if (x >= S.geom.x0) return showAll();
      const p = panelAt(y);       // on an axis: that panel's own scale again
      if (p) { S.held.delete(p.key); redraw(); }
    });
    cv.addEventListener('wheel', (e) => {
      if (!S.geom || S.records.size === 0) return;
      const [x, y] = local(e);
      const unit = e.deltaMode === 1 ? 32 : e.deltaMode === 2 ? 400 : 1;
      const factor = Math.exp(Math.max(-1.5, Math.min(1.5, e.deltaY * unit * 0.0016)));
      if (x < S.geom.x0) {
        const p = panelAt(y);
        if (!p) return;
        e.preventDefault();
        const at = valueOf(p, y);
        hold(p, at - (at - p.lo) * factor, at + (p.hi - at) * factor);
        return;
      }
      if (x > S.geom.x1) return;
      if (e.ctrlKey || e.metaKey || Math.abs(e.deltaY) >= Math.abs(e.deltaX)) {
        if (!e.ctrlKey && !e.metaKey && !e.shiftKey && $('plotwrap').scrollHeight > $('plotwrap').clientHeight + 1 && e.altKey) return;
        e.preventDefault();
        zoom(factor, tOf(x));
      } else {
        e.preventDefault();
        const dt = e.deltaX / (S.geom.x1 - S.geom.x0) * (S.view[1] - S.view[0]);
        setView(S.view[0] + dt, S.view[1] + dt);
      }
      S.hover = timeAt(x);
      updateReadout();
    }, { passive: false });
    cv.addEventListener('keydown', (e) => {
      if (S.records.size === 0) return;
      const first = S.panels.find((p) => p.kind === 'analog' && p.traces.length > 0);
      const step = first ? 1 / first.traces[0].col.rate : (S.view[1] - S.view[0]) / 200;
      const span = S.view[1] - S.view[0];
      let used = true;
      if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') {
        const dir = e.key === 'ArrowLeft' ? -1 : 1;
        const which = e.altKey ? 'B' : 'A';
        const from = S[which] !== null ? S[which] : S.hover !== null ? S.hover : (S.view[0] + S.view[1]) / 2;
        S[which] = Math.min(S.extent[1], Math.max(S.extent[0], from + dir * step * (e.shiftKey ? 10 : 1)));
        if (S[which] < S.view[0] || S[which] > S.view[1]) setView(S[which] - span / 2, S[which] + span / 2);
        askPhasors();
      } else if (e.key === '+' || e.key === '=') zoom(0.6, S.A);
      else if (e.key === '-' || e.key === '_') zoom(1 / 0.6, S.A);
      else if (e.key === '0' || e.key === 'f') showAll();
      else if (e.key === 'Escape') { if (S.B !== null) S.B = null; else S.A = null; askPhasors(); }
      else used = false;
      if (used) { e.preventDefault(); updateReadout(); redraw(); }
    });
    window.addEventListener('resize', redraw);
    if (window.ResizeObserver) new ResizeObserver(redraw).observe($('plotwrap'));
  }

  // ------------------------------------------------------------- records from files of this computer
  const plainAlias = (name) => name.replace(/[.:, ]/g, '_');

  // Let the page show what was just written on it, before work that keeps it busy.
  const paint = () => new Promise((done) => requestAnimationFrame(() => setTimeout(done, 0)));

  async function openFiles(fileList) {
    let files = Array.from(fileList || []);
    // a figure's spec (.json) lays the page out: the records it comes with,
    // or those shown already
    for (const f of files.filter((x) => /\.json$/i.test(x.name))) {
      try {
        setLayout(JSON.parse(await f.text()), '');
      } catch (e) {
        setLayout(null, f.name + ': ' + e.message);
      }
    }
    files = files.filter((x) => !/\.json$/i.test(x.name));
    if (files.length === 0) return;
    status('reading ' + files.length + ' file' + (files.length > 1 ? 's' : '') + '…');
    await paint();
    const ct = S.ct;
    const dir = '/in/' + (S.nextIn++);
    const byName = new Map();
    for (const f of files) {
      ct.writeFile(dir + '/' + f.name, new Uint8Array(await f.arrayBuffer()));
      byName.set(f.name.toLowerCase(), f.name);
    }
    ct.chdir('/work');
    if (!ct.exists('/work/.comtrader')) ct.ask(['init']);
    const said = [];
    let opened = 0;
    for (const f of files) {
      const m = /^(.*)\.([^.]+)$/.exec(f.name);
      const ext = m ? m[2].toLowerCase() : '';
      // a PSCAD run: its .inf, its .out files with it (a COMTRADE's .inf goes with its .cfg)
      if (ext === 'out') {
        if (!byName.has(m[1].replace(/_\d+$/, '').toLowerCase() + '.inf')) said.push(f.name + ' needs its .inf: choose them together');
        continue;
      }
      if (ext === 'inf' && byName.has(m[1].toLowerCase() + '.cfg')) continue;
      if (['cfg', 'cff', 'pl4', 'cev', 'csv', 'tsv', 'txt', 'mat', 'inf'].indexOf(ext) < 0) {
        if (['dat', 'hdr'].indexOf(ext) < 0) said.push(f.name + ' is not a record');
        continue;
      }
      if (ext === 'cfg' && !byName.has(m[1].toLowerCase() + '.dat')) {
        said.push(f.name + ' needs its .dat: choose the two together');
        continue;
      }
      let alias = plainAlias(m[1]);
      for (let k = 2; S.records.has(alias); k++) alias = plainAlias(m[1]) + '_' + k;
      const r = ct.run(['open', dir + '/' + f.name, '--as', alias, '--json']);
      if (r.code !== 0) {
        said.push(f.name + ': ' + ((r.json && r.json.error) || r.err || 'cannot be read'));
        continue;
      }
      // a COMTRADE of several sampling rates opens as a record of each
      const names = r.json && Array.isArray(r.json.records) && r.json.records.length
        ? r.json.records.map((x) => x.record) : [alias];
      for (const name of names) {
        try {
          status('reading ' + f.name + '…');
          await paint();
          loadRecord(name);
          opened++;
        } catch (e) {
          said.push(f.name + ': ' + e.message);
          S.records.delete(name);
          ct.run(['rm', name]);
        }
      }
    }
    if (opened > 0) refreshAll();
    status(said.join('; '), said.length > 0);
  }

  function refreshAll() {
    if (S.tab && S.tab !== '=' && !isMine(S.tab) && S.records.size > 0 && !pagesOf().has(S.tab)) {   // the page is gone
      S.tab = '';
      S.layout = null;
      for (const rec of S.records.values()) tabShow(rec);
    }
    renderTabs();
    buildPanels();
    renderSide();
    renderReadout();
    let found = false;
    for (const rec of S.records.values()) if (rec.analysis && rec.analysis.found) found = true;
    $('b-fault').hidden = !found;
  }

  // ------------------------------------------------------------- records from the program that serves the page
  // `comtrader view` hands the page the project's own files (api/manifest,
  // api/file) and says when they change (api/wait). They are written into
  // the engine's memory at the paths they have on the disk, so the project
  // there is the project here, and a command copied from this page runs in
  // the terminal as it ran here. The disk is never written.
  async function getJson(url) {
    const r = await fetch(url, { cache: 'no-store' });
    if (!r.ok) throw new Error((await r.text()) || ('the server answered ' + r.status));
    return r.json();
  }

  async function mirror(man) {
    const sv = S.served, ct = S.ct;
    if (man.paths === 'windows') ct.windowsPaths();   // C:\data\fault.cfg, as the program there names it
    let fetched = 0;
    for (const f of man.files) {
      const have = sv.cache.get(f.path);
      if (have && have.stamp === f.stamp) continue;
      const r = await fetch('api/file?k=' + sv.k + '&path=' + encodeURIComponent(f.path), { cache: 'no-store' });
      if (!r.ok) throw new Error(f.path + ': ' + (await r.text()));
      sv.cache.set(f.path, { stamp: f.stamp, bytes: new Uint8Array(await r.arrayBuffer()) });
      fetched++;
    }
    const listed = new Set(man.files.map((f) => f.path));
    for (const path of Array.from(sv.cache.keys())) if (!listed.has(path)) sv.cache.delete(path);
    if (man.mode === 'project') {
      ct.chdir('/');
      ct.remove(man.root + '/.comtrader');
      ct.remove(man.root + '/findings.jsonl');
      for (const [path, f] of sv.cache) ct.writeFile(path, f.bytes);
      ct.mkdirs(man.root + '/.comtrader');
      ct.chdir(man.root);
    } else {
      for (const [path, f] of sv.cache) ct.writeFile(path, f.bytes);
      ct.chdir('/work');
      ct.remove('/work/.comtrader');
      ct.ask(['init']);
      for (const o of man.open) {
        const r = ct.run(['open', o.path, '--as', o.as, '--json']);
        if (r.code !== 0) throw new Error(o.path + ': ' + ((r.json && r.json.error) || r.err));
      }
    }
    return fetched;
  }

  async function loadServed(man) {
    const before = S.records;
    status('reading the records…');
    await paint();
    S.ct.forget();
    S.records = new Map();
    const st = S.ct.ask(['status']);
    const names = Object.keys(st.records || {});
    let show = man.mode === 'project' ? (man.show && man.show.length ? man.show : names.length <= 2 ? names : [st.active || names[0]]) : man.open.map((o) => o.as);
    show = show.filter((n) => names.indexOf(n) >= 0);
    const said = [];
    for (const name of show) {
      try {
        const rec = loadRecord(name);
        const old = before.get(name);
        if (old) {   // what was chosen stays chosen
          rec.shownA = new Set(Array.from(old.shownA).filter((c) => rec.analog.indexOf(c) >= 0));
          rec.shownP = new Set(Array.from(old.shownP).filter((n) => rec.pwm.some((l) => l.name === n)));
          rec.shownD = new Set(Array.from(old.shownD).filter((c) => rec.digital.indexOf(c) >= 0));
        }
      } catch (e) {
        said.push(name + ': ' + e.message);
        S.records.delete(name);
      }
    }
    S.layout = tabLayout();
    refreshAll();
    askPhasors();
    status(said.length ? said.join('; ') : names.length === 0 ? 'the project holds no record yet (comtrader open FILE)' : '', said.length > 0);
  }

  async function serve(k) {
    S.served = { k, cache: new Map(), stamp: '' };
    $('b-open').hidden = true;
    $('b-open2').hidden = true;
    let man = await getJson('api/manifest?k=' + k);
    S.served.stamp = man.stamp;
    S.served.mode = man.mode;
    document.title = 'Comtrader — ' + (man.title || '');
    // the layout the command was given (--spec), before anything is shown
    const layoutOf = (m) => setLayout(m.layout || null, m.layout_error || '');
    layoutOf(man);
    // the changes of the project (and of the layout), as they come
    const follow = async (live) => {
      for (;;) {
        let now;
        try {
          now = await getJson('api/wait?k=' + k + '&v=' + encodeURIComponent(S.served.stamp));
        } catch (e) {
          if (!live) status('the program that served this page has stopped: what is shown stays', true);
          return;
        }
        if (now.stamp === S.served.stamp) continue;
        try {
          man = await getJson('api/manifest?k=' + k);
          S.served.stamp = man.stamp;
          layoutOf(man);
          if (live) continue;
          await mirror(man);
          await loadServed(man);
        } catch (e) {
          status(e.message, true);
        }
      }
    };
    if (man.mode === 'live') {
      if (man.layout || man.layout_error) follow(true);
      return liveStart(k, man.live);
    }
    await mirror(man);
    await loadServed(man);
    follow(false);
  }


  // ------------------------------------------------------------- a live run
  // `comtrader view --live NAME` serves the frames of a program that runs
  // now (OpenHIL's loop, through its ring in shared memory): api/live/info
  // says what the run is, api/live/stream gives its frames as they come.
  // While it runs the page is a scope: the last stretch of the run, moving.
  // The frames are held here, in the page (the engine has no part in it),
  // as one more record whose columns are these arrays. Frozen, that stretch
  // is written as a store into the engine's memory and opened: from then on
  // it is a record like any other, measured by the same commands.
  const WINDOWS = [0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10];

  function liveRescale() {
    const L = S.live;
    if (!L || !S.view) return;
    for (const col of liveCols(L)) {
      const e = S.ct.envelope(col, S.view[0], S.view[1], 1).data;
      col.lo = e[0] === e[0] ? e[0] : Infinity;
      col.hi = e[1] === e[1] ? e[1] : -Infinity;
      if (col.src) col.lo = Math.min(col.lo, 0);
      if (col.angle) { col.lo = -180; col.hi = 180; }
      S.ct.sync(col);
    }
    redraw();
  }
  // The phasors of the last cycle of a run, as it goes: of the channels
  // shown, five times a second, while the table is open. Measured by the
  // engine as at a cursor (`comtrader phasor --at`), the angles from the
  // first voltage shown (or the first channel).
  function livePhasors(L) {
    const now = performance.now();
    if ($('readout').hidden || now - (L.phAt || 0) < 200) return;
    L.phAt = now;
    const rec = L.rec, values = new Map();
    let ref = null;
    for (const p of S.panels) {
      if (p.kind !== 'analog' || p.made || p.rec !== rec || !(rec.f0 > 0)) continue;
      for (const tr of p.traces) {
        const v = S.ct.phasor(tr.col, rec.f0, L.size);
        if (!v) continue;
        const name = rec.name + '.' + tr.ch;
        values.set(name, v);
        // (what is not there has no angle: a current that stopped)
        if (!(v.rms > 1e-6 * Math.max(Math.abs(tr.col.lo), Math.abs(tr.col.hi)))) { v.angle = NaN; continue; }
        const isV = rec.sets.some((s) => s.kind === 'v' && s.ch[0] === tr.ch);
        if (ref === null || (isV && !ref.v)) ref = { angle: v.angle, v: isV, name };
      }
    }
    if (ref) for (const v of values.values()) v.angle = ((v.angle - ref.angle + 540) % 360) - 180;
    S.phasors = { live: true, t: rec.t1, values, ref: ref ? ref.name : '' };
    updateReadout();
  }
  // A run's columns: its channels', and the RMS columns made of them.
  const liveCols = (L) => L.cols.concat(Array.from(L.rms.values()), Array.from(L.made.values()), ...Array.from(L.calcs.values()).map((g) => g.cols));
  // The samples from..to-1 of an RMS column, from its channel's (the engine
  // computes them); its scale grows with them, from zero.
  function liveRmsFill(d, from, to) {
    if (to > from) S.ct.liveRms(d, d.src, d.cycle, from, to);
    const v = d.data;
    let hi = d.hi;
    for (let i = from; i < to; i++) if (v[i] > hi) hi = v[i];
    d.hi = hi;
    d.lo = Math.min(d.lo, 0);
    d.size = to;
    d.start = d.src.start;
    S.ct.sync(d);
  }

  // The same of a measured column (madeColumn): a magnitude's scale grows
  // from zero, an angle's is the whole turn.
  function liveMadeFill(d, from, to) {
    if (to > from) S.ct.liveMeasured(d, d.what, d.f0, from, to);
    if (d.angle) { d.lo = -180; d.hi = 180; } else {
      const v = d.data;
      let hi = d.hi;
      for (let i = from; i < to; i++) if (v[i] > hi) hi = v[i];
      d.hi = hi;
      d.lo = Math.min(d.lo, 0);
    }
    d.size = to;
    d.start = d.src.start;
    S.ct.sync(d);
  }

  // The same of a calculation's columns (calcColumns): the samples are given
  // to it in order, each once; its outputs' scales grow with what it gives.
  function liveCalcFill(g, from, to) {
    if (to > from) S.ct.liveCalcStep(g.handle, g.src, g.cols, from, to);
    for (const d of g.cols) {
      const v = d.data;
      let lo = d.lo, hi = d.hi;
      for (let i = from; i < to; i++) { if (v[i] < lo) lo = v[i]; if (v[i] > hi) hi = v[i]; }
      d.lo = lo;
      d.hi = hi;
      d.size = to;
      d.start = g.src[0].start;
      S.ct.sync(d);
    }
  }
  function liveCalcDrop(g) {
    S.ct.liveCalcFree(g.handle);
    for (const d of g.cols) S.ct.freeColumn(d);
  }

  // ---- the sweep: what a scope does so that the picture stands still.
  // The window is placed on the last trigger: the instant the trigger channel
  // rose through the middle of its swing. A waveform that repeats falls on
  // itself sweep after sweep, and the axis counts from the trigger, so neither
  // the curves nor the numbers move. With no trigger (a steady value, a
  // window too long to wait for, or Roll chosen) it rolls: the window ends
  // now and the axis counts back from now.
  const TRIG_MAX = 1;       // s: a longer window rolls
  const TRIG_AT = 0.5;      // where in the window the trigger is
  const TRIG_HOLD = 300;    // ms the last sweep stays when the trigger stops coming

  // The last rise of a column through the middle of its recent swing that has
  // `post` samples after it, looked for `look` samples back: its place among
  // the samples, with its fraction; null if there is none.
  function triggerIn(col, n, post, look) {
    const d = col.data, end = n - 1 - post, from = Math.max(1, end - look);
    if (end <= from) return null;
    let lo = Infinity, hi = -Infinity;
    for (let i = from - 1; i < n; i++) {
      const v = d[i];
      if (v < lo) lo = v;
      if (v > hi) hi = v;
    }
    const swing = hi - lo;
    if (!(swing > 1e-6 * Math.max(Math.abs(lo), Math.abs(hi)))) return null;      // a steady value: nothing rises
    const level = (lo + hi) / 2, low = level - 0.05 * swing;
    for (let i = end; i >= from; i--) {
      if (!(d[i] >= level && d[i - 1] < level)) continue;
      // a rise comes from well below the level, not from a ripple about it
      let j = i - 1;
      while (j > from - 1 && d[j] > low && d[j] < level) j--;
      if (d[j] <= low) return i - 1 + (level - d[i - 1]) / (d[i] - d[i - 1]);
      if (j <= from - 1) return null;
      i = j + 1;
    }
    return null;
  }

  // The instant of the sweep's trigger, and by which channel (L.trigBy).
  function liveTrigger(L) {
    if (L.trig === 'roll' || L.win > TRIG_MAX || L.size < 8) return null;
    const post = Math.ceil(L.win * (1 - TRIG_AT) / L.dt), look = Math.ceil(Math.max(2 * L.win, 0.1) / L.dt);
    const by = (ch) => {
      const col = L.rec.cols.get(ch);
      const k = col ? triggerIn(col, L.size, post, look) : null;
      return k === null ? null : col.start + k / col.rate;
    };
    let order;
    if (L.trig && L.trig !== 'auto') order = [L.trig];
    else {
      // auto: the one that triggered last; else the first shown that swings: voltages, currents, the rest
      const shown = L.rec.analog.filter((ch) => L.rec.shownA.has(ch)), unit = (ch) => L.rec.units[ch];
      order = shown.filter((ch) => unit(ch) === 'V').concat(shown.filter((ch) => unit(ch) === 'A'), shown.filter((ch) => unit(ch) !== 'V' && unit(ch) !== 'A'));
      if (L.trigBy && order.indexOf(L.trigBy) > 0) order = [L.trigBy].concat(order.filter((ch) => ch !== L.trigBy));
    }
    for (const ch of order) {
      const t = by(ch);
      if (t !== null) { L.trigBy = ch; return t; }
    }
    return null;
  }

  function liveFollow() {
    const L = S.live, now = performance.now();
    S.extent = [L.rec.t0, Math.max(L.rec.t1, L.rec.t0 + 1e-9)];
    const t = liveTrigger(L);
    if (t !== null) {
      L.sweep = 'trig';
      L.tref = t;
      L.trigAt = now;
      S.view = [t - L.win * TRIG_AT, t + L.win * (1 - TRIG_AT)];
    } else if (!(L.sweep === 'trig' && L.trig !== 'roll' && L.win <= TRIG_MAX && now - L.trigAt < TRIG_HOLD && S.view)) {
      L.sweep = 'roll';
      L.tref = L.rec.t1;
      S.view = [L.rec.t1 - L.win, L.rec.t1];
    }
    // the pointer stays where it is on the screen: the window moved under it
    if (S.pointer && S.geom) {
      S.hover = timeAt(S.pointer[0]);
      if (now - (L.readAt || 0) > 120) {
        L.readAt = now;
        updateReadout();
        showTip(S.pointer[1], S.pointer[2]);
      }
    }
    liveTrigSay(L);
  }
  // The trigger's choice, in the toolbar: what Auto took is said beside it.
  function liveTrigSay(L) {
    const sel = $('s-trig'), auto = sel.options[0];
    if (!auto) return;
    const text = 'Trigger: auto' + (L.trig === 'auto' && L.sweep === 'trig' && L.trigBy ? ' (' + L.trigBy + ')' : L.trig === 'auto' && L.win > TRIG_MAX ? ' (rolls: long window)' : L.trig === 'auto' && L.sweep === 'roll' ? ' (rolls: nothing rises)' : '');
    if (auto.textContent !== text) auto.textContent = text;
  }
  function liveTrigBy(what) {
    const L = S.live;
    if (!L || !L.rec) return;
    L.trig = what === 'roll' || what === 'auto' || L.rec.cols.has(what) ? what : 'auto';
    L.trigBy = '';
    L.trigAt = 0;
    $('s-trig').value = L.trig;
    if (L.running) { liveFollow(); redraw(); }
  }
  function liveWindow(seconds) {
    const L = S.live;
    if (!L || !(seconds > 0)) return;
    L.win = Math.min(Math.max(seconds, 4 * L.dt), L.cap * L.dt);
    const sel = $('s-win');
    sel.value = WINDOWS.indexOf(L.win) >= 0 ? String(L.win) : '';
    if (L.running) { liveFollow(); redraw(); }
  }

  function liveSay() {
    const L = S.live, el = $('live');
    if (!L) { el.hidden = true; return; }
    el.hidden = false;
    // no frame for a second: has the run ended? (asked, not waited for: the
    // stream may hold a small block back)
    const quiet = performance.now() - L.heard;
    if (L.info && L.running && !L.gone && L.state !== 2 && quiet > 1000 && performance.now() - (L.asked || 0) > 1000) {
      L.asked = performance.now();
      getJson('api/live/info?k=' + L.k).then((info) => {
        if (info.ok && L.info && info.run === L.info.run && info.state === 'ended') { L.state = 2; liveEnded(L); liveSay(); }
      }, () => {});
    }
    let text, cls = '';
    if (!L.info) text = L.bus ? 'waiting: ' + (L.why || 'no Sampled Values in ' + L.name + ' yet') : 'waiting for ' + L.name + ': start the run';
    else if (!L.running) { text = (L.ended ? 'the run ended at ' : 'frozen at ') + fmtTime(L.rec.t1); cls = 'frozen'; }
    else if (L.state === 2) text = 'the run ended at ' + fmtTime(L.rec.t1);
    else if (performance.now() - L.heard > 1500) text = 'no frame for ' + ((performance.now() - L.heard) / 1000).toFixed(0) + ' s';
    else { text = 'live  ' + (L.rec.t1 >= LONG ? fmtClock(L.rec.t1, 1) : L.rec.t1.toFixed(1) + ' s'); cls = 'on'; }
    if (el.textContent !== text) el.textContent = text;
    el.className = cls;
    $('b-save').hidden = L.running || !L.frozen;
    $('b-live').textContent = L.running ? 'Freeze' : 'Run';
    $('b-live').title = L.running ? 'Stop on what is shown, to measure it (space)' : 'Follow the run again (space)';
  }

  // The run, as the server describes it: a record made of the page's own arrays.
  function liveBegin(L, info) {
    L.info = info;
    L.dt = info.dt;
    L.n = info.channels.length;
    // what the page keeps: a minute, and no more than eight million values
    L.cap = Math.max(1024, Math.min(Math.ceil(60 / L.dt), Math.floor(8e6 / L.n)));
    L.size = 0;
    L.first = 0;       // the frame number of the first one held
    L.next = -1;
    L.state = 1;
    // its binaries by change: their names in the run's order, how many changes the page has, and the stamp it had them at
    L.digs = [];
    L.evn = 0;
    L.stamp = 0;
    L.goose = info.goose || [];
    L.gooseSaid = gooseText(L);
    L.heard = performance.now();
    const used = new Set();
    const names = info.channels.map((c) => {
      // A channel's name is its label, as in the store CTP writes of the same
      // case (P.a.v, Lf.a.i, ctl.id): the stretch frozen here and that case run
      // offline name the same thing the same way.
      const base = String(c.label || '').replace(/[\u0000-\u001f\u007f]/g, '').trim() || 'CH';
      let name = base;
      for (let k = 2; used.has(name); k++) name = base + '#' + k;
      used.add(name);
      return name;
    });
    const old = S.records.get(L.rec ? L.rec.name : '');
    const name = plainAlias(info.name || L.name) || 'live';
    // what the run says of its channels: the groups they are members of
    const groups = {};
    info.channels.forEach((c, k) => {
      if (!c.group) return;
      const g = groups[c.group] || (groups[c.group] = { set: c.set || '', channels: {} });
      g.channels[c.member || String(k)] = names[k];
    });
    const rec = {
      name, live: true, meta: { line_frequency: info.frequency || 0, sample_rate: 1 / L.dt, groups, pages: Array.isArray(info.pages) ? info.pages : [] },
      analog: names, digital: [], units: {}, f0: info.frequency || S.freq.get(name) || 0,
      events: {}, analysis: null, analyses: [], sets: [], cols: new Map(), changing: [], pwm: [], shownP: new Set(), freqArgs: [],
      shownA: new Set(), shownD: new Set(), t0: 0, t1: 0, said: '',
    };
    // (the samples are kept in the engine's memory, where it draws them from)
    for (const col of L.cols || []) S.ct.freeColumn(col);
    for (const d of (L.rms || new Map()).values()) S.ct.freeColumn(d);
    L.rms = new Map();     // channel -> the column of its RMS (rmsColumn)
    for (const d of (L.made || new Map()).values()) S.ct.freeColumn(d);
    L.made = new Map();    // what is measured -> its column (madeColumn)
    for (const g of (L.calcs || new Map()).values()) liveCalcDrop(g);
    L.calcs = new Map();   // a calculation on channels -> {handle, src, cols} (calcColumns)
    L.cols = names.map((ch, c) => {
      const col = S.ct.liveColumn(L.cap, 1 / L.dt, ch, info.channels[c].unit || '');
      rec.units[ch] = col.unit;
      rec.cols.set(ch, col);
      return col;
    });
    // its three-phase sets: the groups of three phases the run says
    for (const g of Object.values(groups)) {
      const ch = ['a', 'b', 'c'].map((m) => g.channels[m]);
      const u = ch[0] ? rec.units[ch[0]] : '';
      if (g.set === 'ac3' && ch.every((c) => c && rec.units[c] === u) && (u === 'V' || u === 'A')) rec.sets.push({ kind: u === 'V' ? 'v' : 'i', ch });
    }
    // what was chosen stays chosen, when the run that starts again has the same channels
    const kept = old ? Array.from(old.shownA).filter((ch) => names.indexOf(ch) >= 0) : [];
    for (const ch of kept.length ? kept : names.slice(0, 8)) rec.shownA.add(ch);
    rec.first = { a: new Set(rec.shownA), d: new Set(), p: new Set() };
    // (and its converters' legs, found once)
    if (old && old.live && old.pwm.every((l) => names.indexOf(l.up) >= 0 && (!l.dn || names.indexOf(l.dn) >= 0))) {
      rec.pwm = old.pwm;
      rec.shownP = old.shownP;
    }
    L.pwmAt = 0;
    if (L.rec) S.records.delete(L.rec.name);
    L.rec = rec;
    L.running = true;
    S.records.set(name, rec);
    S.layout = tabLayout();
    if (!kept.length) tabShow(rec);
    S.A = S.B = null;
    S.phasors = null;
    if (!(L.win > 0)) L.win = WINDOWS.filter((w) => w >= 6 / (rec.f0 || 50))[0];
    const trig = $('s-trig');
    trig.textContent = '';
    trig.appendChild(h('option', { value: 'auto', text: 'Trigger: auto' }));
    for (const ch of names) trig.appendChild(h('option', { value: ch, text: 'Trigger: ' + ch + ' rising' }));
    trig.appendChild(h('option', { value: 'roll', text: 'Roll: no trigger' }));
    if (!(L.trig === 'roll' || names.indexOf(L.trig) >= 0)) L.trig = 'auto';
    trig.value = L.trig;
    trig.hidden = false;
    L.trigBy = '';
    L.sweep = 'roll';
    L.tref = 0;
    L.trigAt = 0;
    liveWindow(L.win);
    refreshAll();
    updateReadout();
  }

  function liveAppend(L, b) {
    let n = b.n, skip = 0;
    const stride = b.nch + b.nst;
    if (b.first !== L.next || n >= L.cap) {      // frames were skipped: what is held does not join what comes
      if (n > L.cap) { skip = n - L.cap; n = L.cap; }
      L.size = 0;
      L.first = b.first + skip;
    } else if (L.size + n > L.cap) {             // full: the oldest go
      const drop = Math.min(L.size, Math.max(L.size + n - L.cap, L.cap >> 3));
      for (const col of liveCols(L)) col.data.copyWithin(0, drop, L.size);
      L.size -= drop;
      L.first += drop;
    }
    for (let c = 0; c < L.n; c++) {
      const col = L.cols[c], d = col.data;
      let lo = col.lo, hi = col.hi, o = L.size;
      for (let i = 0, r = skip * stride + c; i < n; i++, r += stride) {
        const v = b.rows[r];
        d[o++] = v;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
      }
      col.lo = lo;
      col.hi = hi;
      col.size = L.size + n;
      col.start = L.first * L.dt;
      S.ct.sync(col);
    }
    for (const d of L.rms.values()) liveRmsFill(d, L.size, L.size + n);
    if (L.made.size > 0) S.ct.liveFresh();
    for (const d of L.made.values()) liveMadeFill(d, L.size, L.size + n);
    for (const g of L.calcs.values()) liveCalcFill(g, L.size, L.size + n);
    L.size += n;
    L.next = b.first + b.n;
    L.rec.t0 = L.first * L.dt;
    L.rec.t1 = (L.first + L.size - 1) * L.dt;
    if (L.running && L.rec.pwm.length === 0) livePwm(L);
    if (L.running) { liveFollow(); liveShrink(L); livePhasors(L); }
    S.dirty = true;
  }
  // A scale grows at once with what comes, and comes back by itself: a
  // column whose window has stayed under half of what its scale holds for
  // SHRINK_AFTER ms is scaled again to what the window shows (a fault's
  // currents gone, the load's come back to sight). Looked at ten times a second.
  const SHRINK_AFTER = 2000;
  function liveShrink(L) {
    const now = performance.now();
    if (!S.view || now - (L.shrunkAt || 0) < 100) return;
    L.shrunkAt = now;
    for (const col of liveCols(L)) {
      if (!(col.hi >= col.lo) || col.angle) continue;
      const e = S.ct.envelope(col, S.view[0], S.view[1], 1).data;
      const held = Math.max(Math.abs(col.lo), Math.abs(col.hi));
      if (!(e[1] >= e[0]) || Math.max(Math.abs(e[0]), Math.abs(e[1])) >= 0.5 * held) { col.small = 0; continue; }
      if (!col.small) { col.small = now; continue; }
      if (now - col.small < SHRINK_AFTER) continue;
      col.lo = col.src ? Math.min(e[0], 0) : e[0];
      col.hi = e[1];
      col.small = 0;
      S.ct.sync(col);
    }
  }
  // The converters' legs among the channels of the run: looked for twice a
  // second, until there are some, for its first seconds.
  function livePwm(L) {
    const now = performance.now();
    if (L.size * L.dt < 0.05 || now - (L.pwmAt || 0) < 500 || (L.pwmTries || 0) > 20) return;
    L.pwmAt = now;
    L.pwmTries = (L.pwmTries || 0) + 1;
    const rec = L.rec, maybe = rec.analog.filter((ch) => rec.units[ch] !== 'V' && rec.units[ch] !== 'A');
    const legs = S.ct.pwm(maybe.map((ch) => ({ col: rec.cols.get(ch).id, name: ch })));
    if (legs.length === 0) return;
    rec.pwm = legs;
    for (const l of legs.slice(0, 6)) rec.shownP.add(l.name);
    buildPanels();
    renderSide();
    renderReadout();
  }

  async function liveBlock(L, b) {
    if (!L.info || b.run !== L.info.run || b.nch !== L.n) {     // the program started again
      const info = await getJson('api/live/info?k=' + L.k);
      if (!info.ok || info.run !== b.run || info.channels.length !== b.nch) return;   // between two starts: the next block
      liveBegin(L, info);
    }
    const was = L.state;
    L.state = b.state;
    if (b.n > 0) {
      L.heard = performance.now();
      liveAppend(L, b);
    }
    // (asked before the run is said to have ended: what is frozen then has them all)
    if (b.stamp !== L.stamp) await liveEvents(L);
    // said when it changes, not at the next tick of a timer (a page in the
    // background, or a busy one, has its timers held back)
    if (L.state !== was) liveSay();
    if (L.state === 2) liveEnded(L);
  }
  // The run's binaries by change (a bus's GOOSE): those there are, and the
  // changes the page has not got yet, each with the time it was made. They
  // are off the frames: a change is where its time says, between two samples.
  async function liveEvents(L) {
    let j;
    try { j = await getJson('api/live/events?k=' + L.k + '&from=' + L.evn); } catch (e) { return; }
    if (!j.ok || !L.info || j.run !== L.info.run) return;
    const rec = L.rec;
    let fresh = false;
    j.digitals.forEach((d, k) => {
      if (k < L.digs.length) return;
      L.digs.push(d.name);
      rec.digital.push(d.name);
      rec.events[d.name] = { initial: d.initial ? 1 : 0, transitions: [] };
      if (rec.shownD.size < 8) rec.shownD.add(d.name);     // (a run's are few, and the one awaited has not changed yet)
      fresh = true;
    });
    for (const [ch, t, v] of j.events) {
      const name = L.digs[ch], ev = rec.events[name];
      if (!ev) continue;
      if (rec.changing.indexOf(name) < 0) { rec.changing.push(name); fresh = true; }
      ev.transitions.push([t, v ? 1 : 0]);
      changesText.delete(ev);
    }
    // what is older than the samples held: how the binary was before them
    for (const name of L.digs) {
      const ev = rec.events[name];
      let old = 0;
      while (old < ev.transitions.length && ev.transitions[old][0] < rec.t0) old++;
      if (old === 0) continue;
      ev.initial = ev.transitions[old - 1][1];
      ev.transitions.splice(0, old);
      changesText.delete(ev);
    }
    L.evn = j.next;
    L.stamp = j.stamp;
    L.goose = j.goose || [];
    const said = gooseText(L);
    if (fresh || said !== L.gooseSaid) {
      L.gooseSaid = said;
      buildPanels();
      renderSide();
      renderReadout();
    }
    S.dirty = true;
  }
  // The GOOSE heard beside the stream, a line a control block
  const gooseLines = (L) => (L.goose || []).map((g) => 'GOOSE ' + g.name + ' (APPID ' + g.APPID + '): ' +
    (g.booleans === g.members ? g.booleans + ' booleans' : g.booleans + ' booleans of its ' + g.members + ' members') +
    (g.simulation ? ', simulated: a test\'s, not the plant\'s' : '') +
    (g.silent ? ', silent for more than twice its time allowed to live' : ''));
  const gooseText = (L) => gooseLines(L).join('\n');

  // The run has ended: what the page holds is frozen by itself, a record the
  // engine reads, with its fault shown if it finds one. Once a run: followed
  // again by hand, the same ended run is not frozen again. A new run is
  // followed by itself (see liveStart).
  function liveEnded(L) {
    if (!L.running || !L.info || L.endedRun === L.info.run || L.size < 2) return;
    L.endedRun = L.info.run;
    liveToggle();
    L.ended = true;
    const made = S.records.get(L.frozen);
    if (made && made.analysis && made.analysis.found) showFault();
    liveSay();
  }

  // Read the stream until it ends or is stopped. 'stopped': by the page;
  // 'none': no run there; 'gone': the program that serves the page is not there.
  async function liveRead(L) {
    const ctl = new AbortController();
    L.stop = ctl;
    let res;
    try {
      res = await fetch('api/live/stream?k=' + L.k + '&back=' + Math.max(L.win || 0, 1), { signal: ctl.signal, cache: 'no-store' });
    } catch (e) {
      return ctl.signal.aborted ? 'stopped' : 'gone';
    }
    if (!res.ok || !res.body) return 'none';
    const reader = res.body.getReader();
    let buf = new Uint8Array(1 << 16), have = 0;
    for (;;) {
      let chunk;
      try { chunk = await reader.read(); } catch (e) { return ctl.signal.aborted ? 'stopped' : 'gone'; }
      if (chunk.done) return ctl.signal.aborted ? 'stopped' : 'gone';
      if (have + chunk.value.length > buf.length) {
        const more = new Uint8Array(Math.max(2 * buf.length, have + chunk.value.length));
        more.set(buf.subarray(0, have));
        buf = more;
      }
      buf.set(chunk.value, have);
      have += chunk.value.length;
      // the whole blocks it holds
      let off = 0;
      while (have - off >= 40) {
        const dv = new DataView(buf.buffer, off, 40);
        if (dv.getUint32(0, true) !== 0x3142484f) throw new Error('what came is not the live stream');
        const n = dv.getUint32(4, true), nch = dv.getUint32(28, true), nst = dv.getUint32(32, true);
        const size = 40 + n * 8 * (nch + nst);
        if (have - off < size) break;
        const block = {
          n, nch, nst,
          first: Number(dv.getBigUint64(8, true)),
          run: dv.getBigUint64(16, true).toString(16).padStart(16, '0'),
          state: dv.getUint32(24, true),
          stamp: dv.getUint32(36, true),     // of its binaries by change: it moves when there is one more to ask for
          rows: n > 0 ? new Float64Array(buf.slice(off + 40, off + size).buffer) : null,
        };
        off += size;
        if (ctl.signal.aborted) return 'stopped';
        await liveBlock(L, block);
      }
      if (off > 0) { buf.copyWithin(0, off, have); have -= off; }
    }
  }

  async function liveStart(k, what) {
    const L = S.live = { k, name: what.name, bus: !!what.bus, info: null, rec: null, running: true, win: 0, cols: [], heard: performance.now(), frozen: '' };
    $('b-live').hidden = false;
    $('s-win').hidden = false;
    $('b-fit').hidden = true;
    const sel = $('s-win');
    sel.textContent = '';
    sel.appendChild(h('option', { value: '', text: 'window' }));
    for (const w of WINDOWS) sel.appendChild(h('option', { value: String(w), text: w < 1 ? w * 1000 + ' ms' : w + ' s' }));
    setInterval(liveSay, 200);
    liveSay();
    // space freezes and runs, wherever the keyboard is (but in a control of the page)
    document.addEventListener('keydown', (e) => {
      if (e.key !== ' ' || /^(INPUT|SELECT|TEXTAREA|BUTTON)$/.test(e.target.tagName || '')) return;
      e.preventDefault();
      liveToggle();
    });
    const nap = (ms) => new Promise((done) => setTimeout(done, ms));
    (async () => {
      for (;;) {
        if (!L.running) {
          // frozen: the run goes on without the page; but frozen because it
          // ended, a new run is followed by itself
          if (L.ended && !L.gone) {
            const info = await getJson('api/live/info?k=' + k).catch(() => null);
            if (info && info.ok && L.info && info.run !== L.info.run && L.ended) { liveToggle(); L.info = null; continue; }
            await nap(600);
          } else await nap(100);
          continue;
        }
        let how;
        try {
          if (!L.info) {
            const info = await getJson('api/live/info?k=' + k);
            if (!info.ok) { L.why = info.error || ''; await nap(700); continue; }
            liveBegin(L, info);
            status('');
          }
          L.reads = (L.reads || 0) + 1;     // (how often the stream was opened, and why it last ended: asked by the tests)
          how = await liveRead(L);
          L.how = how;
        } catch (e) {
          how = /fetch|network/i.test(e.message || '') ? 'gone' : 'none';
          if (how === 'none') status(e.message, true);
        }
        if (how === 'gone') {
          status('the program that served this page has stopped: what is shown stays', true);
          L.gone = true;
          liveSay();
          return;
        }
        if (how === 'none') { L.info = L.info && L.size ? L.info : null; await nap(700); }
      }
    })();
  }

  // Freeze: the stretch the page holds becomes a record in the engine. Run:
  // the record is put away and the page follows the run again.
  function liveToggle() {
    const L = S.live;
    if (!L || !L.info) return;
    if (L.running) {
      if (L.size < 2) return;
      L.running = false;
      S.phasors = null;      // (the last cycle's: of the run as it went)
      if (L.stop) L.stop.abort();
      try {
        liveToRecord(L);
      } catch (e) {
        status('frozen, and not measured: ' + e.message, true);
      }
    } else {
      if (L.gone) return status('the program that served this page has stopped: what is shown stays', true);
      if (L.frozen) {
        const chosen = S.records.get(L.frozen);
        if (chosen) L.rec.shownA = new Set(Array.from(chosen.shownA).filter((ch) => L.rec.analog.indexOf(ch) >= 0));
        if (chosen) L.rec.shownP = chosen.shownP;
        if (chosen) L.rec.shownD = new Set(Array.from(chosen.shownD).filter((n) => L.rec.digital.indexOf(n) >= 0));
        S.ct.forget();
        S.ct.run(['rm', L.frozen]);
        S.ct.remove(L.dir);
        S.records.delete(L.frozen);
        L.frozen = '';
      }
      for (const col of liveCols(L)) { col.size = 0; col.lo = Infinity; col.hi = -Infinity; S.ct.sync(col); }
      // (a calculation begins again with the run: what it remembered was the other's)
      for (const g of L.calcs.values()) { S.ct.liveCalcFree(g.handle); g.handle = S.ct.liveCalc(g.which, g.src[0].rate, g.f0); }
      L.size = 0;
      L.next = -1;
      L.ended = false;
      S.records.set(L.rec.name, L.rec);
      S.A = S.B = null;
      S.phasors = null;
      L.running = true;
      refreshAll();
      updateReadout();
      status('');
    }
    liveSay();
  }

  // The frozen stretch, out of the page: one COMTRADE file (the 2013 .cff,
  // float32), written by the engine's own export and handed to the browser.
  function liveSave() {
    const L = S.live;
    if (!L || !L.frozen) return;
    const rec = S.records.get(L.frozen);
    const stem = L.frozen + '_' + L.rec.t0.toFixed(3) + 's';
    try {
      S.ct.mkdirs('/out');
      S.ct.ask(['select', L.frozen, '-a', 'all']);     // (export writes what is selected: all of it)
      S.ct.ask(['export', L.frozen, '--cff', '/out/' + stem + '.cff'].concat(rec && rec.freqArgs.length ? rec.freqArgs : []));
      const bytes = S.ct.readFile('/out/' + stem + '.cff');
      const url = URL.createObjectURL(new Blob([bytes], { type: 'application/octet-stream' }));
      const a = h('a', { href: url, download: stem + '.cff' });
      document.body.appendChild(a);
      a.click();
      a.remove();
      setTimeout(() => URL.revokeObjectURL(url), 10000);
      S.ct.remove('/out/' + stem + '.cff');
      L.saved = { name: stem + '.cff', bytes: bytes.length };
      status('saved ' + stem + '.cff: open it with comtrader open, or drop it on this page');
    } catch (e) {
      status(e.message, true);
    }
  }

  function liveToRecord(L) {
    const ct = S.ct, rec = L.rec, name = rec.name;
    const f0 = S.freq.get(name) || rec.f0 || 0;
    L.dir = '/live/' + name;
    ct.remove(L.dir);
    const meta = {
      format: 'comtrader-meta', version: 1, record: name,
      time: { type: 'uniform', start: L.first * L.dt, step: L.dt, samples: L.size, unit: 's' },
      analog: {}, digital: {},
      live: { name: L.name, run: L.info.run, first_frame: L.first, epoch_ms: L.info.epoch_ms },
    };
    if (f0) meta.line_frequency = f0;
    if (L.info.epoch_ms > 0) {
      // when its first sample was taken, by the clock of the computer that runs it (UTC)
      const d = new Date(L.info.epoch_ms + L.first * L.dt * 1000), two = (v) => String(v).padStart(2, '0');
      const micro = String(Math.round(((L.info.epoch_ms + L.first * L.dt * 1000) % 1000 + 1000) % 1000 * 1000)).padStart(6, '0');
      const stamp = two(d.getUTCDate()) + '/' + two(d.getUTCMonth() + 1) + '/' + d.getUTCFullYear() + ',' +
        two(d.getUTCHours()) + ':' + two(d.getUTCMinutes()) + ':' + two(d.getUTCSeconds()) + '.' + micro.slice(0, 6);
      meta.timestamps = { first_sample: stamp, trigger: stamp };
    }
    // the kinds of channel CTP tells apart (the ring gives CTP's number), and
    // the groups the run says, as a CTP store writes them
    const KINDS = ['node_voltage', 'branch_voltage', 'branch_current', 'tacs', 'models', 'machine'];
    if (rec.meta.groups && Object.keys(rec.meta.groups).length) meta.groups = rec.meta.groups;
    if (rec.meta.pages.length) meta.pages = rec.meta.pages;
    if (L.info.sv) {
      // a stream of Sampled Values: what 61850 says of it, as the capture
      // opened says it (meta.sv); the samples and the lost ones, this stretch's
      const sv = meta.sv = {};
      for (const key of ['svID', 'APPID', 'source_mac', 'datSet', 'confRev', 'smpRate', 'rate_from', 'variant', 'asdus_per_frame', 'quality_bits', 'synchronized'])
        if (L.info.sv[key] !== undefined) sv[key] = L.info.sv[key];
      let lost = 0;
      for (let i = 0; i < L.size; i++) if (L.cols.every((col) => col.data[i] !== col.data[i])) lost++;
      sv.samples = L.size;
      sv.lost = lost;
    }
    const files = new Set();
    L.cols.forEach((col, c) => {
      const part = col.data.subarray(0, L.size);
      // the column's file, by the store's rule (P.a.v -> P.a.v.f64; ':' and ' ' as '_'), and nothing that is a path
      let stem = col.channel.replace(/[: ]/g, '_').replace(/[\/\\]/g, '_').replace(/^\.+/, '_') || 'CH';
      for (let k = 2; files.has(stem); k++) stem = stem.replace(/#\d+$/, '') + '#' + k;
      files.add(stem);
      const file = stem + '.f64';
      ct.writeFile(L.dir + '/' + file, new Uint8Array(part.buffer, part.byteOffset, part.byteLength));
      // (of the samples there are: one lost on a bus is NaN)
      let lo = Infinity, hi = -Infinity, sum = 0, there = 0;
      for (let i = 0; i < part.length; i++) {
        const v = part[i];
        if (v !== v) continue;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
        sum += v;
        there++;
      }
      meta.analog[col.channel] = { file, dtype: '<f8', samples: L.size, unit: col.unit, index: c };
      if (there > 0) meta.analog[col.channel].stats = { abs_max: Math.max(Math.abs(lo), Math.abs(hi)), max: hi, min: lo, mean: sum / there };
      // (said when it agrees with the unit: 0 is also what a writer that says nothing leaves)
      const k = L.info.channels[c].kind, kind = KINDS[k];
      if (kind && (k >= 3 || (col.unit === 'V' && k <= 1) || (col.unit === 'A' && k === 2))) meta.analog[col.channel].kind = kind;
    });
    if (rec.digital.length > 0) {
      // its binaries by change, as the store keeps them: how each was at the
      // stretch's first sample, and its changes in the stretch
      const t0 = L.first * L.dt, t1 = (L.first + L.size - 1) * L.dt, digital = {};
      meta.digital = { channels: {}, file: 'digital.json' };
      for (const name of rec.digital) {
        let initial = rec.events[name].initial;
        const transitions = [];
        for (const [t, v] of rec.events[name].transitions) {
          if (t < t0) initial = v;
          else if (t <= t1) transitions.push([t, v]);
        }
        digital[name] = { initial, transitions };
        meta.digital.channels[name] = {};
      }
      ct.writeFile(L.dir + '/digital.json', new TextEncoder().encode(JSON.stringify(digital)));
      // the control blocks they are of: what does not change of each (as meta.goose of the capture opened)
      meta.goose = (L.goose || []).map((g) => {
        const said = {};
        for (const key of ['gocbRef', 'goID', 'datSet', 'APPID', 'source_mac', 'confRev', 'members', 'booleans', 'timeAllowedtoLive_ms', 'simulation'])
          if (g[key] !== undefined) said[key] = g[key];
        return said;
      });
    }
    ct.writeFile(L.dir + '/meta.json', new TextEncoder().encode(JSON.stringify(meta)));
    if (!ct.exists('/work/.comtrader')) ct.ask(['init']);
    ct.forget();
    ct.run(['rm', name]);
    ct.ask(['open', L.dir, '--as', name]);
    const view = S.view.slice();
    S.records.delete(name);
    const made = loadRecord(name);
    made.analog.sort((p, q) => rec.analog.indexOf(p) - rec.analog.indexOf(q));     // in the run's own order
    made.shownA = new Set(Array.from(rec.shownA).filter((ch) => made.analog.indexOf(ch) >= 0));
    if (rec.digital.length > 0) made.shownD = new Set(Array.from(rec.shownD).filter((n) => made.digital.indexOf(n) >= 0));
    L.frozen = name;
    refreshAll();
    S.view = view;
    redraw();
    status(made.analysis && made.analysis.found ? 'frozen: ' + made.analysis.fault.type + ' fault found in this stretch' : 'frozen: click for a cursor, then measure');
  }

  // ------------------------------------------------------------- start
  // A link can say what to show: ?t0=&t1= the window (or fault=1), a= b= the
  // cursors, autoy=1, rms=1 phasors=1 seq=1 calc=NAME,... (what is measured under the voltages and the
  // currents), show=REC.CH,... more channels, hide=REC.CH,..., freq=60 for a
  // record that does not say its frequency.
  function applyLink(q) {
    const num = (name) => (q.get(name) !== null && q.get(name) !== '' && isFinite(Number(q.get(name))) ? Number(q.get(name)) : null);
    if (num('freq') !== null) {
      let again = false;
      for (const rec of Array.from(S.records.values())) {
        if (rec.meta.line_frequency) continue;
        S.freq.set(rec.name, num('freq'));
        rec.cols.clear();
        again = true;
      }
      if (again) {
        S.ct.forget();
        for (const rec of Array.from(S.records.values())) { rec.cols.clear(); if (!rec.meta.line_frequency) loadRecord(rec.name); }
        refreshAll();
      }
    }
    if (q.get('tab') !== null && (q.get('tab') === '' || pagesOf().has(q.get('tab')))) tabTo(q.get('tab'));
    for (const [param, add] of [['show', true], ['hide', false]]) {
      for (const ref of (q.get(param) || '').split(',').filter(Boolean)) {
        for (const rec of S.records.values()) {
          const ch = ref.indexOf(rec.name + '.') === 0 ? ref.slice(rec.name.length + 1) : S.records.size === 1 ? ref : null;
          if (ch === null) continue;
          const set = rec.analog.indexOf(ch) >= 0 ? rec.shownA : rec.digital.indexOf(ch) >= 0 ? rec.shownD : null;
          const leg = rec.pwm.find((l) => l.name === ch) || legOf(rec, ch);
          if (leg && set !== rec.shownA) { if (add) rec.shownP.add(leg.name); else rec.shownP.delete(leg.name); }
          else if (set) { if (add) set.add(ch); else set.delete(ch); }
        }
      }
    }
    if (q.get('show') || q.get('hide')) refreshAll();
    if (q.get('autoy') === '1') { S.autoY = true; $('c-autoy').checked = true; }
    if (q.get('rms') === '1' && !S.rms) { $('c-rms').checked = true; setRms(true); }
    if (q.get('phasors') === '1' && !S.meas.phasors) setMeasured('phasors', true);
    if (q.get('seq') === '1' && !S.meas.sequences) setMeasured('sequences', true);
    for (const name of (q.get('calc') || '').split(',').filter(Boolean)) if (!S.calcs.has(name)) setCalc(name, true);
    if (num('t0') !== null && num('t1') !== null && S.extent) setView(num('t0'), num('t1'));
    if (q.get('fault') === '1') showFault();
    S.A = num('a') === null ? null : snap(num('a'));
    S.B = num('b') === null ? null : snap(num('b'));
    askPhasors();
    updateReadout();
    redraw();
  }

  // The RMS of a cycle under the voltages and the currents, or not.
  function setRms(on) {
    S.rms = !!on;
    $('c-rms').checked = S.rms;
    if (!S.rms && S.rmsSaid) { S.rmsSaid = ''; status(''); }
    const view = S.view && S.view.slice();
    refreshAll();
    if (view && !(S.live && S.live.running)) { S.view = view; redraw(); }
  }

  // The phasors' magnitudes and angles ('phasors'), or the sequences' of each
  // three-phase set ('sequences'), under the voltages and the currents, or not.
  function setMeasured(which, on) {
    S.meas[which] = !!on;
    $('c-phasors').checked = S.meas.phasors;
    $('c-seq').checked = S.meas.sequences;
    if (!on && S.rmsSaid) { S.rmsSaid = ''; status(''); }
    const view = S.view && S.view.slice();
    refreshAll();
    if (view && !(S.live && S.live.running)) { S.view = view; redraw(); }
  }

  // A calculation the page was built with (calcs/), drawn under the voltages
  // and the currents, or not. Each has a box by its name beside the others.
  function setCalc(name, on) {
    if (!S.ct.calcs().some((c) => c.name === name)) { status('this page was not built with a calculation named ' + name, true); return; }
    if (on) S.calcs.add(name); else S.calcs.delete(name);
    for (const box of document.querySelectorAll('#calc-boxes input')) box.checked = S.calcs.has(box.value);
    if (!on && S.rmsSaid) { S.rmsSaid = ''; status(''); }
    const view = S.view && S.view.slice();
    refreshAll();
    if (view && !(S.live && S.live.running)) { S.view = view; redraw(); }
  }
  function calcBoxes() {
    const box = $('calc-boxes');
    box.textContent = '';
    for (const c of S.ct.calcs()) {
      const input = h('input', { type: 'checkbox', value: c.name });
      input.addEventListener('change', (e) => setCalc(c.name, e.target.checked));
      box.appendChild(h('label', { class: 'check', title: c.about + ' (a calculation this page was built with)' }, input, h('span', { text: c.name })));
    }
  }

  function theme(name) {
    document.documentElement.dataset.theme = name;
    readColors();
    paintKeys();
    renderReadout();
    redraw();
  }

  const embedded = new URLSearchParams(location.search);
  async function boot() {
    readColors();
    if (window.matchMedia) window.matchMedia('(prefers-color-scheme: dark)').addEventListener('change', () => { readColors(); paintKeys(); renderReadout(); redraw(); });
    wirePlot();
    $('b-open').addEventListener('click', () => $('f-open').click());
    $('b-open2').addEventListener('click', () => $('f-open').click());
    const take = (files) => (S.dropTo ? Promise.resolve(S.dropTo(Array.from(files))) : openFiles(files)).catch((err) => status(err.message, true));
    $('f-open').addEventListener('change', (e) => { take(e.target.files); e.target.value = ''; });
    $('tabs').addEventListener('keydown', tabKey);
    $('b-fit').addEventListener('click', showAll);
    $('b-fault').addEventListener('click', showFault);
    $('c-autoy').addEventListener('change', (e) => { S.autoY = e.target.checked; redraw(); });
    $('c-rms').addEventListener('change', (e) => setRms(e.target.checked));
    $('c-phasors').addEventListener('change', (e) => setMeasured('phasors', e.target.checked));
    $('c-seq').addEventListener('change', (e) => setMeasured('sequences', e.target.checked));
    $('c-table').addEventListener('change', (e) => { $('readout').hidden = !e.target.checked; redraw(); });
    $('b-live').addEventListener('click', () => liveToggle());
    $('b-save').addEventListener('click', () => liveSave());
    $('s-win').addEventListener('change', (e) => liveWindow(Number(e.target.value)));
    $('s-trig').addEventListener('change', (e) => liveTrigBy(e.target.value));
    $('b-side').addEventListener('click', () => {
      $('b-side').setAttribute('aria-pressed', String(document.body.classList.toggle('side')));
      redraw();
    });
    $('b-theme').addEventListener('click', () => {
      const dark = document.documentElement.dataset.theme
        ? document.documentElement.dataset.theme === 'dark'
        : window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches;
      theme(dark ? 'light' : 'dark');
    });
    let depth = 0;
    window.addEventListener('dragenter', (e) => { e.preventDefault(); depth++; document.body.classList.add('over'); });
    window.addEventListener('dragleave', () => { if (--depth <= 0) { depth = 0; document.body.classList.remove('over'); } });
    window.addEventListener('dragover', (e) => e.preventDefault());
    window.addEventListener('drop', (e) => {
      e.preventDefault();
      depth = 0;
      document.body.classList.remove('over');
      if (S.served && S.served.mode !== 'files') return;
      if (e.dataTransfer && e.dataTransfer.files) take(e.dataTransfer.files);
    });
    status('starting…');
    S.ct = await Comtrader.create(ComtraderEngine);
    calcBoxes();
    status('');
    if (embedded.get('embed') === '1') document.body.classList.add('embed');
    const q = embedded;
    if (/^https?:$/.test(location.protocol) && q.get('k')) await serve(q.get('k'));
    applyLink(q);
    requestAnimationFrame(frame);
    document.body.dataset.ready = '1';
  }

  // what a test, or a curious reader with the console open, may look at
  // A page that holds the viewer and changes the project in the engine (the
  // demonstrator's terminal) has it read again with follow(show): the
  // records named in show, or as `comtrader view` chooses.
  const follow = (show) => loadServed({ mode: 'project', show: show || [] });
  window.comtraderViewer = { S, openFiles, setView, commandText, spanCommand, theme, drawNow: draw, liveToggle, liveWindow, liveSave, liveTrigBy, setRms, setMeasured, setCalc, setLayout, tabTo, goTo, showSignal, hasSignal, follow, axisSet, axesEdit: (on) => { S.axesEdit = !!on; renderSide(); redraw(); }, axesOf: (rec, ch) => axesOf(S.records.get(rec), ch), layoutSpec, layoutSave };
  window.comtraderViewer.ready = boot().catch((e) => { status(e && e.message ? e.message : String(e), true); document.body.dataset.ready = 'failed'; });
})();
