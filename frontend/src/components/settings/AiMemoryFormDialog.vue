<template>
  <el-dialog
    :model-value="modelValue"
    :title="editingMemory ? t('settingsAi.form.editTitle') : t('settingsAi.form.createTitle')"
    width="460px"
    append-to-body
    @update:model-value="emit('update:modelValue', $event)"
  >
    <el-form label-position="top" size="small">
      <el-form-item :label="t('settingsAi.form.kindLabel')">
        <el-select v-model="form.kind" style="width: 100%">
          <el-option :label="t('settingsAi.form.kindProfileOption')" value="profile" />
          <el-option :label="t('settingsAi.form.kindPreferenceOption')" value="preference" />
          <el-option :label="t('settingsAi.form.kindRuleOption')" value="rule" />
          <el-option :label="t('settingsAi.form.kindFactOption')" value="fact" />
        </el-select>
      </el-form-item>
      <el-form-item :label="t('settingsAi.form.titleLabel')">
        <el-input
          v-model="form.title"
          :placeholder="t('settingsAi.form.titlePlaceholder')"
          maxlength="60"
        />
      </el-form-item>
      <el-form-item :label="t('settingsAi.form.contentLabel')">
        <el-input
          v-model="form.content"
          type="textarea"
          :rows="4"
          :placeholder="t('settingsAi.form.contentPlaceholder')"
          maxlength="400"
          show-word-limit
        />
      </el-form-item>
      <el-form-item :label="t('settingsAi.form.scopeLabel')">
        <el-radio-group v-model="form.scope">
          <el-radio value="global">{{ t('settingsAi.form.scopeGlobal') }}</el-radio>
          <el-radio value="ledger" :disabled="!currentLedgerId">{{
            t('settingsAi.form.scopeLedger')
          }}</el-radio>
        </el-radio-group>
      </el-form-item>
      <el-form-item :label="t('settingsAi.form.linkedEntityLabel')">
        <div class="link-row">
          <el-select
            v-model="form.linked_entity_type"
            :placeholder="t('settingsAi.form.unlinked')"
            style="width: 130px"
          >
            <el-option :label="t('settingsAi.form.unlinked')" value="" />
            <el-option :label="t('settingsAi.form.entityAccountOption')" value="account" />
            <el-option :label="t('settingsAi.form.entityAssetOption')" value="asset" />
            <el-option :label="t('settingsAi.form.entityCategoryOption')" value="category" />
            <el-option :label="t('settingsAi.form.entityLedgerOption')" value="ledger" />
          </el-select>
          <el-input-number
            v-if="form.linked_entity_type"
            v-model="form.linked_entity_id"
            :min="1"
            :step="1"
            :placeholder="t('settingsAi.form.entityIdPlaceholder')"
            style="width: 140px"
          />
        </div>
      </el-form-item>
      <el-form-item :label="t('settingsAi.form.expiresLabel')">
        <el-date-picker
          v-model="form.expires_at"
          type="date"
          value-format="YYYY-MM-DD"
          :placeholder="t('settingsAi.form.expiresPlaceholder')"
          clearable
          style="width: 100%"
        />
      </el-form-item>
      <el-form-item>
        <div class="flag-row">
          <el-checkbox v-model="form.pinned">{{ t('settingsAi.form.pinCheckbox') }}</el-checkbox>
          <el-checkbox v-model="form.locked">{{ t('settingsAi.form.lockCheckbox') }}</el-checkbox>
        </div>
      </el-form-item>
    </el-form>
    <template #footer>
      <el-button size="small" @click="emit('update:modelValue', false)">{{
        t('common.cancel')
      }}</el-button>
      <el-button type="primary" size="small" :loading="saving" @click="handleSubmit">{{
        t('common.save')
      }}</el-button>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { reactive, watch } from 'vue'
import { ElMessage } from 'element-plus'
import type { AiMemoryKind, AiUserMemory } from '@/api/ai-memory'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()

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
    ElMessage.warning(t('settingsAi.form.contentRequired'))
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
