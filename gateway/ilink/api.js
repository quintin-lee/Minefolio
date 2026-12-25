'use strict';

class GatewayHttpError extends Error {
  constructor(message, { code = 0, http = 500 } = {}) {
    super(message);
    this.name = 'GatewayHttpError';
    this.code = code;
    this.http = http;
  }
}

function createGatewayApi({
  apiBase = process.env.MINEFOLIO_API || 'http://127.0.0.1:8080',
  gatewayToken = process.env.MINEFOLIO_GATEWAY_TOKEN || '',
  fetchImpl = fetch,
  timeoutMs = 15000,
} = {}) {
  const base = String(apiBase).replace(/\/+$/, '');

  async function request(method, path, body, opts = {}) {
    if (opts.signal && opts.signal.aborted) {
      const err = new Error('The operation was aborted');
      err.name = 'AbortError';
      throw err;
    }
    if (!gatewayToken) {
      throw new GatewayHttpError('MINEFOLIO_GATEWAY_TOKEN is not configured', {
        code: 1001,
        http: 401,
      });
    }
    const headers = {
      'X-Gateway-Token': gatewayToken,
    };
    const effTimeout =
      Number.isFinite(Number(opts.timeoutMs)) && Number(opts.timeoutMs) > 0
        ? Number(opts.timeoutMs)
        : timeoutMs;
    const signals = [AbortSignal.timeout(effTimeout)];
    if (opts.signal) {
      signals.push(opts.signal);
    }
    const combinedSignal =
      typeof AbortSignal.any === 'function' ? AbortSignal.any(signals) : signals[0];
    const init = {
      method,
      headers,
      signal: combinedSignal,
    };
    if (body !== undefined) {
      headers['Content-Type'] = 'application/json';
      init.body = JSON.stringify(body);
    }
    const res = await fetchImpl(`${base}${path}`, init);
    const json = await res.json().catch(() => null);
    const isOk =
      typeof res.ok === 'boolean'
        ? res.ok
        : Number(res.status) >= 200 && Number(res.status) < 300;
    if (!isOk) {
      const bodyMsg =
        json && typeof json === 'object' ? json.error || json.message || '' : '';
      const errCode =
        json && typeof json === 'object' && typeof json.code === 'number' && json.code !== 0
          ? json.code
          : res.status || 500;
      throw new GatewayHttpError(
        bodyMsg
          ? `Gateway HTTP ${res.status || 500}: ${bodyMsg}`
          : `Gateway HTTP ${res.status || 500}`,
        {
          code: errCode,
          http: res.status || 500,
        }
      );
    }
    if (!json || typeof json !== 'object') {
      throw new GatewayHttpError(`Invalid JSON response (${res.status})`, {
        code: res.status || 500,
        http: res.status || 500,
      });
    }
    if (typeof json.code === 'number' && json.code !== 0) {
      throw new GatewayHttpError(json.message || `Gateway API error ${json.code}`, {
        code: json.code,
        http: res.status || 200,
      });
    }
    return json.data;
  }

  async function listInstances(opts = {}) {
    const data = await request('GET', '/api/gateway/im/instances', undefined, opts);
    if (Array.isArray(data)) return data;
    if (data && Array.isArray(data.instances)) return data.instances;
    return [];
  }

  async function getInstance(id, opts = {}) {
    return request('GET', `/api/gateway/im/instances/${id}`, undefined, opts);
  }

  async function updateStatus(id, payload, opts = {}) {
    return request('PATCH', `/api/gateway/im/instances/${id}/status`, payload, opts);
  }

  async function heartbeat(id, payload = {}, opts = {}) {
    return request('POST', `/api/gateway/im/instances/${id}/heartbeat`, payload, opts);
  }

  async function chat(id, imUserId, message, opts = {}) {
    const body = {
      im_user_id: imUserId,
      message,
    };
    if (opts.imageDataUri) {
      body.image_data_uri = opts.imageDataUri;
    }
    return request('POST', `/api/gateway/im/instances/${id}/chat`, body, opts);
  }

  async function confirm(id, imUserId, code, opts = {}) {
    return request('POST', `/api/gateway/im/instances/${id}/confirm`, {
      im_user_id: imUserId,
      code,
    }, opts);
  }

  async function cancel(id, imUserId, code, opts = {}) {
    return request('POST', `/api/gateway/im/instances/${id}/cancel`, {
      im_user_id: imUserId,
      code,
    }, opts);
  }

  async function pending(id, imUserId, opts = {}) {
    return request(
      'GET',
      `/api/gateway/im/instances/${id}/pending?im_user_id=${encodeURIComponent(imUserId || '')}`,
      undefined,
      opts
    );
  }

  async function getTask(id, taskId, opts = {}) {
    return request('GET', `/api/gateway/im/instances/${id}/tasks/${taskId}`, undefined, opts);
  }

  async function pollTask(
    id,
    taskId,
    { intervalMs = 150, timeoutMs: pollTimeoutMs = 60000, signal } = {}
  ) {
    const deadline = Date.now() + pollTimeoutMs;
    while (Date.now() < deadline) {
      if (signal && signal.aborted) {
        throw new Error('aborted');
      }
      const remainingMs = deadline - Date.now();
      if (remainingMs <= 0) break;
      const reqTimeoutMs = Math.min(timeoutMs, Math.max(50, remainingMs));
      const task = await getTask(id, taskId, { signal, timeoutMs: reqTimeoutMs });
      if (task && task.status === 'completed') {
        return task.result || {};
      }
      if (task && (task.status === 'failed' || task.status === 'cancelled')) {
        throw new Error(task.error_message || `task ${task.status}`);
      }
      await new Promise((resolve) => {
        let done = false;
        const finish = () => {
          if (done) return;
          done = true;
          clearTimeout(timer);
          if (signal) signal.removeEventListener('abort', finish);
          resolve();
        };
        const timer = setTimeout(finish, intervalMs);
        if (signal) signal.addEventListener('abort', finish, { once: true });
      });
    }
    throw new Error('AI 查询超时，请稍后再试');
  }

  async function claimPushes(id, payload = {}, opts = {}) {
    return request('POST', `/api/gateway/im/instances/${id}/pushes/claim`, payload, opts);
  }

  async function ackPush(id, pushId, payload = {}, opts = {}) {
    return request('POST', `/api/gateway/im/instances/${id}/pushes/${pushId}/ack`, payload, opts);
  }

  return {
    listInstances,
    getInstance,
    updateStatus,
    heartbeat,
    chat,
    confirm,
    cancel,
    pending,
    getTask,
    pollTask,
    claimPushes,
    ackPush,
  };
}

module.exports = {
  GatewayHttpError,
  createGatewayApi,
};
