'use strict';

const { IlinkSessionExpiredError, IlinkTimeoutError } = require('./client');
const { parseImControlCommand, formatPendingListReply } = require('../lib/media');

function parseConfirmCommand(text) {
  const cmd = parseImControlCommand(text);
  return cmd && cmd.type === 'confirm' ? cmd.code : null;
}

function parseCancelCommand(text) {
  const cmd = parseImControlCommand(text);
  return cmd && cmd.type === 'cancel' ? cmd.code : null;
}

function isPendingCommand(text) {
  const cmd = parseImControlCommand(text);
  return Boolean(cmd && cmd.type === 'pending');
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

function extractMessageContent(msg) {
  const items = Array.isArray(msg && msg.item_list) ? msg.item_list : [];
  const texts = [];
  let imageItem = null;
  for (const item of items) {
    if (!item) continue;
    if (item.type === 1 && item.text_item && typeof item.text_item.text === 'string') {
      const t = item.text_item.text.trim();
      if (t) texts.push(t);
    } else if (item.type === 3 && item.voice_item && typeof item.voice_item.text === 'string') {
      const t = item.voice_item.text.trim();
      if (t) texts.push(t);
    } else if (!imageItem && item.type === 2 && item.image_item) {
      imageItem = item.image_item;
    }
  }
  const text = texts.join(' ').trim();
  if (imageItem) return { kind: 'image', text, imageItem };
  if (text) return { kind: 'text', text };
  return { kind: 'unsupported', text: '' };
}

function extractMessageText(msg) {
  const c = extractMessageContent(msg);
  return c.kind === 'text' ? c : { kind: 'unsupported', text: '' };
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
      const cmd = job.kind === 'text' ? parseImControlCommand(job.text) : null;
      try {
        let reply = '';
        if (cmd && cmd.type === 'confirm') {
          const confirmRes = await api.confirm(instanceId, job.imUserId, cmd.code, {
            signal: activeSignal,
          });
          reply = (confirmRes && confirmRes.reply) || '记账确认完成。';
        } else if (cmd && cmd.type === 'cancel') {
          await api.cancel(instanceId, job.imUserId, cmd.code, { signal: activeSignal });
          reply = `已取消待确认草案 ${cmd.code}。`;
        } else if (cmd && cmd.type === 'pending') {
          const pendingRes = await api.pending(instanceId, job.imUserId, { signal: activeSignal });
          reply = formatPendingListReply(pendingRes && pendingRes.list);
        } else {
          let imageDataUri = '';
          if (job.kind === 'image' && job.imageItem) {
            if (typeof client.downloadImage !== 'function') {
              await sendWithRetry(job.fromUserId, job.contextToken, '当前客户端不支持图片下载');
              continue;
            }
            try {
              imageDataUri = await client.downloadImage({
                account,
                imageItem: job.imageItem,
                signal: activeSignal,
              });
            } catch (imgErr) {
              if (imgErr instanceof IlinkSessionExpiredError || activeSignal.aborted) throw imgErr;
              await sendWithRetry(
                job.fromUserId,
                job.contextToken,
                `图片处理失败：${(imgErr && imgErr.message) || '下载或解密失败'}（仅支持 4MB 以内的 JPG/PNG/WebP 图片）`
              );
              continue;
            }
          }
          const chatRes = await api.chat(instanceId, job.imUserId, job.text || '', {
            imageDataUri,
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
        const failLabel =
          cmd && cmd.type === 'confirm'
            ? '记账确认失败'
            : cmd && cmd.type === 'cancel'
              ? '取消草案失败'
              : '查询失败';
        await sendWithRetry(
          job.fromUserId,
          job.contextToken,
          `${failLabel}：${err.message || '服务暂时不可用'}`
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

      const extracted = extractMessageContent(msg);
      const contextToken = msg.context_token || '';
      if (extracted.kind !== 'text' && extracted.kind !== 'image') {
        if (msg.message_id) dedup.add(msg.message_id);
        const now = nowFn();
        if (now - lastUnsupportedNoticeAt >= 600000) {
          lastUnsupportedNoticeAt = now;
          await sendWithRetry(msg.from_user_id, contextToken, '目前仅支持文字与图片消息').catch((err) => {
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
        kind: extracted.kind,
        text: extracted.text,
        imageItem: extracted.imageItem || null,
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
  parseCancelCommand,
  isPendingCommand,
  splitReplyChunks,
  extractMessageContent,
  extractMessageText,
  createDedupStore,
  runMonitor,
};
