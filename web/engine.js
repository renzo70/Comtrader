// Comtrader's engine for JavaScript: the commands and the library, compiled
// to WebAssembly (Comtrader/wasm/Api.cpp), behind a few calls.
//
//     const ct = await Comtrader.create(ComtraderEngine);   // the factory of comtrader_engine.js
//     ct.writeFile('/in/fault.cfg', bytes); ct.writeFile('/in/fault.dat', bytes);
//     ct.run(['init']);
//     ct.run(['open', '/in/fault.cfg', '--as', 'f']);
//     const a = ct.run(['analyze', 'f', '--json']).json;     // what the command prints
//     const ia = ct.column('f', 'IAW');                      // a channel, in project time
//     const env = ct.envelope(ia, 0.05, 0.25, 1200);         // min, max of 1200 screen columns
//
// The engine holds a file system of its own, in memory: a project lives in
// /work (the working directory), the records' files wherever they are
// written. Nothing leaves the page.
(function (root, factory) {
  if (typeof module === 'object' && module.exports) module.exports = factory();
  else root.Comtrader = factory();
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';

  class Engine {
    constructor(module, out, err) {
      this.m = module;
      this._out = out;
      this._err = err;
      this._scratch = 0;       // a buffer in the module's memory for the envelopes
      this._scratchSize = 0;
    }

    // Run a command: its arguments as the command line takes them. Returns
    // {code, out, err}, and json when --json was asked for and it printed one.
    run(args) {
      for (const a of args) {
        if (typeof a !== 'string' || a.indexOf('\n') >= 0) throw new Error('an argument is a string of one line');
      }
      this._out.length = 0;
      this._err.length = 0;
      let code;
      try {
        code = this.m.ccall('ct_run', 'number', ['string'], [args.join('\n')]);
      } catch (e) {
        // the module itself stopped: nothing more can be asked of it
        this.dead = true;
        throw new Error('the engine stopped in "' + args[0] + '": ' + (e && e.message ? e.message : e));
      }
      const res = { code, out: this._out.join('\n'), err: this._err.join('\n') };
      if (args.indexOf('--json') >= 0 && this._out.length > 0) {
        try { res.json = JSON.parse(this._out[this._out.length - 1]); } catch (e) { /* not JSON: out has it */ }
      }
      return res;
    }

    // As run, for a command that must work: its --json, or an Error with what it said.
    ask(args) {
      const withJson = args.indexOf('--json') >= 0 ? args : args.concat(['--json']);
      const r = this.run(withJson);
      if (r.json && r.json.ok !== false && r.code === 0) return r.json;
      throw new Error((r.json && r.json.error) || r.err.replace(/^error: /, '') || r.out || ('comtrader ' + args[0] + ' failed'));
    }

    // ---- the engine's files
    // A project served from Windows (comtrader view there) names its files
    // as Windows does: C:\data\fault.cfg, or ..\data\fault.cfg. From here
    // on the engine takes them so: \ as /, and a drive (C:) as a directory
    // at the top, /C:/data/fault.cfg, wherever in a path it comes (a name
    // of a drive joined to the working directory starts again there).
    windowsPaths() {
      const FS = this.m.FS;
      if (FS._windowsPaths) return;
      const look = FS.lookupPath;
      const drive = /(?:^|\/)([A-Za-z]):(?=\/|$)/g;
      const local = (p) => {
        if (typeof p !== 'string') return p;
        const q = p.replace(/\\/g, '/');
        let at = -1;
        for (let m; (m = drive.exec(q)) !== null;) at = m.index + (m[0][0] === '/' ? 1 : 0);
        if (at < 0) return q;
        return '/' + q[at].toUpperCase() + q.slice(at + 1);
      };
      FS.lookupPath = function (path, opts) { return look.call(FS, local(path), opts); };
      FS._windowsPaths = local;
    }
    mkdirs(dir) {
      const FS = this.m.FS;
      if (FS._windowsPaths) dir = FS._windowsPaths(dir);
      let cur = '';
      for (const part of dir.split('/')) {
        if (part === '') continue;
        cur += '/' + part;
        if (!FS.analyzePath(cur).exists) FS.mkdir(cur);
      }
    }
    writeFile(path, bytes) {
      const slash = path.lastIndexOf('/');
      if (slash > 0) this.mkdirs(path.slice(0, slash));
      this.m.FS.writeFile(path, bytes);
    }
    readFile(path) { return this.m.FS.readFile(path); }                    // Uint8Array
    readText(path) { return this.m.FS.readFile(path, { encoding: 'utf8' }); }
    exists(path) { return this.m.FS.analyzePath(path).exists; }
    list(dir) { return this.m.FS.readdir(dir).filter((n) => n !== '.' && n !== '..'); }
    chdir(dir) { this.mkdirs(dir); this.m.FS.chdir(dir); }
    remove(path) {
      const FS = this.m.FS;
      const info = FS.analyzePath(path);
      if (!info.exists) return;
      if (FS.isDir(info.object.mode)) {
        for (const name of this.list(path)) this.remove(path + '/' + name);
        FS.rmdir(path);
      } else {
        FS.unlink(path);
      }
    }

    // ---- a channel's samples
    // A channel of a record of the project ("IAW", or a sum "IAW+IAX"), in
    // project time: {id, size, rate, start, unit}. Sample i is at start + i / rate.
    column(record, channel) {
      const m = this.m;
      const id = m.ccall('ct_column', 'number', ['string', 'string'], [record, channel]);
      if (id < 0) throw new Error(m.UTF8ToString(m._ct_error()));
      return {
        id, record, channel,
        size: m._ct_size(id),
        rate: m._ct_rate(id),
        start: m._ct_start(id),
        unit: m.UTF8ToString(m._ct_unit(id)),
      };
    }

    // The samples i0 <= i < i1 of a column, where they lie in the engine's
    // memory: to be read now, not kept (the memory moves when it grows).
    samples(col, i0, i1) {
      const m = this.m;
      const a = Math.max(0, i0 === undefined ? 0 : i0), b = Math.min(col.size, i1 === undefined ? col.size : i1);
      const ptr = m._ct_data(col.id);
      return new Float64Array(m.HEAPF64.buffer, ptr + 8 * a, Math.max(0, b - a));
    }

    // The least and the greatest of a column in each of n screen columns
    // over the project time t0..t1: {count, data}, data[2k] and data[2k+1]
    // for column k (NaN where the channel has no sample), count the samples
    // in the stretch. data is to be read now, not kept: the next call reuses it.
    envelope(col, t0, t1, n) {
      const m = this.m;
      if (this._scratchSize < 2 * n) {
        if (this._scratch) m._free(this._scratch);
        this._scratchSize = 2 * Math.max(n, 2048);
        this._scratch = m._malloc(4 * this._scratchSize);
      }
      const count = m._ct_envelope(col.id, t0, t1, n, this._scratch);
      return { count, data: new Float32Array(m.HEAPF32.buffer, this._scratch, 2 * n) };
    }

    // The RMS of the cycle that ends at each sample of a record's column
    // (`cycle` samples to a cycle), as a column of its own, made once: what
    // a figure's "transform": "rms" draws.
    rms(col, cycle) {
      const m = this.m, id = m._ct_rms(col.id, cycle);
      if (id < 0) throw new Error(m.UTF8ToString(m._ct_error()));
      return { id, record: col.record, channel: col.channel, size: m._ct_size(id), rate: m._ct_rate(id), start: m._ct_start(id), unit: col.unit };
    }
    // The same of a live column, as it comes: the samples from..to-1 of dst
    // (a live column of the same room) from those of src.
    liveRms(dst, src, cycle, from, to) { this.m._ct_live_rms(dst.id, src.id, cycle, from, to); }

    // A column measured from others, sample by sample, as `phasor --series`
    // measures (its cosine filter). what: {kind, a, b, c, ref} with kind
    //   0 the RMS of the phasor of column a, 1 its angle from ref's,
    //   2, 3, 4 the RMS of the positive, negative and zero sequence of a, b, c,
    //   5, 6, 7 their angles from ref's (degrees; none where there is nothing).
    // Of a record's columns: a column of its own, made once.
    measured(what, f0) {
      const m = this.m, id = (c) => (c ? c.id : -1);
      const made = m._ct_measured(what.kind, id(what.a), id(what.b), id(what.c), id(what.ref), f0);
      if (made < 0) throw new Error(m.UTF8ToString(m._ct_error()));
      return { id: made, record: what.a.record, size: m._ct_size(made), rate: m._ct_rate(made), start: m._ct_start(made) };
    }
    // Of a run's, as they come: the samples from..to-1 of dst. liveFresh()
    // first, each time samples have come or the columns have moved.
    liveFresh() { this.m._ct_live_fresh(); }
    liveMeasured(dst, what, f0, from, to) {
      const id = (c) => (c ? c.id : -1);
      this.m._ct_live_measured(dst.id, what.kind, id(what.a), id(what.b), id(what.c), id(what.ref), f0, from, to);
    }

    // ---- the calculations the page was built with (calcs/, calc/Calc.hpp):
    // [{name, about, inputs: [name], outputs: [{name, unit}]}].
    calcs() {
      if (!this._calcs) this._calcs = JSON.parse(this.m.UTF8ToString(this.m._ct_calcs()));
      return this._calcs;
    }
    _ints(list) {
      const m = this.m, ptr = m._malloc(4 * Math.max(1, list.length));
      new Int32Array(m.HEAPU8.buffer, ptr, list.length).set(list);
      return ptr;
    }
    // One of them (its place in calcs()) over a record's columns: a column
    // for each output, made once.
    calc(which, inputs, f0) {
      const m = this.m, n = this.calcs()[which].outputs.length;
      const ins = this._ints(inputs.map((c) => c.id)), ids = this._ints(new Array(n).fill(-1));
      const ok = m._ct_calc(which, ins, f0 || 0, ids);
      const made = Array.from(new Int32Array(m.HEAPU8.buffer, ids, n));
      m._free(ins);
      m._free(ids);
      if (!ok) throw new Error(m.UTF8ToString(m._ct_error()));
      return made.map((id) => ({ id, record: inputs[0].record, size: m._ct_size(id), rate: m._ct_rate(id), start: m._ct_start(id) }));
    }
    // On a run's columns, as they come: liveCalc() begins one (a handle),
    // liveCalcStep() gives it the samples from..to-1 of its inputs, in order
    // and each once, and writes its outputs' columns; liveCalcFree().
    liveCalc(which, rate, f0) {
      const h = this.m._ct_live_calc_new(which, rate, f0 || 0);
      if (h < 0) throw new Error('the calculation could not begin');
      return h;
    }
    liveCalcStep(handle, inputs, outputs, from, to) {
      const m = this.m, ins = this._ints(inputs.map((c) => c.id)), outs = this._ints(outputs.map((c) => c.id));
      m._ct_live_calc_step(handle, ins, inputs.length, outs, outputs.length, from, to);
      m._free(ins);
      m._free(outs);
    }
    liveCalcFree(handle) { this.m._ct_live_calc_free(handle); }

    // The phasor of the cycle of a column that ends before sample `end`, as
    // `comtrader phasor --at` measures it: {rms, angle} (degrees, as of the
    // cycle's first sample), or null when there is no whole cycle there. Of
    // a record's column or of a live one.
    phasor(col, f0, end) {
      const m = this.m;
      if (!this._two) this._two = m._malloc(16);
      if (!m._ct_phasor(col.id, f0, end, this._two)) return null;
      const v = m.HEAPF64.subarray(this._two >> 3, (this._two >> 3) + 2);
      return { rms: v[0], angle: v[1] };
    }

    // Forget the columns read: after the project's records changed. The
    // objects column() gave are no longer good.
    forget() { this.m._ct_forget(); }

    // ---- a live run's column: room for cap samples at rate, in the
    // engine's memory, so that it draws them as it draws a record's. The
    // page writes col.data (a view made again at each use: the memory moves
    // when it grows) and says what it holds with sync().
    liveColumn(cap, rate, channel, unit) {
      const m = this.m, id = m._ct_live_new(cap, rate);
      if (id < 0) throw new Error('no room for a live channel');
      const ptr = () => m._ct_data(id);
      return {
        id, live: true, channel, unit, cap, rate, start: 0, size: 0, lo: Infinity, hi: -Infinity,
        get data() { return new Float64Array(m.HEAPF64.buffer, ptr(), cap); },
      };
    }
    sync(col) { this.m._ct_live_set(col.id, col.size, col.start, col.lo, col.hi); }
    freeColumn(col) { this.m._ct_live_free(col.id); }

    // ---- the plot, drawn by the engine (view/Scope.hpp). scene(): what it
    // shows, when that changes; frame(): the window, cursors and pointer of
    // a frame. Gives {width, height, pixels, geometry}: pixels RGBA, to be
    // put on a canvas now (the next frame reuses them).
    scene(json) {
      const m = this.m;
      if (!m.ccall('ct_view_scene', 'number', ['string'], [json])) throw new Error(m.UTF8ToString(m._ct_error()));
    }
    frame(json) {
      const m = this.m;
      const ptr = m.ccall('ct_view_frame', 'number', ['string'], [json]);
      if (!ptr) throw new Error(m.UTF8ToString(m._ct_error()));
      const width = m._ct_view_width(), height = m._ct_view_height();
      return {
        width, height,
        pixels: new Uint8ClampedArray(m.HEAPU8.buffer, ptr, 4 * width * height),
        geometry: JSON.parse(m.UTF8ToString(m._ct_view_geometry())),
      };
    }
    // The converters' legs among columns: [{col, name}, ...] -> [{name, group, up, dn, period}, ...]
    pwm(columns) {
      const m = this.m;
      return JSON.parse(m.UTF8ToString(m.ccall('ct_pwm', 'number', ['string'], [JSON.stringify({ columns })]))).legs;
    }
    // A converter's leg of the scene (panel, leg: their places in it) at an
    // instant: {duty (NaN: blocked), frequency, state}; null if there is none.
    leg(panel, leg, t) {
      const m = this.m, p = m._malloc(24);
      const ok = m._ct_view_leg(panel, leg, t, p);
      const [duty, frequency, state] = ok ? m.HEAPF64.subarray(p >> 3, (p >> 3) + 3) : [NaN, 0, 0];
      m._free(p);
      return ok ? { duty, frequency, state } : null;
    }
  }

  // `factory` is what comtrader_engine.js defines (ComtraderEngine).
  async function create(factory) {
    const out = [], err = [];
    const module = await factory({ print: (s) => out.push(s), printErr: (s) => err.push(s) });
    const engine = new Engine(module, out, err);
    engine.chdir('/work');
    return engine;
  }

  return { create };
});
