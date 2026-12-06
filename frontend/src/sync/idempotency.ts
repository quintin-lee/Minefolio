/**
 * @file 离线同步幂等键生成与持久化回填工具
 */

import { persist, run } from '@/db/local'

function formatUuidV4(bytes: Uint8Array): string {
  const b = new Uint8Array(bytes)
  b[6] = ((b[6] ?? 0) & 0x0f) | 0x40
  b[8] = ((b[8] ?? 0) & 0x3f) | 0x80
  const hex = Array.from(b, (v) => v.toString(16).padStart(2, '0')).join('')
  return `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20, 32)}`
}

function generateUuidV4(): string {
  const cryptoObj = globalThis.crypto
  if (cryptoObj && typeof cryptoObj.randomUUID === 'function') {
    return cryptoObj.randomUUID()
  }
  if (cryptoObj && typeof cryptoObj.getRandomValues === 'function') {
    const bytes = new Uint8Array(16)
    cryptoObj.getRandomValues(bytes)
    return formatUuidV4(bytes)
  }
  return `${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 12)}`
}

/**
 * 为指定表的创建操作生成稳定且全局唯一的客户端幂等键
 * 格式：`sync:<tableName>:<uuid>`，长度 <= 56 字符（低于后端 128 字节上限）
 */
export function generateSyncIdempotencyKey(tableName: string): string {
  return `sync:${tableName}:${generateUuidV4()}`
}

/**
 * 确保待推送的 create 队列项持有已落盘的 idempotency_key；
 * 迁移前遗留的 NULL 行会在首次发送前就地生成并持久化，保证失败重试时稳定不变。
 */
export function ensureQueueIdempotencyKey(
  queueId: number,
  tableName: string,
  existingKey: unknown,
): string {
  if (typeof existingKey === 'string' && existingKey.trim().length > 0) {
    return existingKey.trim()
  }
  const key = generateSyncIdempotencyKey(tableName)
  run('UPDATE sync_queue SET idempotency_key = ? WHERE id = ?', [key, queueId])
  persist()
  return key
}
