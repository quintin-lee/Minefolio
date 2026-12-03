<template>
  <el-dialog
    :model-value="modelValue"
    :title="editingMemory ? '编辑长期记忆' : '新增长期财务记忆'"
    width="460px"
    append-to-body
    @update:model-value="$emit('update:modelValue', $event)"
  >
    <el-form label-position="top" size="small">
      <el-form-item label="记忆类型">
        <el-select v-model="form.kind" style="width: 100%">
          <el-option label="财务画像 (profile)" value="profile" />
          <el-option label="记账偏好 (preference)" value="preference" />
          <el-option label="风控/预算规则 (rule)" value="rule" />
          <el-option label="长期事实 (fact)" value="fact" />
        </el-select>
      </el-form-item>
      <el-form-item label="标题">
        <el-input v-model="form.title" placeholder="例如：默认餐饮账户" maxlength="60" />
      </el-form-item>
      <el-form-item label="作用域">
        <el-radio-group v-model="form.scope">
          <el-radio value="global">全局（跨账本生效）</el-radio>
          <el-radio value="ledger" :disabled="!currentLedgerId">仅当前账本</el-radio>
        </el-radio-group>
      </el-form-item>
      <el-form-item label="规则/内容">
        <el-input
          v-model="form.content"
          type="textarea"
          :rows="3"
          maxlength="300"
          show-word-limit
          placeholder="例如：日常餐饮支出默认使用招商银行储蓄卡"
        />
      </el-form-item>
      <el-form-item label="可选过期日期">
        <el-date-picker
          v-model="form.expires_at"
          type="date"
          value-format="YYYY-MM-DD"
          clearable
          placeholder="留空表示长期有效"
          style="width: 100%"
        />
      </el-form-item>
      <el-form-item>
        <div class="flag-row">
          <el-checkbox v-model="form.pinned">置顶优先注入 AI 上下文</el-checkbox>
          <el-checkbox v-model="form.locked">锁定（禁止 AI 自动覆盖）</el-checkbox>
        </div>
      </el-form-item>
    </el-form>
    <template #footer>
      <el-button size="small" @click="$emit('update:modelValue', false)">取消</el-button>
      <el-button type="primary" size="small" :loading="saving" @click="handleSubmit"
        >保存</el-button
      >
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { reactive, watch } from 'vue'
import { ElMessage } from 'element-plus'
import type { AiMemoryKind, AiUserMemory } from '@/api/ai-memory'

const props = defineProps<{
  modelValue: boolean
  saving: boolean
  editingMemory: AiUserMemory | null
  currentLedgerId: number | null
}>()

const emit = defineEmits<{
  'update:modelValue': [val: boolean]
  submit: [
    payload: {
      kind: AiMemoryKind
      title: string
      content: string
      scope: 'global' | 'ledger'
      pinned: boolean
      locked: boolean
      expires_at: string
    },
  ]
}>()

const form = reactive<{
  kind: AiMemoryKind
  title: string
  content: string
  scope: 'global' | 'ledger'
  pinned: boolean
  locked: boolean
  expires_at: string
}>({
  kind: 'preference',
  title: '',
  content: '',
  scope: 'global',
  pinned: false,
  locked: false,
  expires_at: '',
})

function isBool(v: number | boolean | undefined): boolean {
  return v === true || Number(v) === 1
}

watch(
  () => [props.modelValue, props.editingMemory] as const,
  ([open, mem]) => {
    if (!open) return
    if (mem) {
      form.kind = mem.kind
      form.title = mem.title || ''
      form.content = mem.content || ''
      form.scope = mem.ledger_id > 0 ? 'ledger' : 'global'
      form.pinned = isBool(mem.pinned)
      form.locked = isBool(mem.locked)
      form.expires_at = mem.expires_at || ''
    } else {
      form.kind = 'preference'
      form.title = ''
      form.content = ''
      form.scope = 'global'
      form.pinned = false
      form.locked = false
      form.expires_at = ''
    }
  },
  { immediate: true },
)

function handleSubmit() {
  if (!form.content.trim()) {
    ElMessage.warning('请填写记忆内容')
    return
  }
  emit('submit', {
    kind: form.kind,
    title: form.title.trim(),
    content: form.content.trim(),
    scope: form.scope,
    pinned: form.pinned,
    locked: form.locked,
    expires_at: form.expires_at || '',
  })
}
</script>

<style scoped>
.flag-row {
  display: flex;
  flex-wrap: wrap;
  gap: 12px;
}
</style>
