'use strict';

const { IlinkSessionExpiredError, IlinkTimeoutError } = require('./client');

/** 微信记账确认命令：仅接受 8 位大写字母数字短码，避免误判自然语言。 */
const CONFIRM_CODE_RE = /^确认\s+([A-Z0-9]{8})$/;

function parseConfirmCommand(text) {
  const normalized = String(text || '').trim().toUpperCase();
  const match = CONFIRM_CODE_RE.exec(normalized);
  return match ? match[1] : null;
}

function splitReplyChunks(text, chunkSize = Number(process.env.ILINK_REPLY_CHUNK || 1800)) {
  const s = String(text || '');
  if (!s) return [];
  const size = Math.max(1, Number(chunkSize) || 1800);
  const out = [];
  for (let i = 0; i < s.length; i += size) {
    out.push(s.slice(i, i + size));
  }
  return out;
}

function extractMessageText(msg) {
  const items = Array.isArray(msg && msg.item_list) ? msg.item_list : [];
  for (const item of items) {
    if (!item) continue;
    if (item.type === 1 && item.text_item && typeof item.text_item.text === 'string') {
      const t = item.text_item.text.trim();
      if (t) return { kind: 'text', text: t };
    }
    if (item.type === 3 && item.voice_item && typeof item.voice_item.text === 'string') {
      const t = item.voice_item.text.trim();
      if (t) return { kind: 'text', text: t };
    }
  }
  return { kind: 'unsupported', text: '' };
}

function createDedupStore(state, { memoryMax = 2000, persistMax = 1000 } = {}) {
  const saved = state.readDedup();
  const initial = Array.isArray(saved && saved.ids) ? saved.ids.slice(-persistMax) : [];
  const lru = new Set(initial);

  function has(id) {
    if (!id) return false;
    return lru.has(String(id));
  }

  function add(id) {
    if (!id) return;
    const key = String(id);
    if (lru.has(key)) {
      lru.delete(key);
    }
    lru.add(key);
    while (lru.size > memoryMax) {
      const oldest = lru.values().next().value;
      lru.delete(oldest);
    }
    const persisted = Array.from(lru).slice(-persistMax);
    state.writeDedup({ ids: persisted });
  }

  return { has, add };
}

function abortableSleep(ms, signal) {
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

async function runMonitor({
  client,
  state,
  account,
  instanceId,
  api,
  log = console,
  signal,
  maxQueue = Number(process.env.ILINK_MAX_QUEUE || 8),
  replyChunk = Number(process.env.ILINK_REPLY_CHUNK || 1800),
  pollTaskOpts = {},
  onContextUpdated = () => {},
  sleepImpl,
  nowFn = () => Date.now(),
} = {}) {
  const pollAbort = new AbortController();
  const onExternalAbort = () => pollAbort.abort();
  if (signal) {
    if (signal.aborted) pollAbort.abort();
    else signal.addEventListener('abort', onExternalAbort, { once: true });
  }
  const activeSignal = pollAbort.signal;
  function cleanupAbort() {
    if (signal) signal.removeEventListener('abort', onExternalAbort);
  }

  const waitBackoff = sleepImpl || ((ms) => abortableSleep(ms, activeSignal));
  const dedup = createDedupStore(state);
  let cursor = (state.readCursor() && state.readCursor().get_updates_buf) || '';
  let backoffMs = 2000;
  let lastUnsupportedNoticeAt = 0;
  let lastQueueFullNoticeAt = 0;

  const queue = [];
  let drainPromise = null;

  async function sendWithRetry(toUserId, contextToken, text) {
    const chunks = splitReplyChunks(text, replyChunk);
    for (const chunk of chunks) {
      if (activeSignal.aborted) return;
      try {
        await client.sendText({ account, toUserId, contextToken, text: chunk, signal: activeSignal });
      } catch (err) {
        if (err instanceof IlinkSessionExpiredError || activeSignal.aborted) throw err;
        await client.sendText({ account, toUserId, contextToken, text: chunk, signal: activeSignal });
      }
    }
  }

  async function drainQueue() {
    while (queue.length > 0 && !activeSignal.aborted) {
      const job = queue.shift();
      const confirmCode = parseConfirmCommand(job.text);
      try {
        let reply = '';
        if (confirmCode) {
          const confirmRes = await api.confirm(instanceId, job.imUserId, confirmCode, {
            signal: activeSignal,
          });
          reply = (confirmRes && confirmRes.reply) || '记账确认完成。';
        } else {
          const chatRes = await api.chat(instanceId, job.imUserId, job.text, {
            signal: activeSignal,
          });
          if (chatRes && chatRes.task_id) {
            const taskRes = await api.pollTask(instanceId, chatRes.task_id, {
              ...pollTaskOpts,
              signal: activeSignal,
            });
            reply = (taskRes && taskRes.reply) || '';
          } else if (chatRes && chatRes.reply) {
            reply = chatRes.reply;
          }
        }
        if (reply && !activeSignal.aborted) {
          await sendWithRetry(job.fromUserId, job.contextToken, reply);
        }
      } catch (err) {
        if (err instanceof IlinkSessionExpiredError) {
          await api
            .updateStatus(instanceId, {
              status: 'session_expired',
              last_error: '微信登录态已过期，请重新扫码登录',
            })
            .catch(() => {});
          throw err;
        }
        if (activeSignal.aborted) {
          break;
        }
        log.error?.('[ilink-monitor] message processing failed:', err.message);
        await sendWithRetry(
          job.fromUserId,
          job.contextToken,
          `${confirmCode ? '记账确认失败' : '查询失败'}：${err.message || '服务暂时不可用'}`
        ).catch(() => {});
      }
    }
  }

  let fatalError = null;
  function setFatalError(err) {
    if (!fatalError) fatalError = err;
    pollAbort.abort();
  }

  while (!signal || !signal.aborted) {
    if (fatalError) {
      cleanupAbort();
      throw fatalError;
    }
    let res;
    try {
      res = await client.getUpdates({ account, cursor, signal: activeSignal });
      backoffMs = 2000;
    } catch (err) {
      if (fatalError) {
        cleanupAbort();
        throw fatalError;
      }
      if (signal && signal.aborted) break;
      if (err instanceof IlinkSessionExpiredError) {
        await api
          .updateStatus(instanceId, {
            status: 'session_expired',
            last_error: '微信登录态已过期，请重新扫码登录',
          })
          .catch(() => {});
        cleanupAbort();
        throw err;
      }
      if (err instanceof IlinkTimeoutError) {
        continue;
      }
      log.warn?.('[ilink-monitor] getupdates error:', err.message);
      await waitBackoff(backoffMs);
      if (signal && signal.aborted) break;
      backoffMs = Math.min(backoffMs * 2, 60000);
      continue;
    }

    if (res && typeof res.get_updates_buf === 'string' && res.get_updates_buf && res.get_updates_buf !== cursor) {
      cursor = res.get_updates_buf;
      state.writeCursor({ get_updates_buf: cursor });
    }

    const msgs = Array.isArray(res && res.msgs) ? res.msgs : [];
    for (const msg of msgs) {
      if (!msg) continue;
      if (msg.message_type === 2) continue;
      if (msg.group_id) continue;
      if (!msg.from_user_id) continue;
      if (account.ilink_user_id && msg.from_user_id !== account.ilink_user_id) continue;

      if (msg.message_id && dedup.has(msg.message_id)) continue;

      if (msg.context_token) {
        const updatedAt = new Date(nowFn()).toISOString();
        state.writeContext({
          context_token: msg.context_token,
          from_user_id: msg.from_user_id,
          updated_at: updatedAt,
          invalidated: false,
        });
        try {
          if (typeof onContextUpdated === 'function') {
            onContextUpdated({ updatedAt, contextToken: msg.context_token });
          }
        } catch {
          // Ignore wake callback errors
        }
      }

      const extracted = extractMessageText(msg);
      const contextToken = msg.context_token || '';
      if (extracted.kind !== 'text') {
        if (msg.message_id) dedup.add(msg.message_id);
        const now = nowFn();
        if (now - lastUnsupportedNoticeAt >= 600000) {
          lastUnsupportedNoticeAt = now;
          await sendWithRetry(msg.from_user_id, contextToken, '目前仅支持文字消息').catch((err) => {
            if (err instanceof IlinkSessionExpiredError) setFatalError(err);
          });
        }
        continue;
      }

      if (queue.length >= maxQueue) {
        const now = nowFn();
        if (now - lastQueueFullNoticeAt >= 60000) {
          lastQueueFullNoticeAt = now;
          await sendWithRetry(msg.from_user_id, contextToken, '消息过多，请稍后再试').catch((err) => {
            if (err instanceof IlinkSessionExpiredError) setFatalError(err);
          });
        }
        continue;
      }

      if (msg.message_id) dedup.add(msg.message_id);
      queue.push({
        fromUserId: msg.from_user_id,
        imUserId: `ilink:${msg.from_user_id}`,
        contextToken,
        text: extracted.text,
      });
      if (!drainPromise) {
        drainPromise = drainQueue()
          .catch((err) => {
            setFatalError(err);
          })
          .finally(() => {
            drainPromise = null;
          });
      }
    }
  }

  pollAbort.abort();
  if (drainPromise) {
    await drainPromise.catch(() => {});
  }
  cleanupAbort();
  if (fatalError) {
    throw fatalError;
  }
}

module.exports = {
  parseConfirmCommand,
  splitReplyChunks,
  extractMessageText,
  createDedupStore,
  runMonitor,
};
