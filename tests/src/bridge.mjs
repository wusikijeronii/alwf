import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import vm from 'node:vm';

const source = await readFile(new URL('../../src/alwf.js', import.meta.url), 'utf8');
for (const backend of ['none', 'webkit', 'webview2']) {
  let sent, receive;
  const errors = [];
  const window = {};
  if (backend === 'webkit') {
    window.webkit = { messageHandlers: { handler: { postMessage: raw => { sent = JSON.parse(raw); } } } };
    receive = msg => window.__alwf_receive(msg);
  } else if (backend === 'webview2') {
    window.chrome = { webview: {
      postMessage: msg => { sent = msg; },
      addEventListener: (_, fn) => { receive = msg => fn({ data: msg }); }
    } };
  }
  vm.runInNewContext(source, { window, console: { warn() {}, error: (...args) => errors.push(args) } });
  const api = window.alwf;
  assert.equal(await api.ready(), backend !== 'none');
  assert.equal(api.emit('open', {handler:'bad', event:'bad', name:'bad', data:42}), backend !== 'none');
  if (backend === 'none') continue;
  assert.deepEqual([sent.handler, sent.event, sent.name, sent.data], ['open','open','open',42]);
  const values = [];
  api.once('change', () => { throw Error('subscriber'); });
  const off = api.on('change', msg => values.push(msg.data));
  receive({handler:'change', data:1});
  receive({handler:'change', data:2});
  off();
  receive({handler:'change', data:3});
  assert.deepEqual(values, [1,2]);
  assert.equal(errors.length, 1);
}
