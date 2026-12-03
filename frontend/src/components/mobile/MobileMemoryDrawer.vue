<template>
  <el-drawer
    :model-value="modelValue"
    direction="rtl"
    size="88%"
    :with-header="false"
    @update:model-value="emit('update:modelValue', $event)"
  >
    <div class="m-mem-head">
      <strong>AI 长期记忆</strong>
      <div class="m-mem-head-actions">
        <el-button
          v-if="sessionId && sessionId > 0"
          size="small"
          type="primary"
          plain
          :loading="distilling"
          @click="handleDistill"
        >
          提炼当前会话
        </el-button>
        <el-button text @click="emit('update:modelValue', false)">关闭</el-button>
      </div>
    </div>

    <div class="m-mem-tabs">
      <el-radio-group v-model="statusTab" size="small" @change="loadMemories">
        <el-radio-button value="active">生效中 ({{ counts.active }})</el-radio-button>
        <el-radio-button value="candidate">待审核 ({{ counts.candidate }})</el-radio-button>
      </el-radio-group>
    </div>

    <div class="m-mem-quick-add">
      <el-select v-model="newKind" size="small" style="width: 92px">
        <el-option label="偏好" value="preference" />
        <el-option label="画像" value="profile" />
        <el-option label="规则" value="rule" />
        <el-option label="事实" value="fact" />
      </el-select>
      <el-input
        v-model="newContent"
        size="small"
        placeholder="输入一条长期记忆..."
        maxlength="200"
        @keyup.enter="handleQuickAdd"
      />
      <el-button size="small" type="primary" :loading="saving" @click="handleQuickAdd"
        >添加</el-button
      >
    </div>

    <div v-loading="loading" class="m-mem-list">
      <div v-if="memories.length === 0" class="m-mem-empty">当前列表暂无记忆条目</div>
      <div v-for="m in memories" :key="m.id" class="m-mem-item">
        <div class="m-mem-meta">
          <el-tag size="small">{{ kindLabel(m.kind) }}</el-tag>
          <span class="m-mem-title">{{ m.title || m.memory_key }}</span>
          <el-tag v-if="m.stale_reason" size="small" type="danger">{{ m.stale_reason }}</el-tag>
        </div>
        <div class="m-mem-content">{{ m.content }}</div>
        <div class="m-mem-ops">
          <el-button
            v-if="m.status === 'candidate'"
            size="small"
            type="success"
            plain
            @click="handleApprove(m.id)"
          >
            采纳
          </el-button>
          <el-switch
            :model-value="Boolean(m.enabled === true || Number(m.enabled) === 1)"
            size="small"
            @change="(val: string | number | boolean) => handleToggle(m, Boolean(val))"
          />
          <el-button link type="danger" size="small" @click="handleDelete(m.id)">删除</el-button>
        </div>
      </div>
    </div>
  </el-drawer>
</template>

<script setup lang="ts">
import { reactive, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { aiMemoryApi, type AiMemoryKind, type AiUserMemory } from '@/api/ai-memory'

const props = defineProps<{
  modelValue: boolean
  sessionId?: number | null
}>()

const emit = defineEmits<{
  'update:modelValue': [val: boolean]
}>()

const statusTab = ref<'active' | 'candidate'>('active')
const counts = reactive({ active: 0, candidate: 0 })
const memories = ref<AiUserMemory[]>([])
const loading = ref(false)
const distilling = ref(false)
const saving = ref(false)
const newKind = ref<AiMemoryKind>('preference')
const newContent = ref('')

function kindLabel(kind: AiMemoryKind): string {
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

async function loadMemories() {
  loading.value = true
  try {
    const res = await aiMemoryApi.listMemories({
      status: statusTab.value,
      include_disabled: true,
      include_expired: true,
    })
    memories.value = Array.isArray(res?.memories) ? res.memories : []
    if (res?.counts) {
      counts.active = Number(res.counts.active || 0)
      counts.candidate = Number(res.counts.candidate || 0)
    }
  } catch {
    ElMessage.error('加载记忆失败')
  } finally {
    loading.value = false
  }
}

async function handleDistill() {
  if (!props.sessionId || distilling.value) return
  distilling.value = true
  try {
    await aiMemoryApi.distillSession(props.sessionId)
    ElMessage.success('已加入后台提炼队列，稍后在待审核中查看')
    statusTab.value = 'candidate'
    await loadMemories()
  } catch {
    ElMessage.error('触发记忆提炼失败')
  } finally {
    distilling.value = false
  }
}

async function handleQuickAdd() {
  const content = newContent.value.trim()
  if (!content || saving.value) return
  saving.value = true
  try {
    await aiMemoryApi.createMemory({ kind: newKind.value, content })
    newContent.value = ''
    ElMessage.success('已添加长期记忆')
    await loadMemories()
  } catch {
    ElMessage.error('添加失败')
  } finally {
    saving.value = false
  }
}

async function handleApprove(id: number) {
  try {
    await aiMemoryApi.approveMemory(id)
    ElMessage.success('已采纳')
    await loadMemories()
  } catch {
    ElMessage.error('采纳失败')
  }
}

async function handleToggle(m: AiUserMemory, enabled: boolean) {
  try {
    await aiMemoryApi.updateMemory(m.id, { enabled })
    m.enabled = enabled ? 1 : 0
  } catch {
    ElMessage.error('更新失败')
  }
}

async function handleDelete(id: number) {
  try {
    await aiMemoryApi.deleteMemory(id)
    ElMessage.success('已删除')
    await loadMemories()
  } catch {
    ElMessage.error('删除失败')
  }
}

watch(
  () => props.modelValue,
  (open) => {
    if (open) void loadMemories()
  },
)
</script>

<style scoped>
.m-mem-head {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 10px;
}
.m-mem-head-actions {
  display: flex;
  align-items: center;
  gap: 6px;
}
.m-mem-tabs {
  margin-bottom: 10px;
}
.m-mem-quick-add {
  display: flex;
  gap: 6px;
  margin-bottom: 12px;
}
.m-mem-list {
  display: flex;
  flex-direction: column;
  gap: 8px;
  min-height: 80px;
}
.m-mem-item {
  padding: 10px;
  border: 1px solid var(--mf-border);
  border-radius: 8px;
  background: var(--mf-bg-card);
}
.m-mem-meta {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
  margin-bottom: 4px;
}
.m-mem-title {
  font-weight: 600;
  font-size: 13px;
}
.m-mem-content {
  font-size: 12.5px;
  color: var(--mf-text-secondary);
  margin-bottom: 6px;
}
.m-mem-ops {
  display: flex;
  align-items: center;
  gap: 10px;
}
.m-mem-empty {
  text-align: center;
  padding: 24px 0;
  color: var(--mf-text-muted);
  font-size: 13px;
}
</style>
