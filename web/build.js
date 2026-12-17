// Put the page together as one file that holds everything it needs:
//     node web/build.js build-wasm/comtrader_engine.js web/dist/comtrader.html
// viewer.html with its styles, the engine (the WebAssembly inside it), its
// wrapper and the viewer written into it. The file opens from the disk, with
// no server, and is what `comtrader view` serves.
'use strict';
const fs = require('fs');
const path = require('path');

const [engine, out] = process.argv.slice(2);
if (!engine || !out) {
  console.error('usage: node web/build.js ENGINE.js OUT.html');
  process.exit(2);
}
const here = __dirname;
const read = (f) => fs.readFileSync(f, 'utf8');
// a script written into a page must not hold the tag that ends it
const script = (text) => text.replace(/<\/(script)/gi, '<\\/$1');
const parts = {
  'css': read(path.join(here, 'viewer.css')),
  'engine-module': script(read(engine)),
  'engine': script(read(path.join(here, 'engine.js'))),
  'viewer': script(read(path.join(here, 'viewer.js'))),
};
let html = read(path.join(here, 'viewer.html'));
for (const [name, text] of Object.entries(parts)) {
  const mark = '/*{{' + name + '}}*/';
  if (html.indexOf(mark) < 0) throw new Error('viewer.html has no ' + mark);
  html = html.split(mark).join(text);
}
fs.mkdirSync(path.dirname(path.resolve(out)), { recursive: true });
fs.writeFileSync(out, html);
console.log(out + ': ' + (html.length / 1048576).toFixed(2) + ' MB');
