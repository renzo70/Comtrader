// Put the page together as one file that holds everything it needs:
//     node web/build.js build-wasm/comtrader_engine.js web/dist/comtrader.html
// viewer.html with its styles, the engine (the WebAssembly inside it), its
// wrapper and the viewer written into it. The file opens from the disk, with
// no server, and is what `comtrader view` serves.
//
//     node web/build.js --demo build-wasm/comtrader_engine.js OUT.html
// The demonstrator: demo.html, a terminal with comtrader beside the same
// viewer, the record of examples/1-comtrade open in it, and an agent's
// session on that record (demo-flow.json) to play.
'use strict';
const fs = require('fs');
const path = require('path');

const argv = process.argv.slice(2);
// --agent URL: the service that lets a visitor ask an agent (the demonstrator only)
const agentAt = argv.indexOf('--agent');
const agentUrl = agentAt >= 0 ? argv.splice(agentAt, 2)[1] : '';
const demo = argv[0] === '--demo';
const [engine, out] = demo ? argv.slice(1) : argv;
if (!engine || !out) {
  console.error('usage: node web/build.js [--demo [--agent URL]] ENGINE.js OUT.html');
  process.exit(2);
}
const here = __dirname;
const read = (f) => fs.readFileSync(f, 'utf8');
// a script written into a page must not hold the tag that ends it
const script = (text) => text.replace(/<\/(script)/gi, '<\\/$1');
const viewer = read(path.join(here, 'viewer.html'));
const parts = {
  'css': read(path.join(here, 'viewer.css')),
  'engine-module': script(read(engine)),
  'engine': script(read(path.join(here, 'engine.js'))),
  'viewer': script(read(path.join(here, 'viewer.js'))),
};
// what the page plays of a recorded session: the questions, the commands, the answers
const flowOf = (f) => ({
  recorded: f.recorded,
  steps: f.steps.map((s) => ({ question: s.question, commands: s.commands, answer: s.answer })),
});
let html = viewer;
if (demo) {
  // the viewer's own markup, from viewer.html: what is between <body> and its scripts
  const body = /<body[^>]*>([\s\S]*?)<script>/.exec(viewer);
  if (!body) throw new Error('viewer.html: no <body> before its scripts');
  const ex = path.join(here, '..', 'examples', '1-comtrade');
  const files = {};
  for (const name of ['sel421_ag_fault.cfg', 'sel421_ag_fault.dat']) {
    files[name] = fs.readFileSync(path.join(ex, name)).toString('base64');
  }
  html = read(path.join(here, 'demo.html')).split('<!--{{viewer-body}}-->').join(body[1].trim());
  Object.assign(parts, {
    'demo-css': read(path.join(here, 'demo.css')),
    'example': 'window.comtraderExample = ' + JSON.stringify({ files }) + ';',
    // an agent's session on that record (its checks are tests/flow.js's)
    'flow': 'window.comtraderFlow = ' + script(JSON.stringify(flowOf(JSON.parse(read(path.join(here, 'demo-flow.json')))))) + ';',
    'terminal': script(read(path.join(here, 'terminal.js'))),
    // without it, no box to ask in: the page asks no one
    'agent': 'window.comtraderAgent = ' + (agentUrl ? script(JSON.stringify({ url: agentUrl })) : 'null') + ';',
  });
}
// the page sends nothing anywhere (default-src 'none'), but to the agent's service when it has one
if (demo && agentUrl) {
  const csp = "img-src data: blob:\">";
  if (html.split(csp).length !== 2) throw new Error('demo.html: its Content-Security-Policy does not end in ' + csp);
  html = html.split(csp).join("img-src data: blob:; connect-src " + new URL(agentUrl).origin + "\">");
}
for (const [name, text] of Object.entries(parts)) {
  const mark = '/*{{' + name + '}}*/';
  if (html.indexOf(mark) < 0) throw new Error((demo ? 'demo.html' : 'viewer.html') + ' has no ' + mark);
  html = html.split(mark).join(text);
}
fs.mkdirSync(path.dirname(path.resolve(out)), { recursive: true });
fs.writeFileSync(out, html);
console.log(out + ': ' + (html.length / 1048576).toFixed(2) + ' MB');
