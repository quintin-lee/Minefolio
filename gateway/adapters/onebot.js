/**
 * OneBot v11 adapter (QQ platforms: NapCat, LLObot, go-cqhttp).
 *
 * All OneBot v11 implementations speak the same protocol, so one adapter
 * covers them. The bridge core is transport-agnostic: it receives an
 * `onEvent(event)` and replies via an injected `transport.sendPrivateMsg`.
 * This keeps the protocol logic testable with a mock transport/events and
 * runnable against a real NapCat/OneBot endpoint.
 *
 * Design:
 *   - only private (message_type === 'private') `message` events are bridged;
 *     group messages are ignored (P1 scope = 1:1 查账).
 *   - getBindToken(imUserId) is an injected function: P1 resolves it from a
 *     static map (env/config); P2-A replaces it with a backend bind-auth call.
 *   - the reply string from handleImMessage is sent back to the same user.
 */

const { handleImMessage, redactLogText } = require('../index.js');
const { extractOneBotMessage, downloadImageAsDataUri } = require('../lib/media.js');

/**
 * Build a OneBot v11 QQ adapter.
 * @param {object} opts
 * @param {(imUserId:string)=>(string|Promise<string>)} opts.getBindToken
 *        resolve the im_bind token for a given QQ uid; return '' if unbound.
 * @param {{sendPrivateMsg:(uid:string, text:string)=>Promise<void>}} opts.transport
 *        reply channel (OneBot send_private_msg, or a mock in tests).
 * @param {object} [opts.log]  optional {info,warn} logger (defaults to console).
 * @param {Function} [opts.fetchImpl]  optional fetch implementation for media download.
 * @param {Function} [opts.lookupImpl] optional DNS lookup implementation for SSRF checks.
 * @param {boolean} [opts.allowPrivateMedia]  allow downloading media from private/loopback OneBot URLs.
 * @param {string} [opts.gatewayToken]  optional X-Gateway-Token for binding gateway routes.
 * @param {number} [opts.mediaTimeoutMs]  optional media fetch timeout.
 * @returns {{ onEvent:(event:object)=>Promise<void>, platform:string }}
 */

function createOneBotAdapter({
  getBindToken,
  transport,
  log,
  fetchImpl,
  lookupImpl,
  allowPrivateMedia = process.env.ONEBOT_MEDIA_ALLOW_PRIVATE === '1',
  gatewayToken = '',
  mediaTimeoutMs = 15000,
}) {
  const logger = log || { info: (...a) => console.log('[onebot]', ...a), warn: (...a) => console.warn('[onebot]', ...a) };

  async function onEvent(event) {
    if (!event || event.post_type !== 'message') {
      return;
    }
    if (event.message_type !== 'private') {
      return; // P1: 私聊 only
    }
    const imUserId = String(event.sender && event.sender.user_id || event.user_id || '');
    if (!imUserId) {
      return;
    }
    const { text, imageUrl } = extractOneBotMessage(event);
    if (!text && !imageUrl) {
      return;
    }
    let imageDataUri = '';
    if (imageUrl) {
      try {
        imageDataUri = await downloadImageAsDataUri(imageUrl, {
          fetchImpl,
          lookupImpl,
          allowPrivate: allowPrivateMedia,
          timeoutMs: mediaTimeoutMs,
        });
      } catch (err) {
        const reason = (err && err.message) || '下载失败';
        logger.warn('qq', imUserId, 'image download failed:', reason);
        try {
          await transport.sendPrivateMsg(
            imUserId,
            `图片处理失败：${reason}（仅支持 4MB 以内的 JPG/PNG/WebP 图片）`
          );
        } catch (sendErr) {
          logger.warn('qq', imUserId, 'failed to send image error reply:', (sendErr && sendErr.message) || sendErr);
        }
        return;
      }
    }
    const bindToken = await getBindToken(imUserId);
    const reply = await handleImMessage('qq', imUserId, text, bindToken, {
      imageDataUri,
      gatewayToken,
    });
    logger.info(
      'qq',
      imUserId,
      '<-',
      redactLogText(imageDataUri ? `[image] ${text}` : text),
      '->',
      `[reply len=${String(reply || '').length}]`
    );
    await transport.sendPrivateMsg(imUserId, reply);
  }

  return { onEvent, platform: 'qq' };
}

module.exports = { createOneBotAdapter };
