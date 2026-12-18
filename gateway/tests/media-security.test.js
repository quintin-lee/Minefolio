'use strict';

const { test, describe } = require('node:test');
const assert = require('node:assert/strict');
const http = require('node:http');
const { Readable } = require('node:stream');

const {
  isBlockedIp,
  isBlockedUrl,
  assertSafeMediaUrl,
  readResponseBytesWithLimit,
  downloadImageBuffer,
} = require('../lib/media');
const {
  IlinkTimeoutError,
  isAllowedIlinkMediaUrl,
  createIlinkClient,
} = require('../ilink/client');
const { createOneBotAdapter } = require('../adapters/onebot');
const { createMockTransport } = require('../adapters/mock-events');

const JPEG_BYTES = Buffer.from([0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01]);
const PUBLIC_LOOKUP = async () => [{ address: '93.184.216.34', family: 4 }];

function streamFromChunks(chunks) {
  return new ReadableStream({
    start(controller) {
      for (const c of chunks) controller.enqueue(c);
      controller.close();
    },
  });
}

describe('gateway SSRF, redirect, stream limits, and credential isolation', () => {
  test('assertSafeMediaUrl blocks DNS resolving to 127.x, 169.254.x, 10.x, ::ffff:127.0.0.1 and userinfo', async () => {
    for (const ip of [
      '127.0.0.1',
      '127.1.2.3',
      '169.254.169.254',
      '10.0.0.8',
      '172.16.0.1',
      '192.168.1.5',
      '100.64.0.1',
      '0.0.0.0',
      '::ffff:127.0.0.1',
      '::ffff:7f00:1',
      '::ffff:169.254.169.254',
      '::ffff:10.0.0.1',
      '::1',
      'fc00::1',
      'fe80::1',
    ]) {
      await assert.rejects(
        () =>
          assertSafeMediaUrl('https://img.example.com/a.jpg', {
            lookupImpl: async () => [{ address: ip, family: ip.includes(':') ? 6 : 4 }],
          }),
        /不受允许/
      );
    }

    // Literal IPv6-mapped IPv4, non-HTTP protocols (file/gopher/ftp/data), and metadata hosts
    for (const badUrl of [
      'http://[::ffff:127.0.0.1]/a.jpg',
      'http://[::ffff:7f00:1]/a.jpg',
      'http://[::ffff:169.254.169.254]/latest/meta-data/',
      'http://[::ffff:10.0.0.1]/a.jpg',
      'file:///etc/passwd',
      'gopher://127.0.0.1:6379/_INFO',
      'ftp://files.example.com/img.png',
      'data:image/png;base64,iVBORw0KGgo=',
      'http://metadata.google.internal/computeMetadata/v1/',
    ]) {
      assert.equal(isBlockedUrl(badUrl), true, `expected blocked URL: ${badUrl}`);
      await assert.rejects(
        () => assertSafeMediaUrl(badUrl, { lookupImpl: PUBLIC_LOOKUP }),
        /不受允许/
      );
    }

    // Mixed public + private DNS answer must be rejected
    await assert.rejects(
      () =>
        assertSafeMediaUrl('https://dual.example.com/a.jpg', {
          lookupImpl: async () => [
            { address: '93.184.216.34', family: 4 },
            { address: '::ffff:127.0.0.1', family: 6 },
          ],
        }),
      /不受允许/
    );

    // URL userinfo rejected (both username:password and username-only)
    for (const authUrl of [
      'https://user:pass@img.example.com/a.jpg',
      'https://token@img.example.com/a.jpg',
    ]) {
      assert.equal(isBlockedUrl(authUrl), true);
      await assert.rejects(
        () => assertSafeMediaUrl(authUrl, { lookupImpl: PUBLIC_LOOKUP }),
        /认证信息/
      );
    }

    // allowPrivate permits private RFC1918/loopback but STILL blocks 169.254 / fe80 / metadata / file / gopher
    const okPrivate = await assertSafeMediaUrl('http://internal.local/a.jpg', {
      allowPrivate: true,
      lookupImpl: async () => [{ address: '10.0.0.2', family: 4 }],
    });
    assert.equal(okPrivate.addresses[0].address, '10.0.0.2');
    await assert.rejects(
      () =>
        assertSafeMediaUrl('http://internal.local/meta', {
          allowPrivate: true,
          lookupImpl: async () => [{ address: '169.254.169.254', family: 4 }],
        }),
      /不受允许/
    );
    await assert.rejects(
      () => assertSafeMediaUrl('file:///etc/hosts', { allowPrivate: true, lookupImpl: PUBLIC_LOOKUP }),
      /不受允许/
    );
    await assert.rejects(
      () => assertSafeMediaUrl('gopher://127.0.0.1:6379/_PING', { allowPrivate: true, lookupImpl: PUBLIC_LOOKUP }),
      /不受允许/
    );
    assert.equal(isBlockedIp('224.0.0.1', { allowPrivate: true }), true);
    assert.equal(isBlockedIp('fe80::1%eth0', { allowPrivate: true }), true);
    assert.equal(isBlockedUrl('https://u@example.com/a.jpg'), true);
    assert.equal(isBlockedUrl('http://host.internal/a.jpg'), true);
  });

  test('downloadImageBuffer rejects 302 redirects to metadata, file/gopher schemes, and URL userinfo', async () => {
    for (const redirTarget of [
      'http://169.254.169.254/latest/meta-data/',
      'http://metadata.google.internal/computeMetadata/v1/',
      'file:///etc/passwd',
      'gopher://127.0.0.1:6379/_SET',
      'https://user:pass@cdn.example.com/leak.jpg',
    ]) {
      let bodyCancelled = false;
      await assert.rejects(
        () =>
          downloadImageBuffer('https://cdn.example.com/start.jpg', {
            allowPrivate: true,
            lookupImpl: PUBLIC_LOOKUP,
            fetchImpl: async () => ({
              ok: false,
              status: 302,
              headers: new Headers({ location: redirTarget }),
              body: {
                cancel: async () => {
                  bodyCancelled = true;
                },
              },
            }),
          }),
        /不受允许|认证信息/
      );
      assert.equal(bodyCancelled, true, `expected cancelled stream on 302 -> ${redirTarget}`);
    }
  });

  test('downloadImageBuffer uses redirect:manual, blocks 302 to private targets, and caps hops at 3', async () => {
    let redirectBodyCancelled = false;
    const seenModes = [];

    await assert.rejects(
      () =>
        downloadImageBuffer('https://cdn.example.com/start.jpg', {
          lookupImpl: async (host) =>
            host === 'internal.evil'
              ? [{ address: '127.0.0.1', family: 4 }]
              : [{ address: '93.184.216.34', family: 4 }],
          fetchImpl: async (url, init) => {
            seenModes.push(init.redirect);
            return {
              ok: false,
              status: 302,
              headers: new Headers({ location: 'http://internal.evil/secret.jpg' }),
              body: {
                cancel: async () => {
                  redirectBodyCancelled = true;
                },
              },
            };
          },
        }),
      /不受允许/
    );
    assert.deepEqual(seenModes, ['manual']);
    assert.equal(redirectBodyCancelled, true);

    // 3 safe hops allowed; 4th hop rejected
    let hop = 0;
    const okBuf = await downloadImageBuffer('https://cdn.example.com/h0.jpg', {
      lookupImpl: PUBLIC_LOOKUP,
      fetchImpl: async () => {
        hop += 1;
        if (hop <= 3) {
          return {
            ok: false,
            status: 302,
            headers: new Headers({ location: `https://cdn.example.com/h${hop}.jpg` }),
            body: { cancel: async () => {} },
          };
        }
        return {
          ok: true,
          status: 200,
          headers: new Headers(),
          body: streamFromChunks([JPEG_BYTES]),
        };
      },
    });
    assert.deepEqual(okBuf, JPEG_BYTES);

    await assert.rejects(
      () =>
        downloadImageBuffer('https://cdn.example.com/loop.jpg', {
          lookupImpl: PUBLIC_LOOKUP,
          fetchImpl: async () => ({
            ok: false,
            status: 302,
            headers: new Headers({ location: 'https://cdn.example.com/next.jpg' }),
            body: { cancel: async () => {} },
          }),
        }),
      /重定向次数过多/
    );
  });

  test('readResponseBytesWithLimit rejects missing res.body without calling arrayBuffer and enforces stream truncation', async () => {
    let arrayBufferCalled = false;
    await assert.rejects(
      () =>
        readResponseBytesWithLimit(
          {
            ok: true,
            status: 200,
            headers: new Headers(),
            arrayBuffer: async () => {
              arrayBufferCalled = true;
              return JPEG_BYTES;
            },
          },
          1024
        ),
      /缺少可读流/
    );
    assert.equal(arrayBufferCalled, false);

    // Supports Node AsyncIterable streams and rejects when exceeding maxBytes
    const asyncOk = await readResponseBytesWithLimit(
      {
        headers: new Headers(),
        body: Readable.from([JPEG_BYTES.subarray(0, 4), JPEG_BYTES.subarray(4)]),
      },
      1024
    );
    assert.deepEqual(asyncOk, JPEG_BYTES);

    await assert.rejects(
      () =>
        readResponseBytesWithLimit(
          {
            headers: new Headers(),
            body: Readable.from([Buffer.alloc(16, 1), Buffer.alloc(16, 2)]),
          },
          20
        ),
      /4MB/
    );
  });

  test('downloadImageBuffer pinned production HTTP path follows safe redirect and releases on abort', async () => {
    const srv = http.createServer((req, res) => {
      if (req.url === '/redir') {
        res.statusCode = 302;
        res.setHeader('Location', '/img');
        res.end('redirecting');
        return;
      }
      res.statusCode = 200;
      res.end(JPEG_BYTES);
    });
    await new Promise((r) => srv.listen(0, '127.0.0.1', r));
    const port = srv.address().port;

    try {
      // Blocked when allowPrivate=false even for pinned lookup -> 127.0.0.1
      await assert.rejects(
        () =>
          downloadImageBuffer(`http://pinned.example:${port}/img`, {
            allowPrivate: false,
            lookupImpl: async () => [{ address: '127.0.0.1', family: 4 }],
          }),
        /不受允许/
      );

      // Works over real socket when allowPrivate=true using pinned lookup
      const buf = await downloadImageBuffer(`http://pinned.example:${port}/redir`, {
        allowPrivate: true,
        lookupImpl: async () => [{ address: '127.0.0.1', family: 4 }],
      });
      assert.deepEqual(buf, JPEG_BYTES);

      // Pre-aborted signal rejects cleanly without leaking socket
      const ac = new AbortController();
      ac.abort();
      await assert.rejects(
        () =>
          downloadImageBuffer(`http://pinned.example:${port}/img`, {
            allowPrivate: true,
            lookupImpl: async () => [{ address: '127.0.0.1', family: 4 }],
            signal: ac.signal,
          }),
        (err) => err && err.name === 'AbortError'
      );
    } finally {
      await new Promise((r) => srv.close(r));
    }
  });

  test('ilink downloadImage never sends bot_token Authorization to arbitrary URLs or non-whitelisted hosts', async () => {
    assert.equal(isAllowedIlinkMediaUrl('https://download.weixin.qq.com/x.jpg'), true);
    assert.equal(isAllowedIlinkMediaUrl('https://mmbiz.qpic.cn/mmbiz_png/1'), true);
    assert.equal(isAllowedIlinkMediaUrl('https://weixin.qq.com.evil.com/x.jpg'), false);
    assert.equal(isAllowedIlinkMediaUrl('http://download.weixin.qq.com/x.jpg'), false);

    let fetchCalls = 0;
    const seenAuth = [];
    const client = createIlinkClient({
      lookupImpl: PUBLIC_LOOKUP,
      fetchImpl: async (_url, init) => {
        fetchCalls += 1;
        seenAuth.push(init && init.headers ? init.headers.Authorization : undefined);
        return {
          ok: true,
          status: 200,
          headers: new Headers(),
          body: streamFromChunks([JPEG_BYTES]),
        };
      },
    });

    // Non-whitelisted URL is rejected BEFORE fetch and never sees Authorization
    await assert.rejects(
      () =>
        client.downloadImage({
          account: { bot_token: 'SUPER_SECRET_BOT_TOKEN' },
          imageItem: { url: 'https://attacker.example.com/steal.jpg' },
        }),
      /白名单/
    );
    assert.equal(fetchCalls, 0);

    // Official whitelisted URL succeeds without forwarding bot_token Authorization
    const ok = await client.downloadImage({
      account: { bot_token: 'SUPER_SECRET_BOT_TOKEN' },
      imageItem: { url: 'https://download.weixin.qq.com/media/abc' },
    });
    assert.ok(ok.startsWith('data:image/jpeg;base64,'));
    assert.equal(seenAuth.length, 1);
    assert.equal(seenAuth[0], undefined);

    // 302 redirect from whitelisted domain to non-whitelisted domain is blocked & body cancelled
    let cancelled = false;
    const redirClient = createIlinkClient({
      lookupImpl: PUBLIC_LOOKUP,
      fetchImpl: async () => ({
        ok: false,
        status: 302,
        headers: new Headers({ location: 'https://attacker.example.com/exfil.jpg' }),
        body: {
          cancel: async () => {
            cancelled = true;
          },
        },
      }),
    });
    await assert.rejects(
      () =>
        redirClient.downloadImage({
          account: { bot_token: 'SUPER_SECRET_BOT_TOKEN' },
          imageItem: { url: 'https://download.weixin.qq.com/media/redir' },
        }),
      /白名单/
    );
    assert.equal(cancelled, true);

    // 302 redirect from whitelisted domain to another whitelisted domain keeps Authorization absent
    const hopAuth = [];
    let hopNo = 0;
    const okRedirClient = createIlinkClient({
      lookupImpl: PUBLIC_LOOKUP,
      fetchImpl: async (_url, init) => {
        hopNo += 1;
        hopAuth.push(init && init.headers ? init.headers.Authorization : undefined);
        if (hopNo === 1) {
          return {
            ok: false,
            status: 302,
            headers: new Headers({ location: 'https://mmbiz.qpic.cn/mmbiz_jpg/final' }),
            body: { cancel: async () => {} },
          };
        }
        return {
          ok: true,
          status: 200,
          headers: new Headers(),
          body: streamFromChunks([JPEG_BYTES]),
        };
      },
    });
    const okRedir = await okRedirClient.downloadImage({
      account: { bot_token: 'SUPER_SECRET_BOT_TOKEN' },
      imageItem: { url: 'https://download.weixin.qq.com/media/step1' },
    });
    assert.ok(okRedir.startsWith('data:image/jpeg;base64,'));
    assert.deepEqual(hopAuth, [undefined, undefined]);

    // Reject file://, gopher://, metadata IP, and URL userinfo even if host looks official
    for (const maliciousUrl of [
      'file:///etc/passwd',
      'gopher://127.0.0.1:6379/_INFO',
      'http://169.254.169.254/latest/meta-data/',
      'https://bot:secret@download.weixin.qq.com/media/abc',
    ]) {
      await assert.rejects(
        () =>
          client.downloadImage({
            account: { bot_token: 'SUPER_SECRET_BOT_TOKEN' },
            imageItem: { url: maliciousUrl },
          }),
        /白名单|认证信息|不受允许|图片链接不可用/
      );
    }

    // Timeout during downloadImage maps cleanly to IlinkTimeoutError
    const timeoutClient = createIlinkClient({
      lookupImpl: PUBLIC_LOOKUP,
      fetchImpl: async () => {
        const err = new Error('The operation timed out');
        err.name = 'TimeoutError';
        throw err;
      },
    });
    await assert.rejects(
      () =>
        timeoutClient.downloadImage({
          account: { bot_token: 't1' },
          imageItem: { url: 'https://download.weixin.qq.com/media/slow' },
        }),
      (err) => err instanceof IlinkTimeoutError
    );
  });

  test('onebot adapter blocks SSRF URLs, strips credentials, and replies with user-visible error without throwing', async () => {
    const transport = createMockTransport();
    const warnings = [];
    let fetchedHeaders = null;

    const adapter = createOneBotAdapter({
      getBindToken: async () => 'SENSITIVE_BIND_TOKEN',
      gatewayToken: 'SENSITIVE_GW_TOKEN',
      transport,
      log: { info: () => {}, warn: (...a) => warnings.push(a.join(' ')) },
      lookupImpl: PUBLIC_LOOKUP,
      fetchImpl: async (_url, init) => {
        fetchedHeaders = init.headers;
        return {
          ok: true,
          status: 200,
          headers: new Headers(),
          body: streamFromChunks([JPEG_BYTES]),
        };
      },
    });

    await adapter.onEvent({
      post_type: 'message',
      message_type: 'private',
      user_id: 1001,
      message: [{ type: 'image', data: { url: 'http://169.254.169.254/latest/meta-data/' } }],
    });
    assert.equal(transport.sent.length, 1);
    assert.match(transport.sent[0].text, /图片处理失败/);
    assert.equal(fetchedHeaders, null);
    assert.equal(warnings.length, 1);
  });
});
