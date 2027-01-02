// Exercise the actual --js-library function with Node's real fetch and HTTP server.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const http = require('node:http');
const https = require('node:https');
const { once } = require('node:events');

(async () => {
  let downgradeHits = 0;
  const handler = async (req, res) => {
    if (req.url === '/downgraded') ++downgradeHits;
    if (req.url === '/downgrade') { res.writeHead(302, { Location: base + '/downgraded' }); res.end(); return; }
    if (req.url === '/drop') { req.socket.destroy(); return; }
    if (req.url === '/slow') { setTimeout(() => res.end('late'), 150); return; }
    if (req.url === '/slow-body') {
      res.writeHead(200); res.write('a');
      setTimeout(() => res.end('late'), 150); return;
    }
    if (req.url === '/redirect') { res.writeHead(302, { Location: '/get' }); res.end(); return; }
    if (req.url === '/large') { res.end(Buffer.alloc(1024 * 1024, 65)); return; }
    if (req.url === '/limited') { res.end(Buffer.alloc(1025, 65)); return; }
    if (req.url === '/nul') { res.end(Buffer.from([65, 0, 255, 66])); return; }
    if (req.url === '/missing') { res.writeHead(404, 'Not Here', { 'X-Test': 'present' }); res.end('missing'); return; }
    let body = [];
    for await (const chunk of req) body.push(chunk);
    res.setHeader('content-type', 'application/json');
    res.end(JSON.stringify({ method: req.method, header: req.headers['x-test'], body: Buffer.concat(body).toString('hex') }));
  };
  const server = http.createServer(handler);
  const secure = https.createServer({ cert: fs.readFileSync(process.argv[2]), key: fs.readFileSync(process.argv[3]) }, handler);
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const base = 'http://127.0.0.1:' + server.address().port;
  secure.listen(0, '127.0.0.1');
  await once(secure, 'listening');
  const secureBase = 'https://127.0.0.1:' + secure.address().port;
  const heap = new Uint8Array(32 * 1024 * 1024);
  let cursor = 16, allocated = new Set(), failAlloc = false, callbacks = new Map(), next = 1;
  const alloc = bytes => {
    if (failAlloc) return 0;
    const p = cursor; cursor += bytes.length + 1;
    heap.set(bytes, p); heap[p + bytes.length] = 0; allocated.add(p); return p;
  };
  const str = p => { let end = p; while (heap[end]) ++end; return Buffer.from(heap.slice(p, end)).toString(); };
  let library, fetchImpl = fetch, lastUrl, lastTimeout;
  let timers = new Set();
  const context = {
    addToLibrary: x => { library = x; }, UTF8ToString: str, HEAPU8: heap,
    stringToUTF8OnStack: s => alloc(Buffer.from(s)),
    lengthBytesUTF8: s => Buffer.byteLength(s),
    stringToUTF8: (s, p) => { heap.set(Buffer.from(s), p); heap[p + Buffer.byteLength(s)] = 0; },
    _malloc: n => alloc(new Uint8Array(n)), _free: p => allocated.delete(p),
    fetch: (url, options) => { lastUrl = url; return fetchImpl(url, options); },
    AbortController, TextEncoder, Uint8Array, Error, Promise,
    setTimeout: (fn, ms) => { lastTimeout = ms; const id = setTimeout(() => { timers.delete(id); fn(); }, ms); timers.add(id); return id; },
    clearTimeout: id => { timers.delete(id); clearTimeout(id); },
      _js_fetch_success_callback: (id, status, text, textSize, headers, headerSize, body, size) => {
        const cb = callbacks.get(id); assert.ok(cb, 'exactly once'); callbacks.delete(id);
        cb({ status, text: str(text), headers: str(headers), body: Buffer.from(heap.slice(body, body + size)) });
      },
      _js_fetch_error_callback: (id, code) => {
        const cb = callbacks.get(id); assert.ok(cb, 'exactly once'); callbacks.delete(id); cb({ error: code });
      }
  };
  vm.runInNewContext(fs.readFileSync('src/platforms/wasm/compiler/js_library.js', 'utf8'), context);
  async function request(path, opts = {}) {
    cursor = 16;
    const args = [alloc(Buffer.from(opts.url || base + path)), alloc(Buffer.from(opts.method || 'GET')),
      alloc(Buffer.from(opts.headers || '')), alloc(Buffer.from(opts.body || ''))];
    const id = next++;
    const result = new Promise(resolve => callbacks.set(id, resolve));
    library.js_fetch_async(id, ...args, Buffer.byteLength(opts.body || ''), opts.timeout ?? 1000, opts.limit ?? 16777216, 16384);
    args.forEach(p => allocated.delete(p));
    return result;
  }
  try {
    const get = await request('/get'); assert.equal(get.status, 200);
    assert.equal((await request('', { url: secureBase + '/get' })).status, 200);
    assert.equal(lastUrl, secureBase + '/get');
    assert.ok((await request('', { url: secureBase + '/downgrade' })).error);
    assert.equal(downgradeHits, 0);
    const post = await request('/post', { method: 'POST', headers: 'X-Test\ncustom\n', body: 'a\0b' });
    assert.deepEqual(JSON.parse(post.body), { method: 'POST', header: 'custom', body: '610062' });
    const missing = await request('/missing'); assert.equal(missing.status, 404);
    assert.equal(missing.text, 'Not Here'); assert.equal(missing.body.toString(), 'missing');
    assert.ok(missing.headers.includes('x-test\npresent\n'));
    assert.ok((await request('/slow', { timeout: 25 })).error);
    assert.ok((await request('/slow-body', { timeout: 25 })).error);
    assert.ok((await request('/drop')).error);
    assert.ok((await request('/redirect')).error);
    assert.deepEqual((await request('/large')).body, Buffer.alloc(1024 * 1024, 65));
    assert.ok((await request('/limited', { limit: 1024 })).error);
    assert.deepEqual((await request('/nul')).body, Buffer.from([65, 0, 255, 66]));
    const pair = await Promise.all([request('/get'), request('/missing')]);
    assert.deepEqual(pair.map(x => x.status), [200, 404]);
    await request('/get', { timeout: 0 }); assert.equal(lastTimeout, 5000);
    // Even a noncooperative Fetch implementation must not publish after timeout.
    fetchImpl = () => new Promise(resolve => setTimeout(() => resolve(new Response('late')), 60));
    assert.equal((await request('/get', { timeout: 10 })).error, 2);
    await new Promise(resolve => setTimeout(resolve, 100));
    fetchImpl = async () => ({ type: 'opaqueredirect', status: 0 });
    assert.ok((await request('/get')).error);
    fetchImpl = () => { throw new Error('synchronous failure'); };
    assert.ok((await request('/get')).error);
    fetchImpl = fetch;
    failAlloc = true;
    // Allocate request inputs before simulating response allocation failure.
    failAlloc = false;
    const refusal = request('/get'); failAlloc = true;
    assert.ok((await refusal).error); failAlloc = false;
    assert.equal(allocated.size, 0); assert.equal(timers.size, 0); assert.equal(callbacks.size, 0);
    console.log('PASS: GET HTTPS POST headers binary-body 404 timeout headers/body drop redirect downgrade-blocked 1MiB-limit NUL concurrent allocation late-callback opaque synchronous-failure default-timeout cleanup');
  } finally { server.closeAllConnections(); server.close(); secure.closeAllConnections(); secure.close(); }
})().catch(error => { console.error(error); process.exitCode = 1; });
