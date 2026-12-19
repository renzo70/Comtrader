// A Firefox with no window, driven over WebDriver BiDi (the browser's own
// remote protocol, over a WebSocket: nothing to install but Firefox and
// node 22 or later): what tests/viewer.js uses to open the page, move the
// pointer over it and read what it shows. The browser runs on a profile of
// its own, made for the run and removed after it.
'use strict';
const { spawn } = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');

class Browser {
  static async start(port, width, height) {
    const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'ct-ff-'));
    const proc = spawn(process.env.FIREFOX || 'firefox', ['--headless', '--no-remote', '--profile', profile, '--remote-debugging-port=' + port,
                                   '--width=' + width, '--height=' + height, 'about:blank'], { stdio: 'ignore' });
    const b = new Browser();
    b.proc = proc; b.profile = profile; b.id = 0; b.waiting = new Map(); b.log = [];
    for (let k = 0; k < 100; k++) {
      try { await b.connect('ws://127.0.0.1:' + port + '/session'); break; } catch (e) { await new Promise((r) => setTimeout(r, 200)); }
    }
    if (!b.ws) throw new Error('firefox did not answer');
    await b.send('session.new', { capabilities: {} });
    const tree = await b.send('browsingContext.getTree', {});
    b.ctx = tree.contexts[0].context;
    await b.send('session.subscribe', { events: ['log.entryAdded'] });
    await b.send('browsingContext.setViewport', { context: b.ctx, viewport: { width, height } });
    return b;
  }
  connect(url) {
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(url);
      ws.onopen = () => { this.ws = ws; resolve(); };
      ws.onerror = () => reject(new Error('no'));
      ws.onmessage = (m) => {
        const d = JSON.parse(m.data);
        if (d.type === 'event' && d.method === 'log.entryAdded') this.log.push(d.params.level + ': ' + d.params.text);
        const w = this.waiting.get(d.id);
        if (!w) return;
        this.waiting.delete(d.id);
        if (d.type === 'error') w.reject(new Error(d.error + ': ' + d.message)); else w.resolve(d.result);
      };
    });
  }
  send(method, params) {
    const id = ++this.id;
    return new Promise((resolve, reject) => {
      this.waiting.set(id, { resolve, reject });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }
  async go(url) { await this.send('browsingContext.navigate', { context: this.ctx, url, wait: 'complete' }); }
  async eval(expression) {
    const r = await this.send('script.evaluate', { expression, target: { context: this.ctx }, awaitPromise: true, resultOwnership: 'none', serializationOptions: { maxObjectDepth: 6 } });
    if (r.type === 'exception') throw new Error(r.exceptionDetails.text);
    return r.result;
  }
  // a JSON value out of the page
  async json(expression) { const r = await this.eval('JSON.stringify(' + expression + ')'); return r.value === undefined ? undefined : JSON.parse(r.value); }
  async ready(ms) {
    const t = Date.now();
    for (;;) {
      const v = await this.json('document.body && document.body.dataset.ready || ""');
      if (v) return v;
      if (Date.now() - t > (ms || 20000)) throw new Error('the page did not get ready');
      await new Promise((r) => setTimeout(r, 100));
    }
  }
  async shot(file) {
    const r = await this.send('browsingContext.captureScreenshot', { context: this.ctx });
    fs.writeFileSync(file, Buffer.from(r.data, 'base64'));
  }
  async pointer(actions) {
    await this.send('input.performActions', { context: this.ctx, actions: [{ type: 'pointer', id: 'mouse', parameters: { pointerType: 'mouse' }, actions }] });
  }
  move(x, y) { return this.pointer([{ type: 'pointerMove', x: Math.round(x), y: Math.round(y) }]); }
  click(x, y) { return this.pointer([{ type: 'pointerMove', x: Math.round(x), y: Math.round(y) }, { type: 'pointerDown', button: 0 }, { type: 'pointerUp', button: 0 }]); }
  drag(x0, y0, x1, y1) {
    return this.pointer([{ type: 'pointerMove', x: Math.round(x0), y: Math.round(y0) }, { type: 'pointerDown', button: 0 },
                         { type: 'pointerMove', x: Math.round((x0 + x1) / 2), y: Math.round(y1), duration: 50 }, { type: 'pointerMove', x: Math.round(x1), y: Math.round(y1), duration: 50 }, { type: 'pointerUp', button: 0 }]);
  }
  // the same with the shift key down
  shiftDrag(x0, y0, x1, y1) {
    const k = [{ type: 'keyDown', value: '\uE008' }], pause = { type: 'pause' };
    const p = [pause, { type: 'pointerMove', x: Math.round(x0), y: Math.round(y0) }, { type: 'pointerDown', button: 0 },
               { type: 'pointerMove', x: Math.round((x0 + x1) / 2), y: Math.round((y0 + y1) / 2), duration: 50 }, { type: 'pointerMove', x: Math.round(x1), y: Math.round(y1), duration: 50 }, { type: 'pointerUp', button: 0 }];
    for (let i = 0; i < p.length; i++) k.push(pause);
    k.push({ type: 'keyUp', value: '\uE008' });
    return this.send('input.performActions', { context: this.ctx, actions: [{ type: 'key', id: 'kbd', actions: k }, { type: 'pointer', id: 'mouse', parameters: { pointerType: 'mouse' }, actions: p }] });
  }
  async wheel(x, y, deltaY, deltaX) {
    await this.send('input.performActions', { context: this.ctx, actions: [{ type: 'wheel', id: 'wheel', actions: [{ type: 'scroll', x: Math.round(x), y: Math.round(y), deltaX: deltaX || 0, deltaY }] }] });
  }
  async keys(list, mods) {
    const actions = [];
    for (const m of mods || []) actions.push({ type: 'keyDown', value: m });
    for (const k of list) { actions.push({ type: 'keyDown', value: k }); actions.push({ type: 'keyUp', value: k }); }
    for (const m of mods || []) actions.push({ type: 'keyUp', value: m });
    await this.send('input.performActions', { context: this.ctx, actions: [{ type: 'key', id: 'kbd', actions }] });
  }
  async stop() {
    try { this.ws.close(); } catch (e) { /* gone */ }
    this.proc.kill();
    await new Promise((r) => setTimeout(r, 300));
    fs.rmSync(this.profile, { recursive: true, force: true });
  }
}
module.exports = { Browser };
