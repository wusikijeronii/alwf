(async () => {
  function check(condition, message) {
    if (!condition) throw new Error(message);
  }
  let step = 'bridge';
  try {
    check(await alwf.ready(), step);
    for (const msg of [null, [], {handler: 1}, {handler: null}]) {
      if (window.chrome?.webview) chrome.webview.postMessage(msg);
      else webkit.messageHandlers.handler.postMessage(JSON.stringify(msg));
    }
    for (const code of [200, 201, 202, 204, 400, 403, 404, 409, 422, 500]) {
      step = 'status ' + code;
      const r = await fetch('/status?' + code);
      check(r.status === code && r.ok === (code < 400), 'got ' + r.status);
      if (code === 204) check(await r.text() === '', 'body');
      else {
        check(r.headers.get('x-test') === 'ok', 'header');
        check(r.headers.get('Content-Type')?.includes('application/json'), 'content type');
        check((await r.json()).test, 'json');
      }
    }
    for (const [url, method, status] of [['/missing','GET',404], ['/status','POST',405],
        ['/status','PATCH',405], ['/status','GET',500], ['/exception','GET',500]]) {
      step = method + ' ' + url;
      const r = await fetch(url, {method, headers: {Accept:'application/json'}});
      check(r.status === status && (await r.json()).error, 'error ' + r.status);
      if (status === 405) check(r.headers.get('Allow') === 'GET', 'Allow');
    }
    if (window.checkAssets) {
      step = 'static';
      for (const n of [1, 2]) {
        const r = await fetch('/hello.txt?v=' + n);
        check(r.ok && (await r.text()).trim() === 'ALWF', 'static asset');
      }
    }
    step = 'empty';
    check((await (await fetch('/empty')).arrayBuffer()).byteLength === 0, step);
    step = 'binary';
    const body = Uint8Array.from({length: 262145}, (_, i) => i % 256);
    const echo = await fetch('/echo', {method:'POST', headers:{'X-Session':'42'}, body});
    const bytes = new Uint8Array(await echo.arrayBuffer());
    check(bytes.length === body.length && bytes.every((v,i) => v === body[i]), 'length ' + bytes.length);
    step = 'events';
    await new Promise((resolve, reject) => {
      const timeout = setTimeout(() => reject(Error('timeout')), 4000);
      let count = 0;
      alwf.on('progress', msg => {
        if (msg.data !== ++count) reject(Error('order'));
        if (count === 3) { clearTimeout(timeout); resolve(); }
      });
      alwf.emit('worker', {handler:'wrong'});
    });
    step = 'navigation';
    const original = location.href;
    location.assign('https://alwf.invalid/');
    await new Promise(resolve => setTimeout(resolve, 150));
    check(location.href === original, 'external navigation');
    alwf.emit('done', {result:'ok'});
  } catch (e) {
    alwf.emit('done', {result:step + ': ' + e.message});
  }
})();
