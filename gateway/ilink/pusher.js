'use strict';

const { GatewayHttpError } = require('./api');
const { IlinkSessionExpiredError, IlinkContextInvalidError } = require('./client');
const { formatPushText, splitPushChunks } = require('./formatter');

const DEFAULT_LONG_POLL_MS = 25000;
const DEFAULT_MAX_CONTEXT_AGE_MS = 23 * 60 * 60 * 1000;
const DEFAULT_RENEWAL_HINT_AGE_MS = 18 * 60 * 60 * 1000;
const RENEWAL_HINT_FOOTER = '\n\n💡 微信推送会话即将到期，回复任意消息即可续期 24 小时';

function normalizePositiveInt(value, fallback) {
  const n = Number(value);
  if (!Number.isFinite(n) || n <= 0) return fallback;
  return Math.floor(n);
}

function normalizeNonNegativeInt(value, fallback) {
  const n = Number(value);
  if (!Number.isFinite(n) || n < 0) return fallback;
  return Math.floor(n);
}

function getContextAgeMs(ctx, nowMs = Date.now()) {
  if (!ctx || !ctx.updated_at) {
    return NaN;
  }
  const ms = Date.parse(ctx.updated_at);
  return Number.isFinite(ms) ? nowMs - ms : NaN;
}

function hasValidContext(ctx, account, opts = {}) {
  if (!ctx || !ctx.context_token || ctx.invalidated) {
    return false;
  }
  const hasOwner = Boolean(
    account && account.ilink_user_id ? ctx.from_user_id === account.ilink_user_id : ctx.from_user_id
  );
  if (!hasOwner) {
    return false;
  }
  const toUserId = (account && account.ilink_user_id) || ctx.from_user_id;
  if (!toUserId) {
    return false;
  }
  const maxAge =
    opts.maxContextAgeMs === undefined ? DEFAULT_MAX_CONTEXT_AGE_MS : Number(opts.maxContextAgeMs);
  if (Number.isFinite(maxAge) && maxAge > 0) {
    const nowMs = opts.nowMs === undefined ? Date.now() : opts.nowMs;
    const ageMs = getContextAgeMs(ctx, nowMs);
    if (Number.isFinite(ageMs) && ageMs >= maxAge) {
      return false;
    }
  }
  return true;
}

function createPusher({
  client,
  state,
  account,
  instanceId,
  api,
  log = console,
  signal,
  pollMs = process.env.ILINK_PUSH_POLL_MS,
  longPollMs = process.env.ILINK_PUSH_LONG_POLL_MS,
  maxContextAgeMs = process.env.ILINK_CONTEXT_MAX_AGE_MS,
  renewalHintAgeMs = process.env.ILINK_CONTEXT_RENEWAL_HINT_MS,
  batchLimit = process.env.ILINK_PUSH_BATCH_LIMIT,
  sendGapMs = process.env.ILINK_PUSH_SEND_GAP_MS,
  replyChunk = process.env.ILINK_REPLY_CHUNK,
  sleepImpl,
  nowFn = () => Date.now(),
} = {}) {
  const safePollMs = normalizePositiveInt(pollMs === undefined ? 3000 : pollMs, 3000);
  const safeLongPollMs =
    longPollMs === undefined
      ? sleepImpl
        ? 0
        : DEFAULT_LONG_POLL_MS
      : normalizeNonNegativeInt(longPollMs, DEFAULT_LONG_POLL_MS);
  const safeMaxContextAgeMs =
    maxContextAgeMs === undefined
      ? DEFAULT_MAX_CONTEXT_AGE_MS
      : normalizeNonNegativeInt(maxContextAgeMs, DEFAULT_MAX_CONTEXT_AGE_MS);
  const safeRenewalHintAgeMs =
    renewalHintAgeMs === undefined
      ? DEFAULT_RENEWAL_HINT_AGE_MS
      : normalizeNonNegativeInt(renewalHintAgeMs, DEFAULT_RENEWAL_HINT_AGE_MS);
  const safeBatchLimit = normalizePositiveInt(batchLimit === undefined ? 5 : batchLimit, 5);
  const safeSendGapMs = normalizeNonNegativeInt(sendGapMs === undefined ? 500 : sendGapMs, 500);
  const safeReplyChunk = normalizePositiveInt(replyChunk === undefined ? 1800 : replyChunk, 1800);

  let busy = false;
  let pendingWake = false;
  let wakeSleep = null;
  let activeClaimController = null;
  let activeClaimHasContext = false;
  let lastRenewalHintToken = '';

  function defaultAbortSleep(ms) {
    if (!Number.isFinite(ms) || ms <= 0 || (signal && signal.aborted)) {
      return Promise.resolve();
    }
    return new Promise((resolve) => {
      let done = false;
      const finish = () => {
        if (done) return;
        done = true;
        clearTimeout(timer);
        if (signal) signal.removeEventListener('abort', finish);
        resolve();
      };
      const timer = setTimeout(finish, ms);
      if (signal) signal.addEventListener('abort', finish, { once: true });
    });
  }

  function defaultWakeSleep(ms) {
    if (!Number.isFinite(ms) || ms <= 0 || pendingWake || (signal && signal.aborted)) {
      return Promise.resolve();
    }
    return new Promise((resolve) => {
      let done = false;
      const finish = () => {
        if (done) return;
        done = true;
        clearTimeout(timer);
        if (signal) signal.removeEventListener('abort', finish);
        if (wakeSleep === finish) wakeSleep = null;
        resolve();
      };
      wakeSleep = finish;
      const timer = setTimeout(finish, ms);
      if (signal) signal.addEventListener('abort', finish, { once: true });
    });
  }

  const waitGap = sleepImpl
    ? (ms) => {
        if (!Number.isFinite(ms) || ms <= 0 || (signal && signal.aborted)) return Promise.resolve();
        return sleepImpl(ms);
      }
    : defaultAbortSleep;

  const waitPoll = sleepImpl
    ? (ms) => {
        if (!Number.isFinite(ms) || ms <= 0 || pendingWake || (signal && signal.aborted)) {
          return Promise.resolve();
        }
        return sleepImpl(ms);
      }
    : defaultWakeSleep;

  async function sendChunkWithOnceRetry(toUserId, contextToken, text, clientId) {
    try {
      await client.sendText({ account, toUserId, contextToken, text, clientId, signal });
    } catch (err) {
      if (err instanceof IlinkSessionExpiredError || err instanceof IlinkContextInvalidError) {
        throw err;
      }
      if (signal && signal.aborted) {
        throw err;
      }
      await client.sendText({ account, toUserId, contextToken, text, clientId, signal });
    }
  }

  async function ackSentWithOnceRetry(pushId) {
    if (signal && signal.aborted) return;
    try {
      await api.ackPush(instanceId, pushId, { result: 'sent' }, { signal });
    } catch (err) {
      if (signal && signal.aborted) {
        return;
      }
      try {
        await api.ackPush(instanceId, pushId, { result: 'sent' }, { signal });
      } catch (retryErr) {
        log.warn?.('[ilink-pusher] ack sent failed:', retryErr.message);
      }
    }
  }

  async function processOne(item) {
    const ctx = state.readContext();
    const nowMs = nowFn();
    if (!hasValidContext(ctx, account, { nowMs, maxContextAgeMs: safeMaxContextAgeMs })) {
      const ageMs = getContextAgeMs(ctx, nowMs);
      const isAgeExpired =
        Boolean(ctx && ctx.context_token && !ctx.invalidated) &&
        safeMaxContextAgeMs > 0 &&
        Number.isFinite(ageMs) &&
        ageMs >= safeMaxContextAgeMs;
      await api
        .ackPush(
          instanceId,
          item.id,
          {
            result: 'waiting_context',
            error: isAgeExpired
              ? '微信会话上下文已超过 23 小时有效窗口，请在微信向机器人发送任意消息激活后重试'
              : '请先在微信向机器人发送任意一条消息以建立会话',
          },
          { signal }
        )
        .catch((ackErr) => {
          log.warn?.('[ilink-pusher] ack waiting_context failed:', ackErr.message);
        });
      return;
    }

    const toUserId = (account && account.ilink_user_id) || ctx.from_user_id;
    if (!toUserId) {
      await api
        .ackPush(
          instanceId,
          item.id,
          {
            result: 'waiting_context',
            error: '请先在微信向机器人发送任意一条消息以建立会话',
          },
          { signal }
        )
        .catch((ackErr) => {
          log.warn?.('[ilink-pusher] ack waiting_context failed:', ackErr.message);
        });
      return;
    }

    let formatted = formatPushText(item.title, item.content);
    const ageMs = getContextAgeMs(ctx, nowMs);
    const shouldAppendHint =
      item.kind !== 'test' &&
      safeRenewalHintAgeMs > 0 &&
      Number.isFinite(ageMs) &&
      ageMs >= safeRenewalHintAgeMs &&
      lastRenewalHintToken !== ctx.context_token;
    if (shouldAppendHint && formatted) {
      formatted += RENEWAL_HINT_FOOTER;
    }
    const chunks = splitPushChunks(formatted, safeReplyChunk);
    if (chunks.length === 0) {
      await ackSentWithOnceRetry(item.id);
      return;
    }

    let delivered = false;
    try {
      for (let i = 0; i < chunks.length; i += 1) {
        if (signal && signal.aborted) return;
        const clientId = `mf-push-${item.id}-${i}`;
        await sendChunkWithOnceRetry(toUserId, ctx.context_token, chunks[i], clientId);
        if (i + 1 < chunks.length && safeSendGapMs > 0) {
          await waitGap(safeSendGapMs);
        }
      }
      delivered = true;
      if (shouldAppendHint) {
        lastRenewalHintToken = ctx.context_token;
      }
    } catch (err) {
      if (err instanceof IlinkSessionExpiredError) {
        await api
          .updateStatus(instanceId, {
            status: 'session_expired',
            last_error: '微信登录态已过期，请重新扫码登录',
          })
          .catch(() => {});
        await api
          .ackPush(instanceId, item.id, {
            result: item.kind === 'test' ? 'failed' : 'retry',
            error: '微信登录态已过期，请重新扫码登录',
          })
          .catch(() => {});
        throw err;
      }
      if (err instanceof IlinkContextInvalidError) {
        const latest = state.readContext();
        if (!latest || latest.context_token === ctx.context_token) {
          state.writeContext({ ...(latest || ctx), invalidated: true });
        } else if (!latest.invalidated) {
          pendingWake = true;
        }
        await api
          .ackPush(instanceId, item.id, {
            result: 'waiting_context',
            error: '微信会话上下文已过期，请在微信向机器人发送任意消息后重试',
          })
          .catch((ackErr) => {
            log.warn?.('[ilink-pusher] ack waiting_context failed:', ackErr.message);
          });
        return;
      }
      if (signal && signal.aborted) {
        return;
      }
      log.warn?.('[ilink-pusher] send failed:', err.message);
      await api
        .ackPush(
          instanceId,
          item.id,
          {
            result: 'retry',
            error: err.message || '发送失败',
          },
          { signal }
        )
        .catch(() => {});
      return;
    }

    if (delivered && !(signal && signal.aborted)) {
      await ackSentWithOnceRetry(item.id);
    }
  }

  async function pumpOnce() {
    if (busy) {
      pendingWake = true;
      return false;
    }
    busy = true;
    let totalClaimed = 0;
    try {
      do {
        pendingWake = false;
        const ctx = state.readContext();
        const valid = hasValidContext(ctx, account, {
          nowMs: nowFn(),
          maxContextAgeMs: safeMaxContextAgeMs,
        });

        const claimController = new AbortController();
        const onOuterAbort = () => claimController.abort();
        if (signal) {
          if (signal.aborted) claimController.abort();
          else signal.addEventListener('abort', onOuterAbort, { once: true });
        }
        activeClaimController = claimController;
        activeClaimHasContext = valid;

        let claimed;
        try {
          const claimPayload = {
            has_context: valid,
            context_updated_at: (ctx && ctx.updated_at) || '',
            limit: safeBatchLimit,
          };
          const claimOpts = { signal: claimController.signal };
          if (safeLongPollMs > 0) {
            claimPayload.wait_ms = safeLongPollMs;
            claimOpts.timeoutMs = safeLongPollMs + 10000;
          }
          claimed = await api.claimPushes(instanceId, claimPayload, claimOpts);
        } catch (err) {
          if (claimController.signal.aborted && !(signal && signal.aborted) && pendingWake) {
            continue;
          }
          throw err;
        } finally {
          if (activeClaimController === claimController) {
            activeClaimController = null;
            activeClaimHasContext = false;
          }
          if (signal) {
            signal.removeEventListener('abort', onOuterAbort);
          }
        }

        const items = Array.isArray(claimed && claimed.items) ? claimed.items : [];
        totalClaimed += items.length;
        for (let i = 0; i < items.length; i += 1) {
          if (signal && signal.aborted) break;
          await processOne(items[i]);
          if (i + 1 < items.length && safeSendGapMs > 0) {
            await waitGap(safeSendGapMs);
          }
        }
      } while (pendingWake && (!signal || !signal.aborted));
    } finally {
      busy = false;
    }
    return totalClaimed > 0;
  }

  function wake() {
    pendingWake = true;
    if (wakeSleep) {
      wakeSleep();
    }
    if (activeClaimController && !activeClaimHasContext) {
      activeClaimController.abort();
    }
  }

  async function run() {
    let errorBackoffMs = 0;
    while (!signal || !signal.aborted) {
      let hadItems = false;
      try {
        hadItems = await pumpOnce();
        errorBackoffMs = 0;
      } catch (err) {
        if (err instanceof IlinkSessionExpiredError) {
          throw err;
        }
        if (err instanceof GatewayHttpError && (err.code === 1003 || err.code === 1004)) {
          break;
        }
        if (signal && signal.aborted) break;
        log.warn?.('[ilink-pusher] claim cycle failed:', err.message);
        errorBackoffMs = errorBackoffMs > 0 ? Math.min(errorBackoffMs * 2, 15000) : 1000;
        await waitPoll(errorBackoffMs);
        continue;
      }
      if (signal && signal.aborted) break;
      if (!pendingWake) {
        if (safeLongPollMs > 0) {
          if (!hadItems) {
            await waitPoll(200);
          }
        } else {
          await waitPoll(safePollMs);
        }
      }
    }
  }

  return {
    pumpOnce,
    wake,
    run,
  };
}

module.exports = {
  DEFAULT_LONG_POLL_MS,
  DEFAULT_MAX_CONTEXT_AGE_MS,
  DEFAULT_RENEWAL_HINT_AGE_MS,
  getContextAgeMs,
  hasValidContext,
  createPusher,
};
