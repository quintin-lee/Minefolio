<template>
  <el-dialog
    :model-value="modelValue"
    :title="editingMemory ? '编辑长期记忆' : '新增长期记忆'"
    width="460px"
    append-to-body
    @update:model-value="emit('update:modelValue', $event)"
  >
    <el-form label-position="top" size="small">
      <el-form-item label="分类">
        <el-select v-model="form.kind" style="width: 100%">
          <el-option label="用户画像 (profile)" value="profile" />
          <el-option label="表达偏好 (preference)" value="preference" />
          <el-option label="财务规则 (rule)" value="rule" />
          <el-option label="重要事实 (fact)" value="fact" />
        </el-select>
      </el-form-item>
      <el-form-item label="标题">
        <el-input
          v-model="form.title"
          placeholder="简短描述，如：风险偏好 / 回答风格"
          maxlength="60"
        />
      </el-form-item>
      <el-form-item label="记忆内容">
        <el-input
          v-model="form.content"
          type="textarea"
          :rows="4"
          placeholder="例如：分析资产时先给出核心结论再列明细；家庭月度餐饮预算上限 3000 元"
          maxlength="400"
          show-word-limit
        />
      </el-form-item>
      <el-form-item label="作用域">
        <el-radio-group v-model="form.scope">
          <el-radio value="global">全局记忆（所有账本生效）</el-radio>
          <el-radio value="ledger" :disabled="!currentLedgerId">仅当前账本</el-radio>
        </el-radio-group>
      </el-form-item>
      <el-form-item label="关联业务实体（可选，用于过期/变更体检）">
        <div class="link-row">
          <el-select v-model="form.linked_entity_type" placeholder="不关联" style="width: 130px">
            <el-option label="不关联" value="" />
            <el-option label="账户 (account)" value="account" />
            <el-option label="资产 (asset)" value="asset" />
            <el-option label="分类 (category)" value="category" />
            <el-option label="账本 (ledger)" value="ledger" />
          </el-select>
          <el-input-number
            v-if="form.linked_entity_type"
            v-model="form.linked_entity_id"
            :min="1"
            :step="1"
            placeholder="实体 ID"
            style="width: 140px"
          />
        </div>
      </el-form-item>
      <el-form-item label="到期日期（可选）">
        <el-date-picker
          v-model="form.expires_at"
          type="date"
          value-format="YYYY-MM-DD"
          placeholder="不设置则长期有效"
          clearable
          style="width: 100%"
        />
      </el-form-item>
      <el-form-item>
        <div class="flag-row">
          <el-checkbox v-model="form.pinned">置顶（每次对话优先注入）</el-checkbox>
          <el-checkbox v-model="form.locked">锁定（阻止 AI 自动修改）</el-checkbox>
        </div>
      </el-form-item>
    </el-form>
    <template #footer>
      <el-button size="small" @click="emit('update:modelValue', false)">取消</el-button>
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
      linked_entity_type: string
      linked_entity_id: number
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
  linked_entity_type: string
  linked_entity_id: number
}>({
  kind: 'preference',
  title: '',
  content: '',
  scope: 'global',
  pinned: false,
  locked: false,
  expires_at: '',
  linked_entity_type: '',
  linked_entity_id: 0,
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
      form.linked_entity_type = mem.linked_entity_type || ''
      form.linked_entity_id = mem.linked_entity_id || 0
    } else {
      form.kind = 'preference'
      form.title = ''
      form.content = ''
      form.scope = 'global'
      form.pinned = false
      form.locked = false
      form.expires_at = ''
      form.linked_entity_type = ''
      form.linked_entity_id = 0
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
    linked_entity_type: form.linked_entity_type,
    linked_entity_id: form.linked_entity_type ? Number(form.linked_entity_id || 0) : 0,
  })
}
</script>

<style scoped>
.flag-row,
.link-row {
  display: flex;
  flex-wrap: wrap;
  gap: 10px;
  align-items: center;
}
</style>
