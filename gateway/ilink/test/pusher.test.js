'use strict';

const { test, describe } = require('node:test');
const assert = require('node:assert');
const fs = require('fs');
const os = require('os');
const path = require('path');

const { createStateStore } = require('../state');
const { GatewayHttpError } = require('../api');
const { IlinkSessionExpiredError, IlinkContextInvalidError } = require('../client');
const { createPusher, hasValidContext } = require('../pusher');
const { parseArgs, runManagedSession } = require('../runner');

const silentLog = { warn: () => {}, error: () => {} };
const TEST_NOW_MS = Date.parse('2026-11-25T10:30:00Z');

function makeTmpDir() {
  return fs.mkdtempSync(path.join(os.tmpdir(), 'mf-ilink-push-'));
}

describe('ilink/runner coordinator', () => {
  test('preserves parseArgs and exits 1 on crash, 2 after sibling ackPush(sent) on -14, 0 on stopSignal', async () => {
    assert.deepStrictEqual(parseArgs(['--instance', '7', '--force-login']), {
      instanceId: '7',
      forceLogin: true,
    });

    const tmpRoot = makeTmpDir();
    try {
      const state = createStateStore({ rootDir: tmpRoot, instanceId: 1 });
      state.writeContext({
        from_user_id: 'owner_wx',
        context_token: 'ctx_1',
        updated_at: new Date().toISOString(),
        invalidated: false,
      });

      // 1. Unexpected crash in monitor -> exitCode 1 (NOT masked as 0)
      const crashRes = await runManagedSession({
        state,
        account: { bot_token: 'tok', ilink_user_id: 'owner_wx' },
        instanceId: 1,
        log: silentLog,
        graceMs: 200,
        pusherOpts: { pollMs: 60000, sendGapMs: 0 },
        client: {
          getUpdates: async () => {
            throw new Error('unexpected monitor failure');
          },
          sendText: async () => {},
        },
        monitorOpts: {
          sleepImpl: () => Promise.reject(new Error('unexpected monitor crash')),
        },
        api: {
          claimPushes: async () => ({ items: [] }),
          ackPush: async () => {},
          updateStatus: async () => {},
          chat: async () => ({}),
          pollTask: async () => ({}),
        },
      });
      assert.strictEqual(crashRes.exitCode, 1);

      // 2. -14 in monitor awaits sibling in-flight ackPush('sent') before returning exitCode 2
      let ackSentDone = false;
      const expiredRes = await runManagedSession({
        state,
        account: { bot_token: 'tok', ilink_user_id: 'owner_wx' },
        instanceId: 1,
        log: silentLog,
        graceMs: 1000,
        pusherOpts: { pollMs: 60000, sendGapMs: 0 },
        client: {
          getUpdates: async () => {
            await new Promise((r) => setTimeout(r, 15));
            throw new IlinkSessionExpiredError('expired');
          },
          sendText: async () => {},
        },
        api: {
          claimPushes: async () => ({
            items: [{ id: 81, kind: 'scheduler', title: 'T', content: 'Body' }],
          }),
          ackPush: async (_id, _pushId, payload) => {
            assert.strictEqual(payload.result, 'sent');
            await new Promise((r) => setTimeout(r, 40));
            ackSentDone = true;
          },
          updateStatus: async () => {},
          chat: async () => ({}),
          pollTask: async () => ({}),
        },
      });
      assert.strictEqual(expiredRes.exitCode, 2);
      assert.strictEqual(ackSentDone, true);

      // 3. External stopSignal aborts monitor's default 2000ms backoff sleep immediately -> exitCode 0
      const backoffStopAc = new AbortController();
      const tStart = Date.now();
      setTimeout(() => backoffStopAc.abort(), 15);
      const backoffStopRes = await runManagedSession({
        state,
        account: { bot_token: 'tok', ilink_user_id: 'owner_wx' },
        instanceId: 1,
        stopSignal: backoffStopAc.signal,
        graceMs: 1000,
        log: silentLog,
        pusherOpts: { pollMs: 60000, sendGapMs: 0 },
        client: {
          getUpdates: async () => {
            throw new Error('transient poll failure');
          },
          sendText: async () => {},
        },
        api: {
          claimPushes: async () => ({ items: [] }),
          ackPush: async () => {},
          updateStatus: async () => {},
          chat: async () => ({}),
          pollTask: async () => ({}),
        },
      });
      assert.strictEqual(backoffStopRes.exitCode, 0);
      assert.ok(Date.now() - tStart < 500, 'expected monitor backoff sleep to abort immediately');

      // 4. External stopSignal resolves cleanly with exitCode 0 even if a worker hangs past graceMs
      const stopAc = new AbortController();
      setTimeout(() => stopAc.abort(), 15);
      const stopRes = await runManagedSession({
        state,
        account: { bot_token: 'tok', ilink_user_id: 'owner_wx' },
        instanceId: 1,
        stopSignal: stopAc.signal,
        graceMs: 30,
        log: silentLog,
        pusherOpts: { pollMs: 60000, sendGapMs: 0 },
        client: {
          getUpdates: () => new Promise(() => {}),
          sendText: async () => {},
        },
        api: {
          claimPushes: async () => ({ items: [] }),
          ackPush: async () => {},
          updateStatus: async () => {},
          chat: async () => ({}),
          pollTask: async () => ({}),
        },
      });
      assert.strictEqual(stopRes.exitCode, 0);
    } finally {
      fs.rmSync(tmpRoot, { recursive: true, force: true });
    }
  });
});
