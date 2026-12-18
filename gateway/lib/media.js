'use strict';

const dns = require('dns');
const http = require('http');
const https = require('https');
const net = require('net');
const { Readable } = require('stream');

const MAX_IMAGE_BYTES = 4 * 1024 * 1024;
const MAX_REDIRECTS = 3;
const REDIRECT_STATUSES = new Set([301, 302, 303, 307, 308]);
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

function parseIpv6Groups(addr) {
  const halves = addr.split('::');
  if (halves.length > 2) return null;

  const parseSide = (side) => {
    if (!side) return [];
    const tokens = side.split(':');
    const out = [];
    for (let i = 0; i < tokens.length; i += 1) {
      const tok = tokens[i];
      if (!tok) return null;
      if (tok.includes('.')) {
        if (i !== tokens.length - 1 || net.isIPv4(tok) === false) return null;
        const octets = tok.split('.').map(Number);
        out.push((octets[0] << 8) | octets[1], (octets[2] << 8) | octets[3]);
      } else {
        if (!/^[0-9a-f]{1,4}$/i.test(tok)) return null;
        out.push(parseInt(tok, 16));
      }
    }
    return out;
  };

  const left = parseSide(halves[0]);
  if (!left) return null;
  if (halves.length === 1) {
    return left.length === 8 ? left : null;
  }
  const right = parseSide(halves[1]);
  if (!right) return null;
  const fill = 8 - (left.length + right.length);
  if (fill < 1) return null;
  return [...left, ...new Array(fill).fill(0), ...right];
}

function groupsToIpv4(hi, lo) {
  return `${(hi >> 8) & 0xff}.${hi & 0xff}.${(lo >> 8) & 0xff}.${lo & 0xff}`;
}

function isBlockedIp(ip, { allowPrivate = false } = {}) {
  const raw = String(ip || '').trim().replace(/^\[|\]$/g, '').toLowerCase();
  if (!raw || raw.includes('%')) return true;
  const family = net.isIP(raw);
  if (family === 0) return true;

  if (family === 4) {
    const parts = raw.split('.').map(Number);
    const [a, b] = parts;
    // Cloud metadata & link-local (169.254.0.0/16), 0.0.0.0/8, multicast/reserved (>=224) ALWAYS blocked
    if (a === 169 && b === 254) return true;
    if (a === 0 || a >= 224) return true;
    if (allowPrivate) return false;
    if (a === 127 || a === 10) return true;
    if (a === 172 && b >= 16 && b <= 31) return true;
    if (a === 192 && b === 168) return true;
    if (a === 100 && b >= 64 && b <= 127) return true;
    return false;
  }

  const groups = parseIpv6Groups(raw);
  if (!groups) return true;
  const prefixAllZero = groups[0] === 0 && groups[1] === 0 && groups[2] === 0 && groups[3] === 0 && groups[4] === 0;
  // IPv4-mapped IPv6 (::ffff:a.b.c.d / ::ffff:7f00:1)
  if (prefixAllZero && groups[5] === 0xffff) {
    return isBlockedIp(groupsToIpv4(groups[6], groups[7]), { allowPrivate });
  }
  // NAT64 well-known prefix (64:ff9b::/96)
  if (groups[0] === 0x0064 && groups[1] === 0xff9b && groups[2] === 0 && groups[3] === 0 && groups[4] === 0 && groups[5] === 0) {
    return isBlockedIp(groupsToIpv4(groups[6], groups[7]), { allowPrivate });
  }
  // IPv4-compatible IPv6 (::a.b.c.d excluding :: and ::1)
  if (prefixAllZero && groups[5] === 0 && (groups[6] !== 0 || groups[7] > 1)) {
    return isBlockedIp(groupsToIpv4(groups[6], groups[7]), { allowPrivate });
  }
  // Link-local (fe80::/10) and multicast (ff00::/8) ALWAYS blocked
  if ((groups[0] & 0xffc0) === 0xfe80) return true;
  if ((groups[0] & 0xff00) === 0xff00) return true;
  if (allowPrivate) return false;
  // Loopback (::1), Unspecified (::), Unique Local (fc00::/7), deprecated site-local (fec0::/10)
  const isAllZero = prefixAllZero && groups[5] === 0 && groups[6] === 0 && groups[7] === 0;
  const isLoopback = prefixAllZero && groups[5] === 0 && groups[6] === 0 && groups[7] === 1;
  if (isAllZero || isLoopback) return true;
  if ((groups[0] & 0xfe00) === 0xfc00) return true;
  if ((groups[0] & 0xffc0) === 0xfec0) return true;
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
  if (u.username || u.password) return true;
  const host = u.hostname.toLowerCase().replace(/\.+$/, '');
  if (!host) return true;
  if (
    host === 'metadata.google.internal' ||
    host === 'metadata.goog' ||
    host === 'metadata' ||
    host === '169.254.169.254'
  ) {
    return true;
  }
  if (
    !allowPrivate &&
    (host === 'localhost' ||
      host.endsWith('.localhost') ||
      host === 'localhost.localdomain' ||
      host.endsWith('.local') ||
      host.endsWith('.internal'))
  ) {
    return true;
  }
  const cleanIp = host.replace(/^\[|\]$/g, '');
  if (net.isIP(cleanIp)) {
    return isBlockedIp(cleanIp, { allowPrivate });
  }
  return false;
}

async function cancelResponseBody(res) {
  if (!res || !res.body) return;
  if (typeof res.body.cancel === 'function') {
    await res.body.cancel().catch(() => {});
  } else if (typeof res.body.destroy === 'function') {
    res.body.destroy();
  }
}

async function assertSafeMediaUrl(rawUrl, { allowPrivate = false, lookupImpl = dns.promises.lookup } = {}) {
  let u;
  try {
    u = new URL(String(rawUrl || ''));
  } catch {
    throw new Error('图片链接地址不受允许');
  }
  if (u.protocol !== 'http:' && u.protocol !== 'https:') {
    throw new Error('图片链接地址不受允许');
  }
  if (u.username || u.password) {
    throw new Error('图片链接不允许包含认证信息');
  }
  if (isBlockedUrl(u.toString(), { allowPrivate })) {
    throw new Error('图片链接地址不受允许');
  }
  const rawHost = u.hostname.replace(/^\[|\]$/g, '');
  const directFamily = net.isIP(rawHost);
  if (directFamily !== 0) {
    if (isBlockedIp(rawHost, { allowPrivate })) {
      throw new Error('图片链接地址不受允许');
    }
    return {
      url: u,
      hostname: rawHost,
      addresses: [{ address: rawHost, family: directFamily }],
    };
  }

  let resolved;
  try {
    resolved = await lookupImpl(rawHost, { all: true, verbatim: true });
  } catch {
    throw new Error('图片链接地址解析失败');
  }
  const list = Array.isArray(resolved) ? resolved : resolved ? [resolved] : [];
  const addresses = [];
  for (const item of list) {
    const addr = typeof item === 'string' ? item : item && item.address;
    const fam = (item && item.family) || net.isIP(String(addr || ''));
    if (addr && fam) {
      addresses.push({ address: String(addr), family: fam });
    }
  }
  if (addresses.length === 0) {
    throw new Error('图片链接地址解析失败');
  }
  for (const entry of addresses) {
    if (isBlockedIp(entry.address, { allowPrivate })) {
      throw new Error('图片链接地址不受允许');
    }
  }
  return { url: u, hostname: rawHost, addresses };
}

async function readResponseBytesWithLimit(res, maxBytes, { signal } = {}) {
  const clHeader = res && res.headers && typeof res.headers.get === 'function' ? res.headers.get('content-length') : null;
  if (clHeader !== null && clHeader !== undefined && clHeader !== '') {
    const cl = Number(clHeader);
    if (Number.isFinite(cl) && cl > maxBytes) {
      await cancelResponseBody(res);
      throw new Error('图片体积超过 4MB 上限');
    }
  }
  if (!res || !res.body) {
    throw new Error('图片响应缺少可读流');
  }

  if (typeof res.body.getReader === 'function') {
    const reader = res.body.getReader();
    const chunks = [];
    let total = 0;
    const onAbort = () => {
      reader.cancel(signal && signal.reason).catch(() => {});
    };
    if (signal) {
      if (signal.aborted) {
        await reader.cancel(signal.reason).catch(() => {});
        throw signal.reason || Object.assign(new Error('Aborted'), { name: 'AbortError' });
      }
      signal.addEventListener('abort', onAbort, { once: true });
    }
    try {
      while (true) {
        const { done, value } = await reader.read();
        if (done) break;
        const chunk = Buffer.isBuffer(value) ? value : Buffer.from(value);
        total += chunk.length;
        if (total > maxBytes) {
          await reader.cancel().catch(() => {});
          throw new Error('图片体积超过 4MB 上限');
        }
        chunks.push(chunk);
      }
      return Buffer.concat(chunks, total);
    } finally {
      if (signal) signal.removeEventListener('abort', onAbort);
      if (typeof reader.releaseLock === 'function') {
        try {
          reader.releaseLock();
        } catch {}
      }
    }
  }

  if (typeof res.body[Symbol.asyncIterator] === 'function') {
    const chunks = [];
    let total = 0;
    const onAbort = () => {
      if (typeof res.body.destroy === 'function') res.body.destroy(signal && signal.reason);
    };
    if (signal) {
      if (signal.aborted) {
        onAbort();
        throw signal.reason || Object.assign(new Error('Aborted'), { name: 'AbortError' });
      }
      signal.addEventListener('abort', onAbort, { once: true });
    }
    try {
      for await (const value of res.body) {
        const chunk = Buffer.isBuffer(value) ? value : Buffer.from(value);
        total += chunk.length;
        if (total > maxBytes) {
          if (typeof res.body.destroy === 'function') res.body.destroy();
          throw new Error('图片体积超过 4MB 上限');
        }
        chunks.push(chunk);
      }
      return Buffer.concat(chunks, total);
    } finally {
      if (signal) signal.removeEventListener('abort', onAbort);
    }
  }

  throw new Error('图片响应缺少可读流');
}

function makePinnedLookup(addresses) {
  return (_hostname, options, callback) => {
    let cb = callback;
    let opts = options;
    if (typeof opts === 'function') {
      cb = opts;
      opts = {};
    }
    if (opts && opts.all) {
      cb(null, addresses);
      return;
    }
    const wantFamily = opts && (opts.family === 4 || opts.family === 6) ? opts.family : 0;
    const picked = (wantFamily && addresses.find((a) => a.family === wantFamily)) || addresses[0];
    cb(null, picked.address, picked.family);
  };
}

function pinnedHttpGet(parsedUrl, addresses, { headers = {}, signal } = {}) {
  return new Promise((resolve, reject) => {
    if (signal && signal.aborted) {
      reject(signal.reason || Object.assign(new Error('The operation was aborted'), { name: 'AbortError' }));
      return;
    }
    const isHttps = parsedUrl.protocol === 'https:';
    const mod = isHttps ? https : http;
    const rawHost = parsedUrl.hostname.replace(/^\[|\]$/g, '');
    const req = mod.request(
      parsedUrl,
      {
        method: 'GET',
        headers,
        lookup: makePinnedLookup(addresses),
        ...(isHttps && !net.isIP(rawHost) ? { servername: rawHost } : {}),
      },
      (msg) => {
        if (signal) signal.removeEventListener('abort', onAbort);
        const rawStream = Readable.toWeb(msg);
        const wrappedBody = {
          getReader() {
            const inner = rawStream.getReader();
            return {
              read: () => inner.read(),
              cancel: async (reason) => {
                msg.destroy();
                req.destroy();
                return inner.cancel(reason).catch(() => {});
              },
              releaseLock: () => inner.releaseLock(),
            };
          },
          cancel: async (reason) => {
            msg.destroy();
            req.destroy();
            return rawStream.cancel(reason).catch(() => {});
          },
          destroy: () => {
            msg.destroy();
            req.destroy();
          },
        };
        const status = msg.statusCode || 0;
        const respHeaders = new Headers();
        for (const [k, v] of Object.entries(msg.headers || {})) {
          if (v === undefined) continue;
          if (Array.isArray(v)) {
            for (const item of v) respHeaders.append(k, String(item));
          } else {
            respHeaders.set(k, String(v));
          }
        }
        resolve({
          ok: status >= 200 && status < 300,
          status,
          headers: respHeaders,
          body: wrappedBody,
        });
      }
    );

    const onAbort = () => {
      const err = (signal && signal.reason) || Object.assign(new Error('The operation was aborted'), { name: 'AbortError' });
      req.destroy(err);
    };
    if (signal) {
      signal.addEventListener('abort', onAbort, { once: true });
    }
    req.on('error', (err) => {
      if (signal) signal.removeEventListener('abort', onAbort);
      reject(err);
    });
    req.end();
  });
}

function stripCrossOriginCredHeaders(headers, prevUrl, nextUrl) {
  if (!headers || typeof headers !== 'object') return {};
  if (prevUrl.origin === nextUrl.origin) return { ...headers };
  const sanitized = {};
  for (const [k, v] of Object.entries(headers)) {
    const lower = k.toLowerCase();
    if (lower === 'authorization' || lower === 'cookie') continue;
    sanitized[k] = v;
  }
  return sanitized;
}

async function downloadImageBuffer(
  url,
  {
    fetchImpl,
    lookupImpl = dns.promises.lookup,
    timeoutMs = 15000,
    maxBytes = MAX_IMAGE_BYTES,
    maxRedirects = MAX_REDIRECTS,
    allowPrivate = false,
    headers = {},
    signal,
    validateUrl,
  } = {}
) {
  const signals = [AbortSignal.timeout(timeoutMs)];
  if (signal) signals.push(signal);
  const combined = typeof AbortSignal.any === 'function' ? AbortSignal.any(signals) : signals[0];

  let currentUrl = String(url || '');
  let hopHeaders = { ...(headers || {}) };

  for (let redirects = 0; ; redirects += 1) {
    if (typeof validateUrl === 'function') {
      await validateUrl(currentUrl);
    }
    const resolved = await assertSafeMediaUrl(currentUrl, { allowPrivate, lookupImpl });
    const usePinnedTransport = !fetchImpl || fetchImpl === globalThis.fetch;
    const res = usePinnedTransport
      ? await pinnedHttpGet(resolved.url, resolved.addresses, {
          headers: hopHeaders,
          signal: combined,
        })
      : await fetchImpl(resolved.url.toString(), {
          method: 'GET',
          headers: hopHeaders,
          redirect: 'manual',
          signal: combined,
        });

    if (res && REDIRECT_STATUSES.has(res.status)) {
      await cancelResponseBody(res);
      if (redirects >= maxRedirects) {
        throw new Error('图片链接重定向次数过多');
      }
      const location = res.headers && typeof res.headers.get === 'function' ? res.headers.get('location') : '';
      if (!location) {
        throw new Error('图片重定向缺少目标地址');
      }
      const nextParsed = new URL(location, resolved.url);
      hopHeaders = stripCrossOriginCredHeaders(hopHeaders, resolved.url, nextParsed);
      currentUrl = nextParsed.toString();
      continue;
    }

    if (!res || !res.ok) {
      await cancelResponseBody(res);
      throw new Error(`下载图片失败 (HTTP ${res ? res.status : 'unknown'})`);
    }
    return readResponseBytesWithLimit(res, maxBytes, { signal: combined });
  }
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
  MAX_REDIRECTS,
  detectImageMime,
  isBlockedIp,
  isBlockedUrl,
  assertSafeMediaUrl,
  readResponseBytesWithLimit,
  downloadImageBuffer,
  downloadImageAsDataUri,
  extractOneBotMessage,
  parseImControlCommand,
  formatPendingListReply,
};
