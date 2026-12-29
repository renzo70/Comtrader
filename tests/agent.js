// The demonstrator's box to ask an agent, against a service that stands in
// for the real one: it answers as the Messages API does (the agent runs a
// command, then says what it found) and keeps the limit of two questions.
// The page is the demonstrator, given this service's address the way
// --agent writes it.
//
//     node tests/agent.js build-wasm/demo/index.html
//
// Needs Firefox (tests/web/bidi.js drives it, with no window).
'use strict';
const fs = require('fs');
const path = require('path');
const http = require('http');
const { Browser } = require('./web/bidi.js');

const page = path.resolve(process.argv[2]);
const wait = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
function check(ok, what) {
  if (!ok) failed++;
  console.log((ok ? 'ok    ' : 'FAIL  ') + what);
}

// ---- the stand-in service: two questions a visitor, the agent's one tool
const LIMIT = 2;
const asked = new Map();
const bodies = [];
let served = '';   // the page, from the same place (a page opened from the disk may not ask)
const service = http.createServer((req, res) => {
  if (req.method === 'GET') { res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' }); return res.end(served); }
  const head = { 'Access-Control-Allow-Origin': '*', 'Access-Control-Allow-Headers': 'Content-Type', 'Content-Type': 'application/json' };
  if (req.method === 'OPTIONS') { res.writeHead(204, head); return res.end(); }
  let text = '';
  req.on('data', (d) => { text += d; });
  req.on('end', () => {
    const body = JSON.parse(text);
    bodies.push(body);
    const last = body.messages[body.messages.length - 1];
    const n = asked.get(body.visitor) || 0;
    let reply;
    if (typeof last.content === 'string') {
      // a question: counted
      if (n >= LIMIT) reply = { error: 'no questions left', left: 0 };
      else {
        asked.set(body.visitor, n + 1);
        reply = { left: LIMIT - n - 1, message: { role: 'assistant', stop_reason: 'tool_use', content: [
          { type: 'text', text: 'I will look at the fault.' },
          { type: 'tool_use', id: 'tu' + bodies.length, name: 'comtrader', input: { args: n === 0 ? 'analyze sel' : 'phasor sel.IAW --at 0.15' } }] } };
      }
    } else {
      // what the command printed, back: the agent says what it read there
      const got = last.content[0].content.split('\n').find((l) => /fault|sel\.IAW/.test(l)) || '';
      reply = { left: LIMIT - n, message: { role: 'assistant', stop_reason: 'end_turn', content: [{ type: 'text', text: 'From the record: ' + got.trim() }] } };
    }
    res.writeHead(200, head);
    res.end(JSON.stringify(reply));
  });
});

(async () => {
  await new Promise((r) => service.listen(0, '127.0.0.1', r));
  const url = 'http://127.0.0.1:' + service.address().port + '/ask';
  const html = fs.readFileSync(page, 'utf8');
  // where --agent writes the service's address (null without it)
  const mark = /window\.comtraderAgent = (null|\{"url":"[^"]*"\});/;
  check(mark.test(html), 'the demonstrator says in one place whom it asks');
  served = html.replace(mark, () => 'window.comtraderAgent = ' + JSON.stringify({ url }) + ';');
  // and its policy lets it reach that service alone, as --agent writes it
  const csp = /img-src data: blob:(; connect-src [^"]*)?">/;
  check(csp.test(served), 'its policy says where it may send');
  served = served.replace(csp, 'img-src data: blob:; connect-src ' + new URL(url).origin + '">');

  const b = await Browser.start(9900 + Math.floor(Math.random() * 90), 1400, 900);
  const until = async (expr, ms) => {
    const t = Date.now();
    for (;;) {
      if (await b.json('!!(' + expr + ')')) return true;
      if (Date.now() - t > (ms || 15000)) return false;
      await wait(100);
    }
  };
  const lines = () => b.json('Array.from(document.querySelectorAll("#t-log .l, #t-log .ans")).map(l => l.textContent)');
  const askIn = async (q) => {
    await b.eval('(() => { const f = Array.from(document.querySelectorAll("#t-log .ask-in")).pop(); f.value = ' + JSON.stringify(q) + '; f.nextSibling.click(); })()');
  };
  try {
    await b.go(url.replace(/ask$/, 'index.html'));
    check((await until('document.body.dataset.term === "1"', 30000)), 'the page starts');
    check(await b.json('document.querySelectorAll("#t-log .ask-in").length === 1 && /2 questions left/.test(document.querySelector("#t-log .ask-in").placeholder)'),
          'with a box to ask in: 2 questions left');
    check(/the samples do not/.test((await lines()).join('\n')), 'and says, before, what goes out');

    // the first: the agent runs analyze here, sees what it printed, answers
    await askIn('What fault is this?');
    check(await until('document.querySelectorAll("#t-log .ask-in").length === 2', 30000), 'asked: the agent answers, and the box is offered again');
    const said = (await lines()).join('\n');
    check(/you  What fault is this\?/.test(said) && /~ \$ comtrader analyze sel\n/.test(said), 'the question, then the agent\'s command, run in the terminal as typed');
    check(/agentFrom the record: fault\s+AG \(phase a to ground\)/.test(said), 'and its answer, from what that command printed: ' + (said.match(/agentFrom the record: .*/) || [''])[0]);
    const first = bodies[0].messages[0].content;
    check(/^What fault is this\?\n\n\(The project in this page, from comtrader status:\)\n/.test(first) && /sel/.test(first), 'what went out first: the question and the project\'s status');
    const result = bodies[1].messages[2].content[0];
    check(result.type === 'tool_result' && result.tool_use_id === 'tu1' && /^sel\s+50 Hz/.test(result.content) && result.content.indexOf('fault') > 0,
          'then the text analyze printed, as the tool\'s result, and nothing else');
    check(await b.json('/1 question left/.test(Array.from(document.querySelectorAll("#t-log .ask-in")).pop().placeholder)'), '1 question left');

    // the second: the conversation goes on; then none left
    await askIn('And the current in phase a?');
    check(await until('/No questions left/.test(document.getElementById("t-log").textContent)', 30000), 'the second asked: no questions left');
    const said2 = (await lines()).join('\n');
    check(/~ \$ comtrader phasor sel\.IAW --at 0\.15\n/.test(said2) && /agentFrom the record: sel\.IAW: /.test(said2), 'its command ran, its answer came');
    check(bodies[2].messages.length === 5 && bodies[2].messages[4].content === 'And the current in phase a?', 'the second goes with the first conversation');
    check(await b.json('document.querySelectorAll("#t-log .ask-in:not([disabled])").length === 0'), 'no box to ask in any more');
    check(/^Install Comtrader for me/.test(await b.json('Array.from(document.querySelectorAll("#t-log .ask-text")).pop().textContent')), 'but what to give one\'s own agent');
    // the service keeps the limit, whatever the page does
    await b.eval('comtraderTerminal.ask("A third?")');
    check(await until('/no questions left/.test(document.getElementById("t-log").textContent)', 15000), 'a third, sent anyway: the service says no questions left');
    check(bodies.length === 5, 'and the agent was not asked: ' + bodies.length + ' requests');
    // the commands go on
    await b.keys(Array.from('comtrader info sel').concat(['\uE007']));
    check(await until('/station/.test(document.getElementById("t-log").lastChild.textContent + Array.from(document.querySelectorAll("#t-log .l")).slice(-12).map(l => l.textContent).join())', 15000), 'and the commands go on');
    check(b.log.filter((l) => /^error/.test(l)).length === 0, 'nothing in the browser\'s console' + (b.log.length ? ': ' + b.log.slice(0, 3).join('; ') : ''));
  } catch (e) {
    check(false, 'the test ran to its end: ' + (e && e.stack ? e.stack : e));
  } finally {
    await b.stop();
    service.close();
  }
  console.log(failed ? failed + ' failed' : 'all passed');
  process.exit(failed ? 1 : 0);
})();
