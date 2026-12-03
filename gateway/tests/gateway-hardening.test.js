'use strict';

const { test, describe } = require('node:test');
const assert = require('node:assert');
const EventEmitter = require('events');
const http = require('http');
const fs = require('fs');
const os = require('os');
const path = require('path');

const { createGatewayApi, GatewayHttpError } = require('../ilink/api');
const { runLogin, buildRedirectBaseUrl, normalizeAllowedBaseUrl } = require('../ilink/login');
const { createSupervisor, DEFAULT_SHUTDOWN_GRACE_MS } = require('../ilink/supervisor');
const { createStateStore } = require('../ilink/state');
const {
  createOneBotServer,
  createOneBotTransport,
  buildWsUrl,
  computeBackoffMs,
  setupSignalHandlers,
} = require('../adapters/onebot-server');

describe('gateway hardening: ilink/api res.ok', () => {
  test('throws GatewayHttpError with status and body.error when !res.ok', async () => {
    const api = createGatewayApi({
      apiBase: 'http://backend.test',
      gatewayToken: 'gw-token',
      fetchImpl: async () => ({
        ok: false,
        status: 502,
        json: async () => ({ error: 'upstream bad gateway' }),
      }),
    });

    await assert.rejects(
      () => api.listInstances(),
      (err) =>
        err instanceof GatewayHttpError &&
        err.http === 502 &&
        err.message.includes('502') &&
        err.message.includes('upstream bad gateway')
    );
  });

  test('throws GatewayHttpError with status when !res.ok and body is non-JSON', async () => {
    const api = createGatewayApi({
      apiBase: 'http://backend.test',
      gatewayToken: 'gw-token',
      fetchImpl: async () => ({
        ok: false,
        status: 503,
        json: async () => {
          throw new SyntaxError('Unexpected token');
        },
      }),
    });

    await assert.rejects(
      () => api.listInstances(),
      (err) => err instanceof GatewayHttpError && err.http === 503 && err.message.includes('503')
    );
  });
});

describe('gateway hardening: ilink/login redirect allowlist', () => {
  test('buildRedirectBaseUrl allows only https weixin.qq.com and *.weixin.qq.com hosts', () => {
    assert.strictEqual(buildRedirectBaseUrl('sz.ilink.weixin.qq.com'), 'https://sz.ilink.weixin.qq.com');
    assert.strictEqual(buildRedirectBaseUrl('https://weixin.qq.com/'), 'https://weixin.qq.com');

    for (const bad of [
      '',
      null,
      undefined,
      'evil.com',
      'hk.ilink.test',
      'evilweixin.qq.com',
      'http://ilink.weixin.qq.com',
      'https://evil.com/weixin.qq.com',
      'weixin.qq.com@evil.com',
      'ilink.weixin.qq.com:8443',
      'ilink.weixin.qq.com/path',
    ]) {
      assert.strictEqual(buildRedirectBaseUrl(bad), null, `expected null for ${bad}`);
    }
  });

  test('runLogin rejects non-weixin redirect_host and statusRes.baseurl', async () => {
    const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'mf-ilink-allowlist-'));
    try {
      const state = createStateStore({ rootDir: tmpRoot, instanceId: 99 });
      const usedBaseUrls = [];
      let step = 0;

      const client = {
        getBotQrcode: async () => ({ qrcode: 'q_allow', qrcode_img_content: 'qr_allow' }),
        getQrcodeStatus: async ({ baseUrl }) => {
          usedBaseUrls.push(baseUrl || 'default');
          step += 1;
          if (step === 1) {
            return { status: 'scaned_but_redirect', redirect_host: 'attacker.example.com' };
          }
          if (step === 2) {
            return { status: 'scaned_but_redirect', redirect_host: 'hk.ilink.weixin.qq.com' };
          }
          return {
            status: 'confirmed',
            bot_token: 'tok_allow',
            ilink_bot_id: 'bot_allow',
            ilink_user_id: 'user_allow',
            baseurl: 'http://evilweixin.qq.com',
          };
        },
      };

      const res = await runLogin({ client, state });
      assert.strictEqual(res.ok, true);
      assert.deepStrictEqual(usedBaseUrls, ['default', 'default', 'https://hk.ilink.weixin.qq.com']);
      assert.strictEqual(res.account.baseurl, 'https://hk.ilink.weixin.qq.com');
      assert.strictEqual(normalizeAllowedBaseUrl('https://sz.ilink.weixin.qq.com/'), 'https://sz.ilink.weixin.qq.com');
      assert.strictEqual(normalizeAllowedBaseUrl('http://ilink.weixin.qq.com'), null);
    } finally {
      fs.rmSync(tmpRoot, { recursive: true, force: true });
    }
  });
});

describe('gateway hardening: ilink/supervisor shutdown grace', () => {
  test('defaults shutdown grace period to 3500ms', () => {
    assert.strictEqual(DEFAULT_SHUTDOWN_GRACE_MS, 3500);
  });

  test('waits for child exit before SIGKILL and skips SIGKILL when child exits gracefully', async () => {
    const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'mf-ilink-grace-'));
    try {
      const signals = [];
      const sup = createSupervisor({
        api: { listInstances: async () => [], updateStatus: async () => {} },
        stateRoot: tmpRoot,
        shutdownGraceMs: 250,
        spawnImpl: () => {
          const proc = new EventEmitter();
          proc.kill = (sig) => {
            signals.push(sig);
            if (sig === 'SIGTERM') {
              setTimeout(() => proc.emit('exit', 0), 20);
            }
          };
          return proc;
        },
        killImpl: (proc, sig) => proc.kill(sig),
      });

      await sup.reconcile([{ id: 1, status: 'active', login_epoch: 0, enabled: 1 }]);
      const t0 = Date.now();
      await sup.shutdown();
      const elapsed = Date.now() - t0;

      assert.deepStrictEqual(signals, ['SIGTERM']);
      assert.ok(elapsed < 200, `expected early return on child exit, took ${elapsed}ms`);
    } finally {
      fs.rmSync(tmpRoot, { recursive: true, force: true });
    }
  });

  test('sends SIGKILL only after grace window expires for unresponsive child', async () => {
    const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'mf-ilink-sigkill-'));
    try {
      const signals = [];
      const sup = createSupervisor({
        api: { listInstances: async () => [], updateStatus: async () => {} },
        stateRoot: tmpRoot,
        shutdownGraceMs: 220,
        spawnImpl: () => {
          const proc = new EventEmitter();
          proc.kill = (sig) => {
            signals.push({ sig, at: Date.now() });
          };
          return proc;
        },
        killImpl: (proc, sig) => proc.kill(sig),
      });

      await sup.reconcile([{ id: 2, status: 'active', login_epoch: 0, enabled: 1 }]);
      await sup.shutdown();

      assert.strictEqual(signals.length, 2);
      assert.strictEqual(signals[0].sig, 'SIGTERM');
      assert.strictEqual(signals[1].sig, 'SIGKILL');
      assert.ok(
        signals[1].at - signals[0].at >= 180,
        `expected SIGKILL after grace window (~220ms), got ${signals[1].at - signals[0].at}ms`
      );
    } finally {
      fs.rmSync(tmpRoot, { recursive: true, force: true });
    }
  });
});

describe('gateway hardening: onebot-server WS auth, timeout, reconnect, heartbeat & shutdown', () => {
  test('passes ONEBOT_ACCESS_TOKEN in WS URL query and Authorization header', async () => {
    let seenUrl = '';
    let seenAuth = '';
    const srv = http.createServer();
    srv.on('upgrade', (req, sock) => {
      seenUrl = req.url;
      seenAuth = req.headers.authorization || '';
      sock.destroy();
    });
    await new Promise((r) => srv.listen(0, '127.0.0.1', r));
    const port = srv.address().port;

    try {
      const built = buildWsUrl(`ws://127.0.0.1:${port}`, 'secret-tok');
      assert.strictEqual(built, `ws://127.0.0.1:${port}/?access_token=secret-tok`);

      const server = createOneBotServer({
        wsUrl: `ws://127.0.0.1:${port}`,
        apiUrl: `http://127.0.0.1:${port}`,
        accessToken: 'secret-tok',
        bindToken: 'bind-tok',
        baseReconnectMs: 5000,
        heartbeatIntervalMs: 0,
        log: { info: () => {}, warn: () => {}, error: () => {} },
      });
      server.connect();

      await new Promise((r) => setTimeout(r, 80));
      server.stop();

      assert.strictEqual(seenUrl, '/?access_token=secret-tok');
      assert.strictEqual(seenAuth, 'Bearer secret-tok');
    } finally {
      await new Promise((r) => srv.close(r));
    }
  });

  test('sendPrivateMsg passes AbortSignal timeout to fetch', async () => {
    let seenInit = null;
    const transport = createOneBotTransport({
      apiUrl: 'http://onebot.test',
      accessToken: 'tok123',
      fetchTimeoutMs: 15000,
      fetchImpl: async (_url, init) => {
        seenInit = init;
        return {
          ok: true,
          status: 200,
          json: async () => ({ status: 'ok', retcode: 0 }),
        };
      },
    });

    await transport.sendPrivateMsg('10001', 'hello');
    assert.ok(seenInit, 'expected fetch to be called');
    assert.strictEqual(seenInit.headers.Authorization, 'Bearer tok123');
    assert.ok(seenInit.signal instanceof AbortSignal, 'expected AbortSignal on fetch init');
  });

  test('closes previous socket before reconnect and uses exponential backoff with jitter', async () => {
    const sockets = [];
    class FakeWs extends EventEmitter {
      constructor(url, opts) {
        super();
        this.url = url;
        this.opts = opts;
        this.readyState = 1;
        this.closed = false;
        this.pingCount = 0;
        sockets.push(this);
      }
      ping() {
        this.pingCount += 1;
      }
      send() {}
      close() {
        this.closed = true;
        this.readyState = 3;
      }
    }

    const d0 = computeBackoffMs(0, { baseDelayMs: 1000, maxDelayMs: 30000, randomFn: () => 0.5 });
    const d1 = computeBackoffMs(1, { baseDelayMs: 1000, maxDelayMs: 30000, randomFn: () => 0.5 });
    const d2 = computeBackoffMs(2, { baseDelayMs: 1000, maxDelayMs: 30000, randomFn: () => 0.5 });
    assert.ok(d1 > d0 && d2 > d1, `expected exponential growth: ${d0}, ${d1}, ${d2}`);
    assert.notStrictEqual(
      computeBackoffMs(1, { baseDelayMs: 1000, maxDelayMs: 30000, randomFn: () => 0 }),
      computeBackoffMs(1, { baseDelayMs: 1000, maxDelayMs: 30000, randomFn: () => 1 })
    );

    const server = createOneBotServer({
      wsUrl: 'ws://127.0.0.1:3001',
      apiUrl: 'http://127.0.0.1:3001',
      accessToken: 'tok',
      WebSocketImpl: FakeWs,
      baseReconnectMs: 25,
      maxReconnectMs: 100,
      heartbeatIntervalMs: 30,
      log: { info: () => {}, warn: () => {}, error: () => {} },
    });

    server.connect();
    assert.strictEqual(sockets.length, 1);
    const first = sockets[0];
    first.emit('open');

    // Wait for at least one ping, then miss pong so heartbeat closes stale socket and reconnects
    await new Promise((r) => setTimeout(r, 110));
    assert.ok(first.pingCount >= 1, 'expected heartbeat ping on socket');
    assert.strictEqual(first.closed, true, 'expected stale socket to be closed');
    assert.ok(sockets.length >= 2, 'expected reconnect to spawn new socket');

    // Also verify manual connect() closes previous socket first
    const prevLatest = sockets[sockets.length - 1];
    server.connect();
    assert.strictEqual(prevLatest.closed, true);

    server.stop();
  });

  test('supports heartbeat when WebSocket lacks .ping() (WHATWG ws-shim) and cleans up on SIGTERM/SIGINT', async () => {
    const sentFrames = [];
    class WhatwgLikeWs extends EventEmitter {
      constructor() {
        super();
        this.readyState = 1;
        this.closed = false;
      }
      send(payload) {
        sentFrames.push(payload);
      }
      close() {
        this.closed = true;
        this.readyState = 3;
      }
    }

    const fakeProc = new EventEmitter();
    const exits = [];
    const server = createOneBotServer({
      wsUrl: 'ws://127.0.0.1:3001',
      apiUrl: 'http://127.0.0.1:3001',
      WebSocketImpl: WhatwgLikeWs,
      heartbeatIntervalMs: 20,
      baseReconnectMs: 500,
      log: { info: () => {}, warn: () => {}, error: () => {} },
    });
    setupSignalHandlers(server, fakeProc, (code) => exits.push(code));

    server.connect();
    server.getSocket().emit('open');
    await new Promise((r) => setTimeout(r, 30));
    assert.ok(sentFrames.length >= 1, 'expected fallback get_status heartbeat frame');

    fakeProc.emit('SIGTERM');
    assert.deepStrictEqual(exits, [0]);
    assert.strictEqual(server.getSocket(), null);
  });
});

describe('gateway hardening: Stage 7 /bind precedence, supervisor error, monitor queue/abort, pusher clientId', () => {
  test('handleImMessage prioritizes per-user cached /bind token over static fallback and evicts only matching token', async () => {
    const authHeaders = [];
    let statusCode = 200;
    const srv = http.createServer((req, res) => {
      authHeaders.push(req.headers.authorization || '');
      res.writeHead(statusCode, { 'Content-Type': 'application/json' });
      if (statusCode === 401) {
        res.end(JSON.stringify({ code: 1001, message: 'unauthorized' }));
        return;
      }
      res.end(JSON.stringify({ code: 0, data: { reply: 'ok' } }));
    });
    await new Promise((r) => srv.listen(0, r));
    const prevApi = process.env.MINEFOLIO_API;
    process.env.MINEFOLIO_API = `http://127.0.0.1:${srv.address().port}`;
    try {
      const gw = require('../index.js');
      gw.TOKEN_CACHE.clear();
      gw.setCachedToken('qq:u_bind_prec', 'CACHED_USER_TOK');

      const okReply = await gw.handleImMessage('qq', 'u_bind_prec', '查资产', 'STATIC_FALLBACK_TOK');
      assert.strictEqual(okReply, 'ok');
      assert.strictEqual(authHeaders[0], 'Bearer CACHED_USER_TOK');

      // 401 with cached token active evicts only that user's cache entry
      statusCode = 401;
      const failCached = await gw.handleImMessage('qq', 'u_bind_prec', '查资产', 'STATIC_FALLBACK_TOK');
      assert.match(failCached, /绑定码已失效/);
      assert.strictEqual(gw.TOKEN_CACHE.has('qq:u_bind_prec'), false);

      // 401 with static fallback only (no cached token) returns guidance without crashing
      const failFallback = await gw.handleImMessage('qq', 'u_static_only', '查资产', 'STATIC_FALLBACK_TOK');
      assert.match(failFallback, /绑定码已失效/);
      assert.strictEqual(authHeaders[2], 'Bearer STATIC_FALLBACK_TOK');
    } finally {
      if (prevApi === undefined) delete process.env.MINEFOLIO_API;
      else process.env.MINEFOLIO_API = prevApi;
      srv.close();
    }
  });

  test('code 1001 evicts cached token, refreshes via per-user refreshToken with 365d TTL, and isolates env/appToken', async () => {
    const seenCalls = [];
    const srv = http.createServer((req, res) => {
      seenCalls.push({ url: req.url, auth: req.headers.authorization || '' });
      res.writeHead(200, { 'Content-Type': 'application/json' });
      if (req.url === '/api/im/bindings/token') {
        assert.strictEqual(req.headers.authorization, 'Bearer APP_MASTER_TOK');
        res.end(JSON.stringify({ code: 0, data: { bind_token: 'ONESHOT_APP_TOK' } }));
        return;
      }
      if (req.url === '/api/im/qq/chat') {
        if (
          req.headers.authorization === 'Bearer FRESH_USER_TOK' ||
          req.headers.authorization === 'Bearer ONESHOT_APP_TOK'
        ) {
          res.end(JSON.stringify({ code: 0, data: { reply: `ok:${req.headers.authorization}` } }));
          return;
        }
        res.end(JSON.stringify({ code: 1001, message: 'token expired' }));
        return;
      }
      res.end(JSON.stringify({ code: 0, data: {} }));
    });
    await new Promise((r) => srv.listen(0, r));
    const prevApi = process.env.MINEFOLIO_API;
    const prevEnvAppToken = process.env.MINEFOLIO_APP_TOKEN;
    process.env.MINEFOLIO_API = `http://127.0.0.1:${srv.address().port}`;
    process.env.MINEFOLIO_APP_TOKEN = 'GLOBAL_ENV_APP_TOK';
    try {
      const gw = require('../index.js');

      // 1. Global MINEFOLIO_APP_TOKEN must NOT silently refresh or overwrite per-user /bind cache
      gw.TOKEN_CACHE.clear();
      gw.setCachedToken('qq:u_env_isolated', 'STALE_USER_TOK');
      const envIsolatedReply = await gw.handleImMessage('qq', 'u_env_isolated', '查持仓');
      assert.match(envIsolatedReply, /绑定码已失效/);
      assert.strictEqual(gw.TOKEN_CACHE.has('qq:u_env_isolated'), false);
      assert.deepStrictEqual(seenCalls, [
        { url: '/api/im/qq/chat', auth: 'Bearer STALE_USER_TOK' },
      ]);

      // 2. Adapter-supplied refreshToken refreshes per-user token and caches it with 365-day TTL
      seenCalls.length = 0;
      gw.TOKEN_CACHE.clear();
      gw.setCachedToken('qq:u_refresh_ok', 'STALE_TOK');
      const refreshCalls = [];
      const reply = await gw.handleImMessage('qq', 'u_refresh_ok', '查持仓', '', {
        refreshToken: async (plat, uid) => {
          refreshCalls.push({ plat, uid });
          return 'FRESH_USER_TOK';
        },
      });
      assert.strictEqual(reply, 'ok:Bearer FRESH_USER_TOK');
      assert.deepStrictEqual(refreshCalls, [{ plat: 'qq', uid: 'u_refresh_ok' }]);
      assert.strictEqual(gw.getCachedToken('qq:u_refresh_ok'), 'FRESH_USER_TOK');
      const cachedEntry = gw.TOKEN_CACHE.get('qq:u_refresh_ok');
      assert.ok(cachedEntry && cachedEntry.expiresAt - Date.now() > 360 * 86400 * 1000);
      assert.deepStrictEqual(seenCalls, [
        { url: '/api/im/qq/chat', auth: 'Bearer STALE_TOK' },
        { url: '/api/im/qq/chat', auth: 'Bearer FRESH_USER_TOK' },
      ]);

      // 3. Double 1001 from refreshToken does not cache bad token and does not loop
      seenCalls.length = 0;
      gw.TOKEN_CACHE.clear();
      gw.setCachedToken('qq:u_refresh_fail', 'STALE_TOK_2');
      const failReply = await gw.handleImMessage('qq', 'u_refresh_fail', '查持仓', '', {
        refreshToken: async () => 'STILL_BAD_TOK',
      });
      assert.match(failReply, /绑定码已失效/);
      assert.strictEqual(gw.TOKEN_CACHE.has('qq:u_refresh_fail'), false);

      // 4. Explicit opts.appToken only retries once without polluting per-user TOKEN_CACHE
      seenCalls.length = 0;
      gw.TOKEN_CACHE.clear();
      gw.setCachedToken('qq:u_oneshot_app', 'STALE_TOK_3');
      const oneShotReply = await gw.handleImMessage('qq', 'u_oneshot_app', '查持仓', '', {
        appToken: 'APP_MASTER_TOK',
      });
      assert.strictEqual(oneShotReply, 'ok:Bearer ONESHOT_APP_TOK');
      assert.strictEqual(gw.TOKEN_CACHE.has('qq:u_oneshot_app'), false);
    } finally {
      if (prevApi === undefined) delete process.env.MINEFOLIO_API;
      else process.env.MINEFOLIO_API = prevApi;
      if (prevEnvAppToken === undefined) delete process.env.MINEFOLIO_APP_TOKEN;
      else process.env.MINEFOLIO_APP_TOKEN = prevEnvAppToken;
      srv.close();
    }
  });

  test('supervisor attaches child error listener, resolves exit once, and avoids double crash counts', async () => {
    const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'mf-sup-err-'));
    try {
      const spawned = [];
      const sup = createSupervisor({
        api: {
          listInstances: async () => [],
          updateStatus: async () => {},
        },
        stateRoot: tmpRoot,
        spawnImpl: () => {
          const proc = new EventEmitter();
          proc.kill = () => {};
          spawned.push(proc);
          return proc;
        },
        nowFn: () => 1000,
        log: { info: () => {}, warn: () => {}, error: () => {} },
      });

      await sup.reconcile([{ id: 7, status: 'active', enabled: 1, login_epoch: 1 }]);
      assert.strictEqual(sup.children.size, 1);

      // Emit spawn error followed by exit; must not throw unhandled 'error'
      spawned[0].emit('error', new Error('spawn ENOENT'));
      spawned[0].emit('exit', 1);
      assert.strictEqual(sup.children.size, 0);

      // Next reconcile within first crash backoff window (2000ms) respects single crash count
      await sup.reconcile([{ id: 7, status: 'active', enabled: 1, login_epoch: 1 }]);
      assert.strictEqual(spawned.length, 1);
    } finally {
      fs.rmSync(tmpRoot, { recursive: true, force: true });
    }
  });

  test('monitor enforces maxQueue before dedup and aborts in-flight getUpdates on drainQueue fatalError', async () => {
    const { runMonitor } = require('../ilink/monitor');
    const { IlinkSessionExpiredError } = require('../ilink/client');
    const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'mf-mon-hard-'));
    try {
      // 1. maxQueue checked before dedup so dropped overflow message can be processed later
      const state1 = createStateStore({ rootDir: tmpRoot, instanceId: 1 });
      const ac1 = new AbortController();
      const processedTexts = [];
      const replies = [];
      let resolveFirstChat;
      let pollCount = 0;

      await runMonitor({
        instanceId: 1,
        state: state1,
        account: { ilink_user_id: 'u1' },
        maxQueue: 1,
        signal: ac1.signal,
        sleepImpl: async () => {},
        client: {
          getUpdates: async () => {
            pollCount += 1;
            if (pollCount === 1) {
              return {
                msgs: [
                  { message_id: 'm0', from_user_id: 'u1', item_list: [{ type: 1, text_item: { text: 'first' } }] },
                  { message_id: 'm1', from_user_id: 'u1', item_list: [{ type: 1, text_item: { text: 'second' } }] },
                  { message_id: 'm2', from_user_id: 'u1', item_list: [{ type: 1, text_item: { text: 'third' } }] },
                ],
              };
            }
            if (pollCount === 2) {
              if (resolveFirstChat) resolveFirstChat();
              await new Promise((r) => setTimeout(r, 20));
              return {
                msgs: [
                  { message_id: 'm2', from_user_id: 'u1', item_list: [{ type: 1, text_item: { text: 'third' } }] },
                ],
              };
            }
            ac1.abort();
            return { msgs: [] };
          },
          sendText: async ({ text }) => {
            replies.push(text);
          },
        },
        api: {
          chat: async (_id, _u, text) => {
            processedTexts.push(text);
            if (text === 'first') {
              await new Promise((r) => {
                resolveFirstChat = r;
              });
            }
            return { reply: `ok:${text}` };
          },
          confirm: async () => ({ reply: 'ok' }),
          pollTask: async () => ({}),
          updateStatus: async () => {},
        },
        log: { info: () => {}, warn: () => {}, error: () => {} },
      });

      assert.ok(replies.includes('消息过多，请稍后再试'), 'expected overflow warning for m2');
      assert.ok(processedTexts.includes('third'), 'dropped m2 must not be deduplicated and should run later');

      // 2. fatalError from drainQueue aborts in-flight getUpdates signal immediately
      let expiredAborted = false;
      let expPoll = 0;
      const state3 = createStateStore({ rootDir: tmpRoot, instanceId: 3 });
      await assert.rejects(
        () =>
          runMonitor({
            instanceId: 3,
            state: state3,
            account: { ilink_user_id: 'u3' },
            sleepImpl: async () => {},
            client: {
              getUpdates: async ({ signal }) => {
                expPoll += 1;
                if (expPoll === 1) {
                  return {
                    msgs: [
                      { message_id: 'e1', from_user_id: 'u3', item_list: [{ type: 1, text_item: { text: 'trigger' } }] },
                    ],
                  };
                }
                return new Promise((_, reject) => {
                  signal.addEventListener(
                    'abort',
                    () => {
                      expiredAborted = true;
                      reject(new Error('aborted'));
                    },
                    { once: true }
                  );
                });
              },
              sendText: async () => {
                throw new IlinkSessionExpiredError('expired');
              },
            },
            api: {
              chat: async () => ({ reply: 'needs send' }),
              confirm: async () => ({ reply: 'ok' }),
              pollTask: async () => ({}),
              updateStatus: async () => {},
            },
            log: { info: () => {}, warn: () => {}, error: () => {} },
          }),
        (err) => err instanceof IlinkSessionExpiredError
      );
      assert.strictEqual(expiredAborted, true, 'expected fatalError to abort in-flight getUpdates');
    } finally {
      fs.rmSync(tmpRoot, { recursive: true, force: true });
    }
  });

  test('pusher uses deterministic clientId per item chunk across retries and pollTask forwards AbortSignal', async () => {
    const { createPusher } = require('../ilink/pusher');
    const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'mf-push-cid-'));
    try {
      const state = createStateStore({ rootDir: tmpRoot, instanceId: 11 });
      state.writeContext({
        context_token: 'ctx-1',
        from_user_id: 'wx-user',
        updated_at: new Date().toISOString(),
        invalidated: false,
      });

      const seenClientIds = [];
      let attempt = 0;
      const ackCalls = [];
      const pusher = createPusher({
        instanceId: 11,
        state,
        account: { ilink_user_id: 'wx-user' },
        longPollMs: 0,
        client: {
          sendText: async ({ clientId }) => {
            seenClientIds.push(clientId);
            attempt += 1;
            if (attempt === 1) {
              throw new Error('transient send failure');
            }
          },
        },
        api: {
          claimPushes: async () => ({
            items: [{ id: 42, title: '日报', content: '测试内容', kind: 'report' }],
          }),
          ackPush: async (_id, pushId, payload) => {
            ackCalls.push({ pushId, payload });
          },
          updateStatus: async () => {},
        },
        log: { info: () => {}, warn: () => {}, error: () => {} },
      });

      await pusher.pumpOnce();
      assert.deepStrictEqual(seenClientIds, ['mf-push-42-0', 'mf-push-42-0']);
      assert.strictEqual(ackCalls.length, 1);
      assert.strictEqual(ackCalls[0].pushId, 42);
      assert.strictEqual(ackCalls[0].payload.result, 'sent');

      // pollTask forwards AbortSignal to fetchImpl and aborts cleanly during backoff sleep
      let capturedSignal = null;
      const ac = new AbortController();
      const api = createGatewayApi({
        apiBase: 'http://backend.test',
        gatewayToken: 'gw-token',
        fetchImpl: async (_url, init) => {
          capturedSignal = init.signal;
          return {
            ok: true,
            status: 200,
            json: async () => ({ code: 0, data: { status: 'running' } }),
          };
        },
      });
      const pollPromise = api.pollTask(1, 99, { intervalMs: 5000, timeoutMs: 10000, signal: ac.signal });
      await new Promise((r) => setTimeout(r, 20));
      ac.abort();
      await assert.rejects(() => pollPromise, /aborted/);
      assert.ok(capturedSignal instanceof AbortSignal);
    } finally {
      fs.rmSync(tmpRoot, { recursive: true, force: true });
    }
  });

  test('Stage 3 hardening: log redaction, OneBot bounded queue, AbortSignal fast-fail, atomic tmp cleanup & relogin', async () => {
    const { redactLogText } = require('../index');
    const { redactUrlForLog } = require('../adapters/onebot-server');
    const { createIlinkClient } = require('../ilink/client');
    const { runMonitor } = require('../ilink/monitor');
    const { writeJsonAtomic } = require('../ilink/state');

    // 1. Log / URL redaction
    assert.strictEqual(redactLogText('/bind secret-code-123'), '/bind [REDACTED]');
    assert.ok(!redactLogText('Bearer my-secret.jwt.token').includes('my-secret'));
    assert.ok(
      !redactLogText('tok eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.signature123').includes('signature123')
    );
    assert.strictEqual(
      redactUrlForLog('ws://127.0.0.1:3001/?access_token=topsecret'),
      'ws://127.0.0.1:3001/?access_token=REDACTED'
    );

    // 2. OneBot server bounded event queue
    const handled = [];
    let releaseFirst;
    const firstGate = new Promise((r) => {
      releaseFirst = r;
    });
    const fakeSockets = [];
    class FakeWs extends EventEmitter {
      constructor(url) {
        super();
        this.url = url;
        this.readyState = 1;
        fakeSockets.push(this);
      }
      terminate() {}
      close() {}
    }
    const obServer = createOneBotServer({
      wsUrl: 'ws://localhost:3001',
      apiUrl: 'http://localhost:3001',
      maxQueue: 2,
      heartbeatIntervalMs: 0,
      WebSocketImpl: FakeWs,
      fetchImpl: async () => {
        if (handled.length === 0) await firstGate;
        return { ok: true, status: 200, json: async () => ({ status: 'ok', retcode: 0 }) };
      },
      bindToken: 'tok-ob',
      log: { log: () => {}, info: () => {}, warn: () => {}, error: () => {} },
    });
    // Replace internal adapter work via mock transport wait: emit 4 private messages while paused
    obServer.connect();
    const sock = fakeSockets[0];
    sock.emit('open');
    for (let i = 1; i <= 4; i++) {
      sock.emit(
        'message',
        JSON.stringify({
          post_type: 'message',
          message_type: 'private',
          user_id: 100 + i,
          raw_message: `/help`,
        })
      );
    }
    // At most 1 in-flight + 2 queued = <= 2 waiting in queue
    assert.ok(obServer.getQueueLength() <= 2);
    releaseFirst();
    obServer.stop();

    // 3. AbortSignal fast-fail on gateway API and ilink client
    const aborted = new AbortController();
    aborted.abort();
    const gwApi = createGatewayApi({
      apiBase: 'http://backend.test',
      gatewayToken: 'gw-token',
      fetchImpl: async () => {
        throw new Error('fetch should not be called when already aborted');
      },
    });
    await assert.rejects(() => gwApi.chat(1, 'u', 'hi', { signal: aborted.signal }), {
      name: 'AbortError',
    });
    const ilinkClient = createIlinkClient({
      fetchImpl: async () => {
        throw new Error('fetch should not be called when already aborted');
      },
    });
    await assert.rejects(() => ilinkClient.getUpdates({ account: {}, signal: aborted.signal }), {
      name: 'AbortError',
    });

    // 4. monitor forwards signal & does not send spurious error reply when aborted
    const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'mf-mon-abort-'));
    try {
      const state = createStateStore({ rootDir: tmpRoot, instanceId: 77 });
      const ac = new AbortController();
      let sentTexts = 0;
      let chatSawSignal = false;
      let pollCount = 0;
      await runMonitor({
        instanceId: 77,
        state,
        account: { ilink_user_id: 'wx-u' },
        signal: ac.signal,
        client: {
          getUpdates: async ({ signal }) => {
            pollCount += 1;
            if (pollCount === 1) {
              return {
                get_updates_buf: 'c1',
                msgs: [{ message_id: 'm1', from_user_id: 'wx-u', item_list: [{ type: 1, text_item: { text: '查账' } }] }],
              };
            }
            return new Promise((_res, rej) => {
              signal.addEventListener('abort', () => rej(new Error('aborted')), { once: true });
            });
          },
          sendText: async () => {
            sentTexts += 1;
          },
        },
        api: {
          chat: async (_id, _u, _t, opts) => {
            chatSawSignal = Boolean(opts && opts.signal);
            ac.abort();
            const err = new Error('aborted');
            err.name = 'AbortError';
            throw err;
          },
          confirm: async () => ({}),
          pollTask: async () => ({}),
          updateStatus: async () => {},
        },
        log: { info: () => {}, warn: () => {}, error: () => {} },
      });
      assert.strictEqual(chatSawSignal, true);
      assert.strictEqual(sentTexts, 0);

      // 5. writeJsonAtomic removes tmp file when renameSync fails
      const origRename = fs.renameSync;
      fs.renameSync = () => {
        throw new Error('simulated rename failure');
      };
      try {
        assert.throws(() => writeJsonAtomic(path.join(tmpRoot, 'fail.json'), { ok: 1 }), /rename failure/);
        const leftover = fs.readdirSync(tmpRoot).filter((f) => f.includes('.tmp.'));
        assert.deepStrictEqual(leftover, []);
      } finally {
        fs.renameSync = origRename;
      }

      // 6. supervisor passes --force-login on non-active login status (qr_ready)
      const spawnedArgs = [];
      const sup = createSupervisor({
        api: { listInstances: async () => [], updateStatus: async () => {} },
        stateRoot: tmpRoot,
        runnerPath: '/fake/runner.js',
        spawnImpl: (_p, args) => {
          spawnedArgs.push(args);
          const proc = new EventEmitter();
          proc.kill = () => proc.emit('exit', 0);
          return proc;
        },
      });
      await sup.reconcile([{ id: 5, status: 'qr_ready', login_epoch: 2, enabled: 1 }]);
      assert.deepStrictEqual(spawnedArgs[0], ['--instance', '5', '--force-login']);
      await sup.shutdown();
    } finally {
      fs.rmSync(tmpRoot, { recursive: true, force: true });
    }
  });
});
