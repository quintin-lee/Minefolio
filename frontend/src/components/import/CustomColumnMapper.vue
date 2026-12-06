<template>
  <div class="custom-mapper">
    <div class="mapper-toolbar">
      <div class="mapper-toolbar-group">
        <span class="mapper-label">表头行</span>
        <el-select
          :model-value="modelValue.headerRowIndex"
          size="small"
          style="width: 120px"
          @update:model-value="updateField('headerRowIndex', Number($event))"
        >
          <el-option
            v-for="idx in headerRowOptions"
            :key="idx"
            :label="`第 ${idx + 1} 行`"
            :value="idx"
          />
        </el-select>
      </div>
      <div class="mapper-toolbar-group">
        <el-select
          v-model="selectedPresetId"
          placeholder="选择已保存模板"
          clearable
          size="small"
          style="width: 170px"
          @change="applyPreset"
        >
          <el-option v-for="p in presets" :key="p.id" :label="p.name" :value="p.id" />
        </el-select>
        <el-input v-model="presetName" placeholder="新模板名称" size="small" style="width: 130px" />
        <el-button size="small" :disabled="!presetName.trim()" @click="handleSavePreset">
          保存模板
        </el-button>
        <el-button
          v-if="selectedPresetId"
          size="small"
          type="danger"
          plain
          @click="handleDeletePreset"
        >
          删除
        </el-button>
      </div>
    </div>

    <div class="mapper-grid">
      <div v-for="field in fieldDefs" :key="field.key" class="mapper-field">
        <span class="mapper-field-label">
          {{ field.label }}
          <em v-if="field.required" class="req">*</em>
        </span>
        <el-select
          :model-value="modelValue[field.key]"
          size="small"
          style="width: 100%"
          @update:model-value="updateField(field.key, Number($event))"
        >
          <el-option label="（不映射）" :value="-1" />
          <el-option
            v-for="(colName, cIdx) in headerCols"
            :key="cIdx"
            :label="`列 ${cIdx + 1}: ${colName || '(空)'}`"
            :value="cIdx"
          />
        </el-select>
      </div>
    </div>

    <div v-if="sampleRows.length > 0" class="mapper-sample">
      <div class="mapper-sample-title">原始样本预览（前 {{ sampleRows.length }} 行）</div>
      <div class="mapper-sample-scroll">
        <table class="sample-table">
          <thead>
            <tr>
              <th v-for="(h, i) in headerCols" :key="i">{{ h || `列${i + 1}` }}</th>
            </tr>
          </thead>
          <tbody>
            <tr v-for="(r, rIdx) in sampleRows" :key="rIdx">
              <td v-for="(_, cIdx) in headerCols" :key="cIdx">{{ r[cIdx] ?? '' }}</td>
            </tr>
          </tbody>
        </table>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import { ElMessage } from 'element-plus'
import type { BillImportTarget } from '@/api/billImport'
import {
  deleteMappingPreset,
  loadMappingPresets,
  saveMappingPreset,
  type CustomColumnMapping,
  type SavedMappingPreset,
} from '@/utils/importers'

const props = defineProps<{
  matrix: string[][]
  target: BillImportTarget
  modelValue: CustomColumnMapping
}>()

const emit = defineEmits<{
  'update:modelValue': [val: CustomColumnMapping]
}>()

type NumericMappingKey = Exclude<keyof CustomColumnMapping, 'defaultType' | 'defaultCurrency'>

const presets = ref<SavedMappingPreset[]>([])
const selectedPresetId = ref<string>('')
const presetName = ref('')

const headerRowOptions = computed(() => {
  const max = Math.min(props.matrix.length, 20)
  return Array.from({ length: max }, (_, i) => i)
})

const headerCols = computed(() => props.matrix[props.modelValue.headerRowIndex] ?? [])

const sampleRows = computed(() => {
  const start = props.modelValue.headerRowIndex + 1
  return props.matrix.slice(start, start + 3)
})

const fieldDefs = computed<Array<{ key: NumericMappingKey; label: string; required?: boolean }>>(
  () => {
    const common: Array<{ key: NumericMappingKey; label: string; required?: boolean }> = [
      { key: 'dateCol', label: '交易日期', required: true },
      { key: 'amountCol', label: '金额', required: true },
      { key: 'typeCol', label: '收支/交易类型' },
      { key: 'assetCol', label: '资产/账户名' },
      { key: 'categoryCol', label: '分类' },
      { key: 'currencyCol', label: '币种' },
      { key: 'counterpartyCol', label: '交易对方' },
      { key: 'noteCol', label: '备注/说明' },
      { key: 'externalIdCol', label: '外部交易单号' },
    ]
    if (props.target === 'transactions') {
      common.splice(
        4,
        0,
        { key: 'symbolCol', label: '标的代码 (Symbol)' },
        { key: 'priceCol', label: '成交单价' },
        { key: 'quantityCol', label: '成交数量' },
        { key: 'feeCol', label: '手续费' },
      )
    }
    return common
  },
)

function updateField(key: NumericMappingKey, value: number) {
  emit('update:modelValue', { ...props.modelValue, [key]: value })
}

function reloadPresets() {
  presets.value = loadMappingPresets(props.target)
}

function applyPreset(id: string) {
  if (!id) return
  const hit = presets.value.find((p) => p.id === id)
  if (hit) {
    emit('update:modelValue', { ...hit.mapping })
    ElMessage.success(`已应用模板「${hit.name}」`)
  }
}

function handleSavePreset() {
  const name = presetName.value.trim()
  if (!name) return
  const id = `preset_${Date.now()}`
  saveMappingPreset({
    id,
    name,
    target: props.target,
    mapping: { ...props.modelValue },
  })
  presetName.value = ''
  reloadPresets()
  selectedPresetId.value = id
  ElMessage.success(`已保存映射模板「${name}」`)
}

function handleDeletePreset() {
  if (!selectedPresetId.value) return
  deleteMappingPreset(selectedPresetId.value)
  selectedPresetId.value = ''
  reloadPresets()
  ElMessage.success('已删除映射模板')
}

onMounted(reloadPresets)
</script>

<style scoped>
.custom-mapper {
  margin-top: 12px;
  padding: 12px;
  border-radius: var(--mf-radius-md);
  border: 1px solid var(--mf-border);
  background: var(--mf-bg-subtle, rgba(255, 255, 255, 0.02));
}

.mapper-toolbar {
  display: flex;
  flex-wrap: wrap;
  justify-content: space-between;
  gap: 8px;
  margin-bottom: 12px;
}

.mapper-toolbar-group {
  display: flex;
  align-items: center;
  gap: 6px;
  flex-wrap: wrap;
}

.mapper-label {
  font-size: 12px;
  color: var(--mf-text-muted);
}

.mapper-grid {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 10px;
}

.mapper-field {
  display: flex;
  flex-direction: column;
  gap: 4px;
}

.mapper-field-label {
  font-size: 12px;
  color: var(--mf-text-muted);
}

.req {
  color: var(--el-color-danger);
  font-style: normal;
}

.mapper-sample {
  margin-top: 12px;
}

.mapper-sample-title {
  font-size: 12px;
  color: var(--mf-text-muted);
  margin-bottom: 6px;
}

.mapper-sample-scroll {
  overflow-x: auto;
  border: 1px solid var(--mf-border);
  border-radius: 6px;
}

.sample-table {
  width: 100%;
  border-collapse: collapse;
  font-size: 12px;
}

.sample-table th,
.sample-table td {
  padding: 4px 8px;
  border-bottom: 1px solid var(--mf-border);
  white-space: nowrap;
  text-align: left;
}
</style>
