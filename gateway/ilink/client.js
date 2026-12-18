'use strict';

const crypto = require('crypto');
const { MAX_IMAGE_BYTES, detectImageMime, downloadImageBuffer } = require('../lib/media');

const BASE_URL = 'https://ilinkai.weixin.qq.com';
const DEFAULT_MEDIA_HOST_SUFFIXES = ['weixin.qq.com', 'qpic.cn', 'wechat.com'];
const APP_ID = 'bot';
const CLIENT_VERSION = '196608';
const CHANNEL_VERSION = '3.0.0-minefolio';
const BOT_AGENT = 'Minefolio/0.1.0';

class IlinkSessionExpiredError extends Error {
  constructor(message = 'iLink session expired (-14)') {
    super(message);
    this.name = 'IlinkSessionExpiredError';
    this.code = -14;
  }
}

class IlinkContextInvalidError extends Error {
  constructor(message = 'iLink context_token invalid or expired (-2)') {
    super(message);
    this.name = 'IlinkContextInvalidError';
    this.code = -2;
  }
}

class IlinkTimeoutError extends Error {
  constructor(message = 'iLink request timed out') {
    super(message);
    this.name = 'IlinkTimeoutError';
  }
}

function randomWechatUin() {
  const num = crypto.randomBytes(4).readUInt32BE(0);
  return Buffer.from(String(num), 'utf8').toString('base64');
}

function buildHeaders({ token, commonOnly = false, bodyBytes } = {}) {
  const headers = {
    'Content-Type': 'application/json',
    'X-WECHAT-UIN': randomWechatUin(),
    'iLink-App-Id': APP_ID,
    'iLink-App-ClientVersion': CLIENT_VERSION,
    'User-Agent': BOT_AGENT,
  };
  if (!commonOnly && token) {
    headers.AuthorizationType = 'ilink_bot_token';
    headers.Authorization = `Bearer ${token}`;
  }
  if (bodyBytes !== undefined && bodyBytes !== null) {
    headers['Content-Length'] = String(bodyBytes);
  }
  return headers;
}

function baseInfo() {
  return {
    channel_version: CHANNEL_VERSION,
  };
}

function isSessionExpiredPayload(data) {
  return Boolean(data && (data.ret === -14 || data.errcode === -14));
}

function classifyPayloadError(data) {
  if (!data || typeof data !== 'object') return null;
  const msg = typeof data.errmsg === 'string' ? data.errmsg : '';
  if (isSessionExpiredPayload(data)) {
    return new IlinkSessionExpiredError(msg || 'iLink session expired');
  }
  const code =
    Number.isFinite(data.errcode) && data.errcode !== 0
      ? data.errcode
      : Number.isFinite(data.ret) && data.ret !== 0
        ? data.ret
        : 0;
  if (code === 0) return null;
  if (code === -2 || /context[_ ]?token.*(invalid|expired)/i.test(msg)) {
    return new IlinkContextInvalidError(msg || `iLink context invalid (${code})`);
  }
  const err = new Error(`iLink error ${code}: ${msg || 'request failed'}`);
  err.code = code;
  return err;
}

function isAllowedIlinkMediaHost(hostname, allowedSuffixes = DEFAULT_MEDIA_HOST_SUFFIXES) {
  const host = String(hostname || '').toLowerCase().replace(/\.+$/, '');
  if (!host || host.startsWith('.') || host.includes('..')) {
    return false;
  }
  const suffixes = Array.isArray(allowedSuffixes) && allowedSuffixes.length > 0
    ? allowedSuffixes
    : DEFAULT_MEDIA_HOST_SUFFIXES;
  return suffixes.some((rawSuffix) => {
    const suffix = String(rawSuffix || '').trim().toLowerCase().replace(/^\.+|\.+$/g, '');
    return Boolean(suffix) && (host === suffix || host.endsWith(`.${suffix}`));
  });
}

function isAllowedIlinkMediaUrl(rawUrl, allowedSuffixes = DEFAULT_MEDIA_HOST_SUFFIXES) {
  let u;
  try {
    u = new URL(String(rawUrl || ''));
  } catch {
    return false;
  }
  if (u.protocol !== 'https:' || u.username || u.password) {
    return false;
  }
  return isAllowedIlinkMediaHost(u.hostname, allowedSuffixes);
}

function assertAllowedIlinkMediaUrl(rawUrl, allowedSuffixes = DEFAULT_MEDIA_HOST_SUFFIXES) {
  if (!isAllowedIlinkMediaUrl(rawUrl, allowedSuffixes)) {
    throw new Error('图片链接域名不在 iLink 官方白名单内');
  }
}

function isTimeoutErr(err) {
  if (!err) return false;
  if (err.name === 'TimeoutError' || err.name === 'AbortError') return true;
  if (err.code === 'ABORT_ERR' || err.code === 'ETIMEDOUT') return true;
  return false;
}

function createIlinkClient({
  fetchImpl,
  lookupImpl,
  allowedMediaHosts = DEFAULT_MEDIA_HOST_SUFFIXES,
  baseUrl = BASE_URL,
  timeoutMs = Number(process.env.ILINK_HTTP_TIMEOUT_MS || 45000),
} = {}) {
  const defaultBase = String(baseUrl).replace(/\/+$/, '');
  const jsonFetch = fetchImpl || fetch;

  async function requestJson(url, { method = 'GET', headers, body, reqTimeoutMs, signal } = {}) {
    if (signal && signal.aborted) {
      const err = new Error('The operation was aborted');
      err.name = 'AbortError';
      throw err;
    }
    const signals = [AbortSignal.timeout(reqTimeoutMs || timeoutMs)];
    if (signal) signals.push(signal);
    const combinedSignal =
      typeof AbortSignal.any === 'function' ? AbortSignal.any(signals) : signals[0];
    let res;
    let text;
    try {
      res = await jsonFetch(url, {
        method,
        headers,
        body,
        redirect: 'manual',
        signal: combinedSignal,
      });
      if (res && res.status >= 300 && res.status < 400) {
        if (res.body && typeof res.body.cancel === 'function') {
          await res.body.cancel().catch(() => {});
        }
        throw new Error(`iLink unexpected redirect (${res.status})`);
      }
      text = await res.text();
    } catch (err) {
      if (res && res.body && typeof res.body.cancel === 'function') {
        await res.body.cancel().catch(() => {});
      }
      if (isTimeoutErr(err) && !(signal && signal.aborted)) {
        throw new IlinkTimeoutError(err.message);
      }
      throw err;
    }
    let data = null;
    if (text) {
      try {
        data = JSON.parse(text);
      } catch {
        throw new Error(`iLink non-JSON response (${res.status})`);
      }
    }
    const classified = classifyPayloadError(data);
    if (classified) {
      throw classified;
    }
    if (!res.ok) {
      const msg = data && typeof data.errmsg === 'string' && data.errmsg ? data.errmsg : 'request failed';
      throw new Error(`iLink HTTP ${res.status}: ${msg}`);
    }
    return data || {};
  }

  async function getBotQrcode({ baseUrl: overrideBase, timeoutMs: reqTimeoutMs, signal } = {}) {
    const root = String(overrideBase || defaultBase).replace(/\/+$/, '');
    const headers = buildHeaders({ commonOnly: true });
    return requestJson(`${root}/ilink/bot/get_bot_qrcode?bot_type=3`, {
      method: 'GET',
      headers,
      reqTimeoutMs: reqTimeoutMs || 15000,
      signal,
    });
  }

  async function getQrcodeStatus({
    qrcode,
    verifyCode,
    baseUrl: overrideBase,
    timeoutMs: reqTimeoutMs = 40000,
    signal,
  } = {}) {
    const root = String(overrideBase || defaultBase).replace(/\/+$/, '');
    const params = new URLSearchParams({ qrcode: String(qrcode || '') });
    if (verifyCode) {
      params.set('verify_code', String(verifyCode));
    }
    const headers = buildHeaders({ commonOnly: true });
    return requestJson(`${root}/ilink/bot/get_qrcode_status?${params.toString()}`, {
      method: 'GET',
      headers,
      reqTimeoutMs,
      signal,
    });
  }

  async function getUpdates({ account, cursor = '', timeoutMs: reqTimeoutMs, signal } = {}) {
    const root = String((account && account.baseurl) || defaultBase).replace(/\/+$/, '');
    const payload = JSON.stringify({
      get_updates_buf: cursor || '',
      base_info: baseInfo(),
    });
    const headers = buildHeaders({
      token: account && account.bot_token,
      bodyBytes: Buffer.byteLength(payload, 'utf8'),
    });
    return requestJson(`${root}/ilink/bot/getupdates`, {
      method: 'POST',
      headers,
      body: payload,
      reqTimeoutMs: reqTimeoutMs || timeoutMs,
      signal,
    });
  }

  async function sendText({
    account,
    toUserId,
    contextToken = '',
    text,
    clientId,
    timeoutMs: reqTimeoutMs,
    signal,
  } = {}) {
    const root = String((account && account.baseurl) || defaultBase).replace(/\/+$/, '');
    const payload = JSON.stringify({
      msg: {
        from_user_id: '',
        to_user_id: String(toUserId || ''),
        client_id: clientId || crypto.randomUUID(),
        message_type: 2,
        message_state: 2,
        context_token: String(contextToken || ''),
        item_list: [
          {
            type: 1,
            text_item: {
              text: String(text || ''),
            },
          },
        ],
      },
      base_info: baseInfo(),
    });
    const headers = buildHeaders({
      token: account && account.bot_token,
      bodyBytes: Buffer.byteLength(payload, 'utf8'),
    });
    return requestJson(`${root}/ilink/bot/sendmessage`, {
      method: 'POST',
      headers,
      body: payload,
      reqTimeoutMs: reqTimeoutMs || 15000,
      signal,
    });
  }

  function decodeAesKey(rawKey) {
    if (!rawKey || typeof rawKey !== 'string') return null;
    const s = rawKey.trim();
    if (/^[0-9a-f]{32}$/i.test(s)) return Buffer.from(s, 'hex');
    const b = Buffer.from(s, 'base64');
    return b.length === 16 ? b : null;
  }

  async function downloadImage({
    account: _account,
    imageItem,
    timeoutMs: reqTimeoutMs = 15000,
    maxBytes = MAX_IMAGE_BYTES,
    signal,
  } = {}) {
    const media = (imageItem && imageItem.media) || {};
    const url = (imageItem && imageItem.url) || media.url || '';
    if (!url || !/^https?:\/\//i.test(url)) {
      throw new Error('图片链接不可用');
    }
    assertAllowedIlinkMediaUrl(url, allowedMediaHosts);
    let buf;
    try {
      buf = await downloadImageBuffer(url, {
        fetchImpl,
        lookupImpl,
        timeoutMs: reqTimeoutMs,
        maxBytes,
        headers: {},
        signal,
        validateUrl: (hopUrl) => assertAllowedIlinkMediaUrl(hopUrl, allowedMediaHosts),
      });
    } catch (err) {
      if (isTimeoutErr(err) && !(signal && signal.aborted)) {
        throw new IlinkTimeoutError(err.message);
      }
      throw err;
    }
    if (!detectImageMime(buf)) {
      const aesKey = decodeAesKey((imageItem && imageItem.aeskey) || media.aes_key || '');
      if (aesKey) {
        const dec = crypto.createDecipheriv('aes-128-ecb', aesKey, null);
        buf = Buffer.concat([dec.update(buf), dec.final()]);
      }
    }
    const mime = detectImageMime(buf);
    if (!mime) {
      throw new Error('不支持或无法解密的图片格式');
    }
    return `data:${mime};base64,${buf.toString('base64')}`;
  }

  return {
    getBotQrcode,
    getQrcodeStatus,
    getUpdates,
    sendText,
    downloadImage,
  };
}

module.exports = {
  BASE_URL,
  DEFAULT_MEDIA_HOST_SUFFIXES,
  APP_ID,
  CLIENT_VERSION,
  CHANNEL_VERSION,
  BOT_AGENT,
  IlinkSessionExpiredError,
  IlinkContextInvalidError,
  IlinkTimeoutError,
  buildHeaders,
  baseInfo,
  isAllowedIlinkMediaHost,
  isAllowedIlinkMediaUrl,
  assertAllowedIlinkMediaUrl,
  isSessionExpiredPayload,
  classifyPayloadError,
  createIlinkClient,
};
