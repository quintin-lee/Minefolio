<template>
  <!-- 本轮参考的长期财务记忆溯源胶囊 -->
  <div v-if="memoryRefs && memoryRefs.length > 0" class="memory-refs-wrap">
    <button type="button" class="memory-refs-trigger" @click="refsExpanded = !refsExpanded">
      <Icon icon="ph:brain" class="memory-pill-icon" />
      <span>本轮参考了 {{ memoryRefs.length }} 条长期记忆</span>
      <Icon :icon="refsExpanded ? 'ph:caret-up-bold' : 'ph:caret-down-bold'" class="toggle-caret" />
    </button>
    <div v-if="refsExpanded" class="memory-refs-list">
      <div
        v-for="refItem in memoryRefs"
        :key="`${refItem.id}-${refItem.memory_key}`"
        class="memory-ref-row"
      >
        <span class="ref-kind-tag">{{ memoryKindLabel(refItem.kind) }}</span>
        <span class="ref-title">{{ refItem.title || refItem.memory_key }}</span>
        <span class="ref-mode-tag">{{ matchModeLabel(refItem.match_mode, refItem.pinned) }}</span>
        <div class="ref-actions">
          <el-button
            v-if="refItem.id > 0"
            link
            size="small"
            :disabled="disabledRefIds.has(refItem.id)"
            :loading="actingRefId === refItem.id"
            @click="handleDisableRef(refItem)"
          >
            {{ disabledRefIds.has(refItem.id) ? '已停用' : '停用' }}
          </el-button>
          <el-button
            v-if="refItem.id > 0"
            link
            size="small"
            :disabled="lockedRefIds.has(refItem.id)"
            :loading="actingRefId === refItem.id"
            @click="handleLockRef(refItem)"
          >
            {{ lockedRefIds.has(refItem.id) ? '已锁定' : '锁定' }}
          </el-button>
          <el-button link size="small" type="primary" @click="goManageMemory">管理</el-button>
        </div>
      </div>
    </div>
  </div>

  <!-- 长期财务记忆保存反馈与相似合并提示 -->
  <div v-if="savedMemoryItems.length > 0" class="memory-saved-list">
    <div v-for="mem in savedMemoryItems" :key="`save-${mem.id}`" class="memory-banner-group">
      <div class="memory-saved-pill" :class="{ 'is-undone': undoneMemoryIds.has(mem.id) }">
        <Icon icon="ph:brain-bold" class="memory-pill-icon" />
        <span class="memory-pill-text">
          {{
            undoneMemoryIds.has(mem.id)
              ? `已撤销记忆：${mem.summary}`
              : mem.action === 'updated'
                ? `已更新记忆：${mem.summary}`
                : `已记住：${mem.summary}`
          }}
        </span>
        <el-button
          v-if="!undoneMemoryIds.has(mem.id)"
          link
          type="primary"
          size="small"
          :loading="undoingMemoryId === mem.id"
          @click="handleUndoSave(mem)"
        >
          撤销
        </el-button>
      </div>
      <div
        v-if="
          mem.similar &&
          mem.similar.length > 0 &&
          !dismissedMergeIds.has(mem.id) &&
          !undoneMemoryIds.has(mem.id)
        "
        class="memory-merge-hint"
      >
        <Icon icon="ph:git-merge-bold" class="memory-pill-icon" />
        <span>
          发现相似记忆「{{ mem.similar[0]!.title || mem.similar[0]!.memory_key }}」，建议合并去重
        </span>
        <el-button
          link
          type="warning"
          size="small"
          :loading="mergingMemoryId === mem.id"
          @click="handleMergeSimilar(mem, mem.similar[0]!.id)"
        >
          合并覆盖
        </el-button>
        <el-button link size="small" @click="dismissMerge(mem.id)">忽略</el-button>
      </div>
    </div>
  </div>

  <!-- 长期财务记忆删除反馈与撤销恢复 -->
  <div v-if="deletedMemoryItems.length > 0" class="memory-saved-list">
    <div
      v-for="del in deletedMemoryItems"
      :key="`del-${del.id}`"
      class="memory-saved-pill memory-deleted-pill"
      :class="{ 'is-undone': restoredDeleteIds.has(del.id) }"
    >
      <Icon icon="ph:trash-bold" class="memory-pill-icon" />
      <span class="memory-pill-text">
        {{
          restoredDeleteIds.has(del.id)
            ? `已恢复记忆：${del.summary}`
            : `已删除记忆：${del.summary}`
        }}
      </span>
      <el-button
        v-if="!restoredDeleteIds.has(del.id) && del.previous"
        link
        type="primary"
        size="small"
        :loading="restoringDeleteId === del.id"
        @click="handleUndoDelete(del)"
      >
        撤销恢复
      </el-button>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue'
import { useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { ElMessage } from 'element-plus'
import { aiMemoryApi, type AiMemoryKind } from '@/api/ai-memory'
import type { AiMemoryRefItem } from '@/api/ai'
import { emitDataUpdated } from '@/utils/data-events'
import { isMobileMode } from '@/utils/http'

const props = defineProps<{
  messageId?: number
  toolCalls?: { id: string; name: string; args?: string; result?: string }[]
  memoryRefs?: AiMemoryRefItem[]
}>()

interface MemorySnapshot {
  kind: AiMemoryKind
  ledger_id?: number
  memory_key?: string
  title: string
  content: string
  pinned: boolean
  enabled: boolean
  locked?: boolean
  expires_at?: string
}

interface SimilarMemoryRef {
  id: number
  title?: string
  memory_key?: string
}

interface SavedMemoryFeedback {
  id: number
  summary: string
  content: string
  action: 'created' | 'updated'
  previous?: MemorySnapshot
  similar?: SimilarMemoryRef[]
}

interface DeletedMemoryFeedback {
  id: number
  summary: string
  previous?: MemorySnapshot
}

let router: ReturnType<typeof useRouter> | null = null
try {
  router = useRouter()
} catch {
  router = null
}

const refsExpanded = ref(false)
const actingRefId = ref<number | null>(null)
const disabledRefIds = ref<Set<number>>(new Set())
const lockedRefIds = ref<Set<number>>(new Set())

const undoneMemoryIds = ref<Set<number>>(new Set())
const undoingMemoryId = ref<number | null>(null)
const dismissedMergeIds = ref<Set<number>>(new Set())
const mergingMemoryId = ref<number | null>(null)

const restoredDeleteIds = ref<Set<number>>(new Set())
const restoringDeleteId = ref<number | null>(null)

function memoryKindLabel(kind: string): string {
  switch (kind) {
    case 'profile':
      return '画像'
    case 'preference':
      return '偏好'
    case 'rule':
      return '规则'
    default:
      return '事实'
  }
}

function matchModeLabel(mode: string, pinned: boolean): string {
  if (pinned || mode === 'pinned') return '置顶'
  if (mode === 'hybrid') return '语义混合'
  if (mode === 'vector') return '语义'
  if (mode === 'lexical') return '关键词'
  return '默认'
}

const savedMemoryItems = computed<SavedMemoryFeedback[]>(() => {
  if (!props.toolCalls?.length) return []
  const items: SavedMemoryFeedback[] = []
  const seen = new Set<number>()
  for (const tc of props.toolCalls) {
    if (tc.name !== 'save_user_memory' || !tc.result) continue
    try {
      const parsed = typeof tc.result === 'string' ? JSON.parse(tc.result) : tc.result
      if (parsed?.memory_saved === true && Number(parsed.id) > 0) {
        const id = Number(parsed.id)
        if (seen.has(id)) continue
        seen.add(id)
        const rawSummary = String(
          parsed.title || parsed.content || parsed.memory_key || `记忆 #${id}`,
        ).trim()
        const summary = rawSummary.length > 48 ? `${rawSummary.slice(0, 48)}…` : rawSummary
        const action = parsed.action === 'updated' ? 'updated' : 'created'
        const previous =
          action === 'updated' && parsed.previous && typeof parsed.previous === 'object'
            ? (parsed.previous as MemorySnapshot)
            : undefined
        const similar = Array.isArray(parsed.similar_memories)
          ? (parsed.similar_memories as SimilarMemoryRef[]).filter((s) => Number(s.id) > 0)
          : undefined
        items.push({
          id,
          summary,
          content: String(parsed.content || ''),
          action,
          previous,
          similar,
        })
      }
    } catch {
      // ignore non-JSON tool result
    }
  }
  return items
})

const deletedMemoryItems = computed<DeletedMemoryFeedback[]>(() => {
  if (!props.toolCalls?.length) return []
  const items: DeletedMemoryFeedback[] = []
  const seen = new Set<number>()
  for (const tc of props.toolCalls) {
    if (tc.name !== 'delete_user_memory' || !tc.result) continue
    try {
      const parsed = typeof tc.result === 'string' ? JSON.parse(tc.result) : tc.result
      const id = Number(parsed?.deleted_id || parsed?.id || 0)
      if (parsed?.deleted === true && id > 0 && !seen.has(id)) {
        seen.add(id)
        const prev =
          parsed.previous && typeof parsed.previous === 'object'
            ? (parsed.previous as MemorySnapshot)
            : undefined
        const rawSummary = String(
          prev?.title || prev?.content || parsed.memory_key || `记忆 #${id}`,
        ).trim()
        const summary = rawSummary.length > 48 ? `${rawSummary.slice(0, 48)}…` : rawSummary
        items.push({ id, summary, previous: prev })
      }
    } catch {
      // ignore non-JSON
    }
  }
  return items
})

async function handleDisableRef(item: AiMemoryRefItem) {
  if (!item.id || actingRefId.value === item.id) return
  actingRefId.value = item.id
  try {
    await aiMemoryApi.updateMemory(item.id, { enabled: false })
    disabledRefIds.value = new Set(disabledRefIds.value).add(item.id)
    emitDataUpdated(['ai_memory'], 'system')
    ElMessage.success('已停用该条记忆')
  } catch (err: unknown) {
    ElMessage.error(err instanceof Error ? err.message : '停用失败')
  } finally {
    actingRefId.value = null
  }
}

async function handleLockRef(item: AiMemoryRefItem) {
  if (!item.id || actingRefId.value === item.id) return
  actingRefId.value = item.id
  try {
    await aiMemoryApi.updateMemory(item.id, { locked: true })
    lockedRefIds.value = new Set(lockedRefIds.value).add(item.id)
    emitDataUpdated(['ai_memory'], 'system')
    ElMessage.success('已锁定该条记忆')
  } catch (err: unknown) {
    ElMessage.error(err instanceof Error ? err.message : '锁定失败')
  } finally {
    actingRefId.value = null
  }
}

function goManageMemory() {
  /* 移动端使用独立路由体系 (/m/*): 跳 /settings 在移动端会 404 */
  router?.push(isMobileMode() ? '/m/settings' : '/settings')
}

async function handleUndoSave(mem: SavedMemoryFeedback) {
  const id = mem.id
  if (undoingMemoryId.value === id || undoneMemoryIds.value.has(id)) return
  undoingMemoryId.value = id
  try {
    if (mem.action === 'updated' && mem.previous) {
      await aiMemoryApi.updateMemory(id, {
        kind: mem.previous.kind,
        title: mem.previous.title ?? '',
        content: mem.previous.content,
        pinned: Boolean(mem.previous.pinned),
        enabled: mem.previous.enabled !== false,
        expires_at: mem.previous.expires_at ? mem.previous.expires_at : null,
      })
      ElMessage.success('已恢复原记忆')
    } else {
      await aiMemoryApi.deleteMemory(id)
      ElMessage.success('已撤销该条长期记忆')
    }
    undoneMemoryIds.value = new Set(undoneMemoryIds.value).add(id)
    emitDataUpdated(['ai_memory'], 'system')
  } catch (err: unknown) {
    ElMessage.error(err instanceof Error ? err.message : '撤销记忆失败')
  } finally {
    undoingMemoryId.value = null
  }
}

async function handleMergeSimilar(mem: SavedMemoryFeedback, targetId: number) {
  if (mergingMemoryId.value === mem.id) return
  mergingMemoryId.value = mem.id
  try {
    if (mem.content) {
      await aiMemoryApi.updateMemory(targetId, { content: mem.content })
    }
    if (mem.action === 'created' && mem.id !== targetId) {
      await aiMemoryApi.deleteMemory(mem.id)
    }
    dismissMerge(mem.id)
    emitDataUpdated(['ai_memory'], 'system')
    ElMessage.success('已合并至相似记忆')
  } catch (err: unknown) {
    ElMessage.error(err instanceof Error ? err.message : '合并失败')
  } finally {
    mergingMemoryId.value = null
  }
}

function dismissMerge(id: number) {
  dismissedMergeIds.value = new Set(dismissedMergeIds.value).add(id)
}

async function handleUndoDelete(del: DeletedMemoryFeedback) {
  if (!del.previous || restoringDeleteId.value === del.id) return
  restoringDeleteId.value = del.id
  try {
    await aiMemoryApi.createMemory({
      ledger_id: del.previous.ledger_id ?? 0,
      kind: del.previous.kind || 'fact',
      memory_key: del.previous.memory_key,
      title: del.previous.title,
      content: del.previous.content,
      pinned: Boolean(del.previous.pinned),
      enabled: del.previous.enabled !== false,
      locked: Boolean(del.previous.locked),
      expires_at: del.previous.expires_at ? del.previous.expires_at : null,
    })
    restoredDeleteIds.value = new Set(restoredDeleteIds.value).add(del.id)
    emitDataUpdated(['ai_memory'], 'system')
    ElMessage.success('已撤销删除并恢复记忆')
  } catch (err: unknown) {
    ElMessage.error(err instanceof Error ? err.message : '恢复记忆失败')
  } finally {
    restoringDeleteId.value = null
  }
}

watch(
  () => props.messageId,
  () => {
    refsExpanded.value = false
  },
)
</script>

<style scoped>
.memory-refs-wrap {
  margin-bottom: 8px;
}

.memory-refs-trigger {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 4px 10px;
  border-radius: 999px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-muted);
  color: var(--mf-text-secondary);
  font-size: 12px;
  cursor: pointer;
}

.memory-refs-trigger:hover {
  border-color: var(--el-color-primary-light-5);
  color: var(--el-color-primary);
}

.memory-refs-list {
  margin-top: 6px;
  padding: 8px 10px;
  border-radius: 8px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card);
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.memory-ref-row {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 12px;
}

.ref-kind-tag {
  padding: 1px 6px;
  border-radius: 4px;
  background: var(--el-color-info-light-9);
  color: var(--el-color-info);
  font-size: 11px;
  flex-shrink: 0;
}

.ref-title {
  color: var(--mf-text-main);
  flex: 1;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.ref-mode-tag {
  font-size: 11px;
  color: var(--mf-text-muted);
  flex-shrink: 0;
}

.ref-actions {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  flex-shrink: 0;
}

.memory-saved-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
  margin-top: 8px;
}

.memory-banner-group {
  display: flex;
  flex-direction: column;
  gap: 4px;
}

.memory-saved-pill {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 4px 10px;
  border-radius: 999px;
  background: var(--el-color-primary-light-9);
  border: 1px solid var(--el-color-primary-light-7);
  color: var(--el-color-primary);
  font-size: 12px;
  width: fit-content;
  max-width: 100%;
}

.memory-deleted-pill {
  background: var(--el-color-warning-light-9);
  border-color: var(--el-color-warning-light-7);
  color: var(--el-color-warning-dark-2, var(--el-color-warning));
}

.memory-saved-pill.is-undone {
  background: var(--mf-surface-muted);
  border-color: var(--mf-border);
  color: var(--mf-text-secondary);
}

.memory-merge-hint {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 3px 10px;
  border-radius: 8px;
  background: var(--el-color-warning-light-9);
  border: 1px solid var(--el-color-warning-light-7);
  color: var(--mf-text-main);
  font-size: 12px;
  width: fit-content;
  max-width: 100%;
}

.memory-pill-icon {
  font-size: 14px;
  flex-shrink: 0;
}

.memory-pill-text {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
</style>
