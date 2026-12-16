'use strict';

const net = require('net');

const MAX_IMAGE_BYTES = 4 * 1024 * 1024;
const CONFIRM_CMD_RE = /^(?:确认|\/confirm)\s+([A-Z0-9]{8})$/i;
const CANCEL_CMD_RE = /^(?:取消|\/cancel)\s+([A-Z0-9]{8})$/i;
const PENDING_CMD_RE = /^(?:待确认|\/pending)$/i;

function detectImageMime(buf) {
  if (!Buffer.isBuffer(buf) || buf.length < 12) return '';
  if (buf[0] === 0xff && buf[1] === 0xd8 && buf[2] === 0xff) return 'image/jpeg';
  if (
    buf[0] === 0x89 &&
    buf[1] === 0x50 &&
    buf[2] === 0x4e &&
    buf[3] === 0x47 &&
    buf[4] === 0x0d &&
    buf[5] === 0x0a &&
    buf[6] === 0x1a &&
    buf[7] === 0x0a
  ) {
    return 'image/png';
  }
  if (buf.subarray(0, 4).toString('ascii') === 'RIFF' && buf.subarray(8, 12).toString('ascii') === 'WEBP') {
    return 'image/webp';
  }
  return '';
}

function isBlockedIp(ip, { allowPrivate = false } = {}) {
  const clean = String(ip || '').replace(/^\[|\]$/g, '').toLowerCase();
  if (!clean) return true;
  if (clean.startsWith('::ffff:')) {
    return isBlockedIp(clean.slice(7), { allowPrivate });
  }
  const family = net.isIP(clean);
  if (family === 4) {
    const parts = clean.split('.').map(Number);
    const [a, b] = parts;
    // Cloud metadata & link-local (169.254.0.0/16) are ALWAYS blocked
    if (a === 169 && b === 254) return true;
    if (a === 0) return true;
    if (allowPrivate) return false;
    if (a === 127 || a === 10) return true;
    if (a === 172 && b >= 16 && b <= 31) return true;
    if (a === 192 && b === 168) return true;
    if (a === 100 && b >= 64 && b <= 127) return true;
    return false;
  }
  if (family === 6) {
    if (clean.startsWith('fe80:')) return true; // link-local always blocked
    if (allowPrivate) return false;
    if (clean === '::1' || clean === '::' || clean.startsWith('fc') || clean.startsWith('fd')) {
      return true;
    }
    return false;
  }
  return false;
}

function isBlockedUrl(rawUrl, { allowPrivate = false } = {}) {
  let u;
  try {
    u = new URL(String(rawUrl || ''));
  } catch {
    return true;
  }
  if (u.protocol !== 'http:' && u.protocol !== 'https:') return true;
  const host = u.hostname.toLowerCase();
  if (!host) return true;
  if (host === 'metadata.google.internal' || host === '169.254.169.254') return true;
  if (!allowPrivate && (host === 'localhost' || host.endsWith('.localhost'))) return true;
  if (net.isIP(host.replace(/^\[|\]$/g, ''))) {
    return isBlockedIp(host, { allowPrivate });
  }
  return false;
}

async function readResponseBytesWithLimit(res, maxBytes) {
  const cl = Number(res.headers && res.headers.get && res.headers.get('content-length'));
  if (Number.isFinite(cl) && cl > maxBytes) {
    throw new Error('图片体积超过 4MB 上限');
  }
  if (res.body && typeof res.body.getReader === 'function') {
    const reader = res.body.getReader();
    const chunks = [];
    let total = 0;
    while (true) {
      const { done, value } = await reader.read();
      if (done) break;
      const chunk = Buffer.from(value);
      total += chunk.length;
      if (total > maxBytes) {
        await reader.cancel().catch(() => {});
        throw new Error('图片体积超过 4MB 上限');
      }
      chunks.push(chunk);
    }
    return Buffer.concat(chunks, total);
  }
  const ab = await res.arrayBuffer();
  const buf = Buffer.from(ab);
  if (buf.length > maxBytes) {
    throw new Error('图片体积超过 4MB 上限');
  }
  return buf;
}

async function downloadImageBuffer(
  url,
  { fetchImpl = fetch, timeoutMs = 15000, maxBytes = MAX_IMAGE_BYTES, allowPrivate = false, headers = {}, signal } = {}
) {
  if (isBlockedUrl(url, { allowPrivate })) {
    throw new Error('图片链接地址不受允许');
  }
  const signals = [AbortSignal.timeout(timeoutMs)];
  if (signal) signals.push(signal);
  const combined = typeof AbortSignal.any === 'function' ? AbortSignal.any(signals) : signals[0];
  const res = await fetchImpl(url, { method: 'GET', headers, signal: combined });
  if (!res || !res.ok) {
    throw new Error(`下载图片失败 (HTTP ${res ? res.status : 'unknown'})`);
  }
  return readResponseBytesWithLimit(res, maxBytes);
}

async function downloadImageAsDataUri(url, opts = {}) {
  const buf = await downloadImageBuffer(url, opts);
  const mime = detectImageMime(buf);
  if (!mime) {
    throw new Error('不支持的图片格式（仅支持 JPG/PNG/WebP）');
  }
  return `data:${mime};base64,${buf.toString('base64')}`;
}

function unescapeCqValue(v) {
  return String(v || '')
    .replace(/&amp;/g, '&')
    .replace(/&#44;/g, ',')
    .replace(/&#91;/g, '[')
    .replace(/&#93;/g, ']');
}

function extractOneBotMessage(event) {
  if (!event || typeof event !== 'object') return { text: '', imageUrl: '' };
  if (Array.isArray(event.message)) {
    const textParts = [];
    let imageUrl = '';
    for (const seg of event.message) {
      if (!seg || typeof seg !== 'object') continue;
      if (seg.type === 'text' && seg.data && typeof seg.data.text === 'string') {
        textParts.push(seg.data.text);
      } else if (!imageUrl && seg.type === 'image' && seg.data) {
        const cand = seg.data.url || seg.data.file || '';
        if (/^https?:\/\//i.test(cand)) imageUrl = cand;
      }
    }
    return { text: textParts.join('').trim(), imageUrl };
  }
  const raw = String(event.raw_message || event.message || '');
  let imageUrl = '';
  const cqRe = /\[CQ:image,([^\]]+)\]/i;
  const m = cqRe.exec(raw);
  if (m) {
    const attrs = m[1].split(',');
    for (const part of attrs) {
      const eq = part.indexOf('=');
      if (eq <= 0) continue;
      const k = part.slice(0, eq).trim().toLowerCase();
      const v = unescapeCqValue(part.slice(eq + 1).trim());
      if ((k === 'url' || (k === 'file' && !imageUrl)) && /^https?:\/\//i.test(v)) {
        imageUrl = v;
        if (k === 'url') break;
      }
    }
  }
  const text = raw.replace(/\[CQ:[^\]]+\]/g, '').trim();
  return { text, imageUrl };
}

function parseImControlCommand(text) {
  const s = String(text || '').trim();
  const cfm = CONFIRM_CMD_RE.exec(s);
  if (cfm) return { type: 'confirm', code: cfm[1].toUpperCase() };
  const cxl = CANCEL_CMD_RE.exec(s);
  if (cxl) return { type: 'cancel', code: cxl[1].toUpperCase() };
  if (PENDING_CMD_RE.test(s)) return { type: 'pending' };
  return null;
}

function formatPendingListReply(list, nowSec = Math.floor(Date.now() / 1000)) {
  if (!Array.isArray(list) || list.length === 0) {
    return '当前没有待确认的记账草案。';
  }
  const lines = [`待确认草案（${list.length} 条）：`];
  for (const item of list) {
    const sum = (item && item.summary) || {};
    const args = (item && item.args) || {};
    const amt = sum.amount || args.amount || '0';
    const remMin = Math.max(1, Math.ceil(((Number(item.expires_at) || nowSec) - nowSec) / 60));
    const kind =
      item.action_type === 'transfer'
        ? '转账'
        : item.action_type === 'transaction'
          ? '交易'
          : sum.type === 'income' || args.type === 'income'
            ? '收入'
            : '支出';
    const tag = item.source === 'receipt_ocr' ? '小票' : '对话';
    lines.push(`• [${item.code}] ${tag}${kind} ¥${amt}（剩余 ${remMin} 分钟）`);
  }
  lines.push('回复「确认 <短码>」记账，或「取消 <短码>」作废。');
  return lines.join('\n');
}

module.exports = {
  MAX_IMAGE_BYTES,
  detectImageMime,
  isBlockedIp,
  isBlockedUrl,
  downloadImageBuffer,
  downloadImageAsDataUri,
  extractOneBotMessage,
  parseImControlCommand,
  formatPendingListReply,
};
