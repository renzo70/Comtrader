// The pictures of the viewer for this example's README, taken in a Firefox
// with no window (../../tests/web/bidi.js drives it: nothing to install but
// Firefox and node 22 or later).
//
//     node shots.js COMTRADER OUTDIR
'use strict';
const fs = require('fs');
const path = require('path');
const { spawn, execFileSync } = require('child_process');
const { Browser } = require('../../tests/web/bidi.js');

const [ct, out] = process.argv.slice(2).map((p) => path.resolve(p));
const here = __dirname;
const wait = (ms) => new Promise((r) => setTimeout(r, ms));

(async () => {
  // `comtrader view` on this project, on a free port
  const srv = spawn(ct, ['view', '--no-browser', '--json', '--port', '0'], { cwd: here, stdio: ['ignore', 'pipe', 'inherit'] });
  const url = await new Promise((resolve, reject) => {
    srv.stdout.once('data', (d) => resolve(JSON.parse(String(d).split('\n')[0]).url));
    srv.once('exit', () => reject(new Error('comtrader view ended')));
  });
  const W = 1400, H = 820;
  const b = await Browser.start(9300 + Math.floor(Math.random() * 400), W, H);
  try {
    await b.send('browsingContext.setViewport', { context: b.ctx, viewport: { width: W, height: H }, devicePixelRatio: 2 });
    const until = async (expr, ms) => {
      const t = Date.now();
      while (Date.now() - t < (ms || 20000)) { if (await b.json('!!(' + expr + ')')) return; await wait(100); }
      throw new Error('the page did not get to: ' + expr);
    };
    const shot = async (name) => { await b.move(5, H - 5); await wait(500); await b.shot(path.join(out, name + '.png')); console.log('wrote ' + path.join(path.basename(out), name + '.png')); };

    // 1. what the page shows when it opens
    await b.go(url);
    await b.ready(30000);
    await until('comtraderViewer.S.records.has("sel") && comtraderViewer.S.records.get("sel").analyses.length > 0');
    await shot('open');

    // 2. a link: the fault, cursor A on the cycle the analysis measured, B on the clearing; the table on
    await b.go(url + '&fault=1&a=0.1525&b=0.1865');
    await b.ready(30000);
    await until('comtraderViewer.S.A !== null');
    await b.json('(document.getElementById("c-table").click(), 1)');
    await until('document.querySelector("#readout tbody tr td:nth-child(7)") && document.querySelector("#readout tbody tr td:nth-child(7)").textContent !== ""');
    await shot('cursors');
    await b.json('(document.getElementById("c-table").click(), 1)');
    await b.json('(document.getElementById("plot").focus(), 1)');
    await b.keys(['\uE00C', '\uE00C']);      // Escape twice: B, then A
    await until('comtraderViewer.S.A === null');

    // 3. a record opened in the terminal shows in the open page; a tab of the currents of both
    execFileSync(ct, ['open', '../2-two-records/sel421_ab_1705.cfg', '--as', 'f1705'], { cwd: here });
    execFileSync(ct, ['analyze', 'f1705', '--save'], { cwd: here });
    await until('comtraderViewer.S.records.has("f1705") && comtraderViewer.S.records.get("f1705").analyses.length > 0', 20000);
    await b.json('(comtraderViewer.setView(-0.05, 0.45), 1)');
    await b.json('(document.querySelector("#tabs .tabnew").click(), 1)');
    await until('document.activeElement && document.activeElement.classList.contains("tabname")');
    await b.keys(Array.from('currents').concat(['\uE007']));
    // in the side, each record's channels: the three currents on, the rest off
    for (let n = 0; n < 200; n++) {
      const left = await b.json(`(() => {
        for (const l of document.querySelectorAll('#side .rec label.chan')) {
          const input = l.querySelector('input'), name = l.querySelector('.name').textContent;
          if (input.checked !== ['IAW', 'IBW', 'ICW'].includes(name)) { input.click(); return 1; }
        }
        return 0;
      })()`);
      if (!left) break;
    }
    await wait(300);
    await shot('tabs');
  } finally {
    await b.stop();
    srv.kill();
  }
})().catch((e) => { console.error(e.message); process.exit(1); });
