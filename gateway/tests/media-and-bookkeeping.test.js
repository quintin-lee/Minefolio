'use strict';

const { test, describe, before, after } = require('node:test');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const http = require('node:http');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');

const {
  MAX_IMAGE_BYTES,
  detectImageMime,
  isBlockedIp,
  isBlockedUrl,
  downloadImageBuffer,
  downloadImageAsDataUri,
  extractOneBotMessage,
  parseImControlCommand,
  formatPendingListReply,
} = require('../lib/media');
const { handleImMessage, TOKEN_CACHE } = require('../index');
const { createOneBotAdapter } = require('../adapters/onebot');
const { createMockTransport } = require('../adapters/mock-events');
const { createGatewayApi } = require('../ilink/api');
const { createIlinkClient } = require('../ilink/client');
const { createStateStore } = require('../ilink/state');
const {
  runMonitor,
  parseCancelCommand,
  isPendingCommand,
  extractMessageContent,
} = require('../ilink/monitor');

const JPEG_BYTES = Buffer.from([0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01]);
const PNG_BYTES = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d]);
const WEBP_BYTES = Buffer.from([0x52, 0x49, 0x46, 0x46, 0x24, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50]);

const PUBLIC_LOOKUP = async () => [{ address: '93.184.216.34', family: 4 }];

function makeStreamBody(buf) {
  return new ReadableStream({
    start(controller) {
      controller.enqueue(buf);
      controller.close();
    },
  });
}

describe('gateway/lib/media', () => {
  test('detectImageMime detects jpeg, png, webp and rejects unknown/short buffers', () => {
    assert.equal(detectImageMime(JPEG_BYTES), 'image/jpeg');
    assert.equal(detectImageMime(PNG_BYTES), 'image/png');
    assert.equal(detectImageMime(WEBP_BYTES), 'image/webp');
    assert.equal(detectImageMime(Buffer.from('GIF89a123456')), '');
    assert.equal(detectImageMime(Buffer.from([0xff, 0xd8])), '');
    assert.equal(detectImageMime(null), '');
  });

  test('isBlockedIp and isBlockedUrl block SSRF targets while honoring allowPrivate', () => {
    assert.equal(isBlockedIp('8.8.8.8'), false);
    assert.equal(isBlockedIp('2001:4860:4860::8888'), false);
    assert.equal(isBlockedIp(''), true);
    for (const priv of [
      '127.0.0.1',
      '10.0.0.5',
      '172.16.0.1',
      '172.31.255.254',
      '192.168.1.10',
      '100.64.0.1',
      '::1',
      '::',
      'fc00::1',
      'fd12::1',
      '::ffff:127.0.0.1',
    ]) {
      assert.equal(isBlockedIp(priv), true, `expected ${priv} blocked`);
      assert.equal(isBlockedIp(priv, { allowPrivate: true }), false, `expected ${priv} allowed when allowPrivate`);
    }
    for (const alwaysBlocked of ['169.254.169.254', '0.0.0.0', 'fe80::1', '::ffff:169.254.169.254']) {
      assert.equal(isBlockedIp(alwaysBlocked, { allowPrivate: true }), true);
    }

    assert.equal(isBlockedUrl('https://cdn.example.com/a.jpg'), false);
    assert.equal(isBlockedUrl('not-a-url'), true);
    assert.equal(isBlockedUrl('file:///etc/passwd'), true);
    assert.equal(isBlockedUrl('http://metadata.google.internal/computeMetadata/v1/'), true);
    assert.equal(isBlockedUrl('http://127.0.0.1:8080/a.png'), true);
    assert.equal(isBlockedUrl('http://localhost/a.png'), true);
    assert.equal(isBlockedUrl('http://localhost/a.png', { allowPrivate: true }), false);
  });

  test('downloadImageAsDataUri supports stream bodies and enforces limits/mime', async () => {
    const okUri = await downloadImageAsDataUri('https://img.example.com/1.jpg', {
      lookupImpl: PUBLIC_LOOKUP,
      fetchImpl: async () => ({
        ok: true,
        status: 200,
        headers: new Headers({ 'content-length': String(JPEG_BYTES.length) }),
        body: makeStreamBody(JPEG_BYTES),
      }),
    });
    assert.ok(okUri.startsWith('data:image/jpeg;base64,'));

    // Streaming body path
    const streamUri = await downloadImageAsDataUri('https://img.example.com/2.png', {
      lookupImpl: PUBLIC_LOOKUP,
      fetchImpl: async () => ({
        ok: true,
        status: 200,
        headers: new Headers(),
        body: {
          getReader() {
            let sent = false;
            return {
              async read() {
                if (sent) return { done: true, value: undefined };
                sent = true;
                return { done: false, value: PNG_BYTES };
              },
              async cancel() {},
            };
          },
        },
      }),
    });
    assert.ok(streamUri.startsWith('data:image/png;base64,'));

    await assert.rejects(
      () =>
        downloadImageAsDataUri('http://127.0.0.1/a.jpg', {
          lookupImpl: PUBLIC_LOOKUP,
          fetchImpl: async () => ({ ok: true, body: makeStreamBody(JPEG_BYTES) }),
        }),
      /不受允许/
    );
    await assert.rejects(
      () =>
        downloadImageAsDataUri('https://img.example.com/err.jpg', {
          lookupImpl: PUBLIC_LOOKUP,
          fetchImpl: async () => ({ ok: false, status: 403 }),
        }),
      /403/
    );
    await assert.rejects(
      () =>
        downloadImageBuffer('https://img.example.com/big.jpg', {
          maxBytes: 10,
          lookupImpl: PUBLIC_LOOKUP,
          fetchImpl: async () => ({
            ok: true,
            status: 200,
            headers: new Headers({ 'content-length': '20' }),
          }),
        }),
      /4MB/
    );
    await assert.rejects(
      () =>
        downloadImageBuffer('https://img.example.com/stream-big.jpg', {
          maxBytes: 8,
          lookupImpl: PUBLIC_LOOKUP,
          fetchImpl: async () => ({
            ok: true,
            status: 200,
            headers: new Headers(),
            body: {
              getReader() {
                let cancelled = false;
                return {
                  async read() {
                    if (cancelled) return { done: true };
                    return { done: false, value: JPEG_BYTES };
                  },
                  async cancel() {
                    cancelled = true;
                  },
                };
              },
            },
          }),
        }),
      /4MB/
    );
    await assert.rejects(
      () =>
        downloadImageAsDataUri('https://img.example.com/bad-mime.bin', {
          lookupImpl: PUBLIC_LOOKUP,
          fetchImpl: async () => ({
            ok: true,
            status: 200,
            headers: new Headers(),
            body: makeStreamBody(Buffer.from('not-an-image-0000')),
          }),
        }),
      /不支持的图片格式/
    );
    assert.equal(MAX_IMAGE_BYTES, 4 * 1024 * 1024);
  });

  test('extractOneBotMessage handles array segments and CQ string unescaping', () => {
    assert.deepEqual(extractOneBotMessage(null), { text: '', imageUrl: '' });
    assert.deepEqual(
      extractOneBotMessage({
        message: [
          { type: 'text', data: { text: ' 星巴克 ' } },
          { type: 'image', data: { url: 'https://gchat.qpic.cn/a.jpg?x=1&y=2' } },
        ],
      }),
      { text: '星巴克', imageUrl: 'https://gchat.qpic.cn/a.jpg?x=1&y=2' }
    );
    assert.deepEqual(
      extractOneBotMessage({
        raw_message:
          '[CQ:image,file=foo.jpg,url=https://gchat.qpic.cn/b.png?a=1&amp;b=2] 午饭小票 [CQ:face,id=1]',
      }),
      { text: '午饭小票', imageUrl: 'https://gchat.qpic.cn/b.png?a=1&b=2' }
    );
  });

  test('parseImControlCommand and formatPendingListReply cover confirm/cancel/pending/types', () => {
    assert.deepEqual(parseImControlCommand('确认 abcd1234'), { type: 'confirm', code: 'ABCD1234' });
    assert.deepEqual(parseImControlCommand('/confirm ZXCV9876'), { type: 'confirm', code: 'ZXCV9876' });
    assert.deepEqual(parseImControlCommand('取消 qwer5678'), { type: 'cancel', code: 'QWER5678' });
    assert.deepEqual(parseImControlCommand('/cancel 1234abcd'), { type: 'cancel', code: '1234ABCD' });
    assert.deepEqual(parseImControlCommand('待确认'), { type: 'pending' });
    assert.deepEqual(parseImControlCommand('/pending'), { type: 'pending' });
    assert.equal(parseImControlCommand('记账 35 元'), null);

    assert.match(formatPendingListReply([]), /没有待确认/);
    const now = 1_700_000_000;
    const text = formatPendingListReply(
      [
        { code: 'AAA11111', action_type: 'daily_expense', source: 'receipt_ocr', summary: { amount: '68.50', type: 'expense' }, expires_at: now + 300 },
        { code: 'BBB22222', action_type: 'daily_expense', source: 'chat', summary: { amount: '1200', type: 'income' }, expires_at: now + 120 },
        { code: 'CCC33333', action_type: 'transfer', source: 'chat', args: { amount: '500' }, expires_at: now + 60 },
        { code: 'DDD44444', action_type: 'transaction', source: 'chat', summary: { amount: '2000' }, expires_at: now + 60 },
      ],
      now
    );
    assert.match(text, /\[AAA11111\] 小票支出 ¥68.50/);
    assert.match(text, /\[BBB22222\] 对话收入 ¥1200/);
    assert.match(text, /\[CCC33333\] 对话转账 ¥500/);
    assert.match(text, /\[DDD44444\] 对话交易 ¥2000/);
  });
});

describe('gateway/index.js X-Gateway-Token and legacy command paths', () => {
  let srv;
  let apiBase;
  const requests = [];

  before(async () => {
    srv = http.createServer((req, res) => {
      let body = '';
      req.on('data', (c) => (body += c));
      req.on('end', () => {
        const parsed = body ? JSON.parse(body) : {};
        const u = new URL(req.url, 'http://127.0.0.1');
        const pathname = u.pathname;
        requests.push({ method: req.method, url: pathname, headers: req.headers, body: parsed });
        res.setHeader('Content-Type', 'application/json');
        if (pathname === '/api/gateway/im/bindings/qq/bind') {
          res.end(JSON.stringify({ code: 0, data: { message: '网关绑定成功' } }));
          return;
        }
        if (pathname === '/api/gateway/im/bindings/qq/confirm') {
          res.end(JSON.stringify({ code: 0, data: { reply: `已确认:${parsed.code}` } }));
          return;
        }
        if (pathname === '/api/gateway/im/bindings/qq/cancel') {
          res.end(JSON.stringify({ code: 0, data: { message: '已取消' } }));
          return;
        }
        if (pathname === '/api/gateway/im/bindings/qq/pending') {
          res.end(
            JSON.stringify({
              code: 0,
              data: {
                list: [
                  {
                    code: 'OCR12345',
                    action_type: 'daily_expense',
                    source: 'receipt_ocr',
                    summary: { amount: '35.00', type: 'expense' },
                    expires_at: Math.floor(Date.now() / 1000) + 300,
                  },
                ],
              },
            })
          );
          return;
        }
        if (pathname === '/api/gateway/im/bindings/qq/chat') {
          res.end(JSON.stringify({ code: 0, data: { task_id: 501 } }));
          return;
        }
        if (pathname === '/api/gateway/im/bindings/tasks/501') {
          res.end(
            JSON.stringify({
              code: 0,
              data: { status: 'completed', result: { reply: 'GW_TASK_REPLY' } },
            })
          );
          return;
        }
        if (pathname === '/api/im/qq/confirm') {
          res.end(JSON.stringify({ code: 0, data: { reply: `LEGACY_CFM:${parsed.code}` } }));
          return;
        }
        if (pathname === '/api/im/qq/cancel') {
          res.end(JSON.stringify({ code: 0, data: { cancelled: true } }));
          return;
        }
        if (pathname === '/api/im/qq/pending') {
          res.end(JSON.stringify({ code: 0, data: { list: [] } }));
          return;
        }
        if (pathname === '/api/im/qq/chat') {
          res.end(
            JSON.stringify({
              code: 0,
              data: { reply: parsed.image_data_uri ? 'LEGACY_OCR_OK' : 'LEGACY_CHAT_OK' },
            })
          );
          return;
        }
        res.statusCode = 404;
        res.end('{}');
      });
    });
    await new Promise((r) => srv.listen(0, '127.0.0.1', r));
    apiBase = `http://127.0.0.1:${srv.address().port}`;
  });

  after(() => srv && srv.close());

  test('routes bind/confirm/cancel/pending/image-chat via X-Gateway-Token without per-user JWT', async () => {
    const prevApi = process.env.MINEFOLIO_API;
    const prevGw = process.env.MINEFOLIO_GATEWAY_TOKEN;
    process.env.MINEFOLIO_API = apiBase;
    process.env.MINEFOLIO_GATEWAY_TOKEN = 'gw-secret-tok';
    try {
      const bindReply = await handleImMessage('qq', 'u_gw', '/bind tok_123', '');
      assert.match(bindReply, /网关绑定成功/);

      const cfmReply = await handleImMessage('qq', 'u_gw', '确认 abcd1234', '');
      assert.equal(cfmReply, '已确认:ABCD1234');

      const cxlReply = await handleImMessage('qq', 'u_gw', '取消 abcd1234', '');
      assert.match(cxlReply, /已取消.*ABCD1234/);

      const pendReply = await handleImMessage('qq', 'u_gw', '待确认', '');
      assert.match(pendReply, /OCR12345/);

      const dataUri = `data:image/jpeg;base64,${JPEG_BYTES.toString('base64')}`;
      const ocrReply = await handleImMessage('qq', 'u_gw', '[图片]', '', { imageDataUri: dataUri });
      assert.equal(ocrReply, 'GW_TASK_REPLY');

      const chatReq = requests.find((r) => r.url === '/api/gateway/im/bindings/qq/chat');
      assert.ok(chatReq);
      assert.equal(chatReq.headers['x-gateway-token'], 'gw-secret-tok');
      assert.equal(chatReq.headers.authorization, undefined);
      assert.equal(chatReq.body.image_data_uri, dataUri);
    } finally {
      if (prevApi === undefined) delete process.env.MINEFOLIO_API;
      else process.env.MINEFOLIO_API = prevApi;
      if (prevGw === undefined) delete process.env.MINEFOLIO_GATEWAY_TOKEN;
      else process.env.MINEFOLIO_GATEWAY_TOKEN = prevGw;
    }
  });

  test('routes legacy confirm/cancel/pending/image-chat and OneBot adapter image events', async () => {
    const prevApi = process.env.MINEFOLIO_API;
    const prevGw = process.env.MINEFOLIO_GATEWAY_TOKEN;
    process.env.MINEFOLIO_API = apiBase;
    delete process.env.MINEFOLIO_GATEWAY_TOKEN;
    TOKEN_CACHE.clear();
    try {
      assert.equal(await handleImMessage('qq', 'u_leg', '确认 QWER1234', 'BIND_TOK'), 'LEGACY_CFM:QWER1234');
      assert.match(await handleImMessage('qq', 'u_leg', '取消 QWER1234', 'BIND_TOK'), /已取消/);
      assert.match(await handleImMessage('qq', 'u_leg', '待确认', 'BIND_TOK'), /没有待确认/);

      const transport = createMockTransport();
      const adapter = createOneBotAdapter({
        getBindToken: async () => 'BIND_TOK',
        transport,
        lookupImpl: PUBLIC_LOOKUP,
        fetchImpl: async () => ({
          ok: true,
          status: 200,
          headers: new Headers(),
          body: makeStreamBody(JPEG_BYTES),
        }),
      });
      await adapter.onEvent({
        post_type: 'message',
        message_type: 'private',
        user_id: 22334,
        raw_message: '[CQ:image,url=https://gchat.qpic.cn/test.jpg] 午饭',
      });
      assert.equal(transport.sent.length, 1);
      assert.equal(transport.sent[0].text, 'LEGACY_OCR_OK');

      // Invalid image returns friendly error message without throwing
      const badAdapter = createOneBotAdapter({
        getBindToken: async () => 'BIND_TOK',
        transport,
        lookupImpl: PUBLIC_LOOKUP,
        fetchImpl: async () => ({ ok: false, status: 404 }),
      });
      await badAdapter.onEvent({
        post_type: 'message',
        message_type: 'private',
        user_id: 22334,
        message: [{ type: 'image', data: { url: 'https://gchat.qpic.cn/missing.jpg' } }],
      });
      assert.equal(transport.sent.length, 2);
      assert.match(transport.sent[1].text, /图片处理失败/);
    } finally {
      if (prevApi === undefined) delete process.env.MINEFOLIO_API;
      else process.env.MINEFOLIO_API = prevApi;
      if (prevGw === undefined) delete process.env.MINEFOLIO_GATEWAY_TOKEN;
      else process.env.MINEFOLIO_GATEWAY_TOKEN = prevGw;
    }
  });
});

describe('gateway/ilink image decrypt, api & monitor bookkeeping flow', () => {
  test('ilink api forwards image_data_uri, cancel, pending and client decrypts AES-128-ECB images', async () => {
    const calls = [];
    const key = Buffer.from('0123456789abcdef');
    const cipher = crypto.createCipheriv('aes-128-ecb', key, null);
    const encPng = Buffer.concat([cipher.update(PNG_BYTES), cipher.final()]);

    const fetchMock = async (url, init) => {
      calls.push({ url: String(url), init });
      if (String(url).includes('download.weixin.qq.com')) {
        return {
          ok: true,
          status: 200,
          headers: new Headers(),
          body: makeStreamBody(encPng),
        };
      }
      return {
        ok: true,
        status: 200,
        json: async () => ({ code: 0, data: { ok: true } }),
        text: async () => JSON.stringify({ code: 0, data: { ok: true } }),
      };
    };

    const api = createGatewayApi({ apiBase: 'http://127.0.0.1:8080', gatewayToken: 'gw_tok', fetchImpl: fetchMock });
    await api.chat(7, 'wx_u', '[图片小票]', { imageDataUri: 'data:image/png;base64,iVBORw==' });
    await api.cancel(7, 'wx_u', 'ABC12345');
    await api.pending(7, 'wx_u');

    const chatBody = JSON.parse(calls[0].init.body);
    assert.equal(chatBody.image_data_uri, 'data:image/png;base64,iVBORw==');
    assert.ok(calls[1].url.endsWith('/api/gateway/im/instances/7/cancel'));
    assert.ok(calls[2].url.includes('/api/gateway/im/instances/7/pending'));

    const client = createIlinkClient({
      baseUrl: 'https://ilinkai.weixin.qq.com',
      token: 'bot_tok',
      fetchImpl: fetchMock,
      lookupImpl: PUBLIC_LOOKUP,
    });
    const uri = await client.downloadImage({
      account: { bot_token: 'bot_tok' },
      imageItem: {
        url: 'https://download.weixin.qq.com/media/1',
        aeskey: key.toString('hex'),
      },
    });
    assert.equal(uri, `data:image/png;base64,${PNG_BYTES.toString('base64')}`);
    const dlCall = calls.find((c) => c.url === 'https://download.weixin.qq.com/media/1');
    assert.ok(dlCall);
    assert.equal(dlCall.init.headers.Authorization, undefined);

    // Also cover unencrypted WebP on official qpic CDN + base64 aes_key fallback
    const rawFetch = async () => ({
      ok: true,
      status: 200,
      headers: new Headers(),
      body: makeStreamBody(WEBP_BYTES),
    });
    const rawClient = createIlinkClient({ fetchImpl: rawFetch, lookupImpl: PUBLIC_LOOKUP });
    const webpUri = await rawClient.downloadImage({
      imageItem: { media: { url: 'https://mmbiz.qpic.cn/w.webp', aes_key: key.toString('base64') } },
    });
    assert.equal(webpUri, `data:image/webp;base64,${WEBP_BYTES.toString('base64')}`);
  });

  test('ilink monitor handles cancel, pending, and image OCR messages', async () => {
    assert.equal(parseCancelCommand('取消 abcd1234'), 'ABCD1234');
    assert.equal(parseCancelCommand('/cancel zzz99999'), 'ZZZ99999');
    assert.equal(parseCancelCommand('hello'), null);
    assert.equal(isPendingCommand('待确认'), true);
    assert.equal(isPendingCommand('/pending'), true);
    assert.equal(isPendingCommand('other'), false);

    const imgContent = extractMessageContent({
      item_list: [
        { type: 2, image_item: { media: { encrypt_query_param: 'ep_1' }, aeskey: '00'.repeat(16) } },
        { type: 1, text_item: { text: '咖啡' } },
      ],
    });
    assert.equal(imgContent.text, '咖啡');
    assert.ok(imgContent.imageItem);

    const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'mf-ilink-m2-'));
    try {
      const state = createStateStore({ rootDir: tmpRoot, instanceId: 9 });
      const ac = new AbortController();
      const sent = [];
      const chats = [];
      let batch = 0;

      const client = {
        getUpdates: async () => {
          batch += 1;
          if (batch === 1) {
            return {
              get_updates_buf: 'cur_2',
              msgs: [
                {
                  message_id: 'm_cxl',
                  message_type: 1,
                  from_user_id: 'wx_owner',
                  context_token: 'c1',
                  item_list: [{ type: 1, text_item: { text: '取消 ABC12345' } }],
                },
                {
                  message_id: 'm_pend',
                  message_type: 1,
                  from_user_id: 'wx_owner',
                  context_token: 'c2',
                  item_list: [{ type: 1, text_item: { text: '待确认' } }],
                },
                {
                  message_id: 'm_img_ok',
                  message_type: 1,
                  from_user_id: 'wx_owner',
                  context_token: 'c3',
                  item_list: [
                    { type: 2, image_item: { media: { encrypt_query_param: 'good' } } },
                    { type: 1, text_item: { text: '午餐' } },
                  ],
                },
                {
                  message_id: 'm_img_fail',
                  message_type: 1,
                  from_user_id: 'wx_owner',
                  context_token: 'c4',
                  item_list: [{ type: 2, image_item: { media: { encrypt_query_param: 'bad' } } }],
                },
              ],
            };
          }
          await new Promise((r) => setTimeout(r, 80));
          ac.abort();
          return { msgs: [] };
        },
        downloadImage: async ({ imageItem }) => {
          if (imageItem && imageItem.media && imageItem.media.encrypt_query_param === 'bad') {
            throw new Error('CDN timeout');
          }
          return `data:image/jpeg;base64,${JPEG_BYTES.toString('base64')}`;
        },
        sendText: async (args) => sent.push(args),
      };

      const api = {
        cancel: async () => ({ ok: true }),
        pending: async () => ({
          list: [
            {
              code: 'PEND1111',
              action_type: 'daily_expense',
              source: 'receipt_ocr',
              summary: { amount: '12.00', type: 'expense' },
              expires_at: Math.floor(Date.now() / 1000) + 120,
            },
          ],
        }),
        chat: async (_id, _u, text, opts = {}) => {
          chats.push({ text, imageDataUri: opts.imageDataUri || '' });
          return { task_id: 1 };
        },
        pollTask: async () => ({ reply: '小票已识别' }),
        updateStatus: async () => {},
      };

      await runMonitor({
        instanceId: 9,
        account: { ilink_user_id: 'wx_owner' },
        state,
        client,
        api,
        signal: ac.signal,
        log: { info: () => {}, warn: () => {}, error: () => {} },
      });

      assert.equal(chats.length, 1);
      assert.equal(chats[0].text, '午餐');
      assert.ok(chats[0].imageDataUri.startsWith('data:image/jpeg;base64,'));
      assert.ok(sent.some((s) => s.text.includes('已取消待确认草案 ABC12345')));
      assert.ok(sent.some((s) => s.text.includes('PEND1111')));
      assert.ok(sent.some((s) => s.text.includes('小票已识别')));
      assert.ok(sent.some((s) => s.text.includes('CDN timeout')));
    } finally {
      fs.rmSync(tmpRoot, { recursive: true, force: true });
    }
  });
});
