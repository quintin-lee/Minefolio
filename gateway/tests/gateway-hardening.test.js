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
