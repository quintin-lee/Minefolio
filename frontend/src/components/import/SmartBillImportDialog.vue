<template>
  <el-dialog
    :model-value="visible"
    :title="dialogTitle"
    width="860px"
    class="premium-dialog"
    :show-close="false"
    @update:model-value="emit('update:visible', $event)"
  >
    <el-steps :active="activeStep" finish-status="success" simple class="wizard-steps">
      <el-step title="1. 上传与识别" />
      <el-step title="2. 核对与去重" />
      <el-step title="3. 导入结果" />
    </el-steps>

    <!-- Step 0: 上传与格式识别 -->
    <div v-if="activeStep === 0" class="wizard-panel">
      <el-upload
        ref="uploadRef"
        action=""
        :auto-upload="false"
        :limit="1"
        accept=".csv,.ofx,.qfx,.beancount,.bean,.txt"
        drag
        class="import-upload"
        @change="handleFileChange"
      >
        <el-icon class="el-icon--upload"><UploadFilled /></el-icon>
        <div class="el-upload__text">拖拽账单文件到此处，或 <em>点击选择</em></div>
        <template #tip>
          <div class="el-upload__tip">
            支持支付宝、微信支付、盈透(IBKR)、富途、东方财富、OFX/QFX、Beancount 与任意自定义
            CSV（自动识别 UTF-8 / GBK 编码）
          </div>
        </template>
      </el-upload>

      <div v-if="fileBuffer" class="format-bar">
        <div class="format-meta">
          <el-tag size="small" effect="plain"
            >编码: {{ parseResult?.encoding.toUpperCase() }}</el-tag
          >
          <el-tag size="small" type="success" effect="light">
            已解析 {{ parseResult?.rows.length ?? 0 }} 条
          </el-tag>
          <el-tag
            v-if="(parseResult?.skippedCount ?? 0) > 0"
            size="small"
            type="info"
            effect="plain"
          >
            已过滤非收支/无效 {{ parseResult?.skippedCount }} 条
          </el-tag>
        </div>
        <div class="format-selector">
          <span class="format-label">解析格式</span>
          <el-select
            v-model="selectedFormat"
            size="small"
            style="width: 220px"
            @change="reparseBuffer"
          >
            <el-option
              v-for="opt in IMPORT_FORMAT_OPTIONS"
              :key="opt.id"
              :label="opt.label"
              :value="opt.id"
            />
          </el-select>
        </div>
      </div>

      <el-alert
        v-for="(w, idx) in parseResult?.warnings ?? []"
        :key="idx"
        :title="w"
        type="warning"
        :closable="false"
        show-icon
        style="margin-top: 10px"
      />

      <CustomColumnMapper
        v-if="selectedFormat === 'custom' && parseResult?.csvMatrix"
        :matrix="parseResult.csvMatrix"
        :target="target"
        :model-value="customMapping"
        @update:model-value="onCustomMappingChange"
      />
    </div>

    <!-- Step 1: 核对与去重 -->
    <div v-else-if="activeStep === 1" class="wizard-panel">
      <BillImportPreviewTable
        :target="target"
        :parsed-rows="parseResult?.rows ?? []"
        :preview="previewResult"
        :loading="previewLoading"
        :assets="assets"
        :categories="targetCategories"
        :default-asset-id="defaultAssetId"
        :default-category-id="defaultCategoryId"
        :skip-duplicates="skipDuplicates"
        :row-overrides="rowOverrides"
        @update:default-asset-id="onDefaultAssetChange"
        @update:default-category-id="onDefaultCategoryChange"
        @update:skip-duplicates="skipDuplicates = $event"
        @override-row="onRowOverride"
        @refresh-preview="runPreview"
      />
    </div>

    <!-- Step 2: 导入结果 -->
    <div v-else class="wizard-panel">
      <div v-if="commitResult" class="result-card">
        <el-icon class="result-icon"><SuccessFilled /></el-icon>
        <div class="result-stats">
          <div class="result-title">账单导入完成</div>
          <div class="result-line">
            成功导入 <strong>{{ commitResult.imported }}</strong> 条 · 重复跳过
            <strong>{{ commitResult.skipped_duplicates }}</strong> 条 · 规则自动分类
            <strong>{{ commitResult.matched_rules }}</strong> 条 · 失败
            <strong>{{ commitResult.errors }}</strong> 条
          </div>
          <pre v-if="commitResult.errors_detail" class="result-errors">{{
            commitResult.errors_detail
          }}</pre>
        </div>
      </div>
    </div>

    <template #footer>
      <div class="dialog-footer">
        <el-button class="cancel-btn" @click="closeDialog">
          {{ activeStep === 2 ? '完成' : '取消' }}
        </el-button>
        <el-button v-if="activeStep === 1" @click="activeStep = 0">上一步</el-button>
        <el-button
          v-if="activeStep === 0"
          type="primary"
          class="save-btn"
          :disabled="!canGoPreview"
          @click="goPreviewStep"
        >
          下一步：核对与去重
        </el-button>
        <el-button
          v-if="activeStep === 1"
          type="primary"
          class="save-btn"
          :loading="committing"
          :disabled="!canCommit"
          @click="handleCommit"
        >
          确认导入 ({{ previewResult?.ready_count ?? 0 }} 条)
        </el-button>
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { SuccessFilled, UploadFilled } from '@element-plus/icons-vue'
import { assetsApi } from '@/api/assets'
import {
  billImportApi,
  type BillImportCommitResult,
  type BillImportPreviewResult,
  type BillImportRowInput,
  type BillImportTarget,
} from '@/api/billImport'
import { useCategoryStore } from '@/stores/category'
import type { Asset } from '@/types'
import {
  IMPORT_FORMAT_OPTIONS,
  inferDefaultMapping,
  parseBillBuffer,
  type BillParseResult,
  type CustomColumnMapping,
  type ImportFormatId,
} from '@/utils/importers'
import type { UploadFile } from 'element-plus'
import { extractErrorMessage } from '@/utils/error-i18n'
import CustomColumnMapper from './CustomColumnMapper.vue'
import BillImportPreviewTable, { type RowOverride } from './BillImportPreviewTable.vue'

const props = defineProps<{
  visible: boolean
  target: BillImportTarget
}>()

const emit = defineEmits<{
  'update:visible': [v: boolean]
  imported: []
}>()

const categoryStore = useCategoryStore()
const uploadRef = ref()
const activeStep = ref(0)
const fileBuffer = ref<ArrayBuffer | null>(null)
const fileName = ref('')
const selectedFormat = ref<ImportFormatId | undefined>(undefined)
const customMapping = ref<CustomColumnMapping>(inferDefaultMapping([], props.target))
const parseResult = ref<BillParseResult | null>(null)

const assets = ref<Asset[]>([])
const defaultAssetId = ref<number | undefined>(undefined)
const defaultCategoryId = ref<number | undefined>(undefined)
const skipDuplicates = ref(true)
const rowOverrides = ref<Record<number, RowOverride>>({})

const previewLoading = ref(false)
const previewResult = ref<BillImportPreviewResult | null>(null)
const committing = ref(false)
const commitResult = ref<BillImportCommitResult | null>(null)
let activeReader: FileReader | null = null

const dialogTitle = computed(() =>
  props.target === 'daily_expenses' ? '智能导入日常收支账单' : '智能导入投资交易 / 交割单',
)

const targetCategories = computed(() =>
  props.target === 'daily_expenses'
    ? categoryStore.incomeExpenseCategories
    : categoryStore.transactionCategories,
)

const canGoPreview = computed(() => (parseResult.value?.rows.length ?? 0) > 0)
const canCommit = computed(() => {
  if (!previewResult.value) return false
  return previewResult.value.ready_count > 0 || previewResult.value.duplicate_count > 0
})

async function loadRefs() {
  try {
    const [assetRes] = await Promise.allSettled([
      assetsApi.list({ page: 1, page_size: 500 }),
      categoryStore.loadCategories(),
    ])
    if (assetRes.status === 'fulfilled') {
      assets.value = assetRes.value.list ?? []
    }
  } catch (err) {
    console.warn('[SmartBillImportDialog] failed to load refs:', err)
  }
}

watch(
  () => props.visible,
  (val) => {
    if (val) {
      void loadRefs()
    }
  },
)

function resetState() {
  activeReader?.abort()
  activeReader = null
  activeStep.value = 0
  fileBuffer.value = null
  fileName.value = ''
  selectedFormat.value = undefined
  parseResult.value = null
  previewResult.value = null
  commitResult.value = null
  rowOverrides.value = {}
  defaultAssetId.value = undefined
  defaultCategoryId.value = undefined
  skipDuplicates.value = true
  uploadRef.value?.clearFiles()
}

function closeDialog() {
  const shouldNotify = (commitResult.value?.imported ?? 0) > 0
  resetState()
  emit('update:visible', false)
  if (shouldNotify) emit('imported')
}

function handleFileChange(raw: UploadFile) {
  activeReader?.abort()
  activeReader = null
  const file = raw?.raw as File | undefined
  if (!file) return
  fileName.value = file.name
  const reader = new FileReader()
  activeReader = reader
  reader.onload = (e) => {
    if (activeReader !== reader) return
    activeReader = null
    const buf = e.target?.result as ArrayBuffer | null
    if (!buf) return
    fileBuffer.value = buf
    selectedFormat.value = undefined
    const initial = parseBillBuffer(buf, file.name, props.target)
    selectedFormat.value = initial.format
    if (initial.csvMatrix) {
      customMapping.value = inferDefaultMapping(initial.csvMatrix, props.target)
    }
    parseResult.value =
      initial.format === 'custom'
        ? parseBillBuffer(buf, file.name, props.target, {
            formatOverride: 'custom',
            customMapping: customMapping.value,
          })
        : initial
    rowOverrides.value = {}
    previewResult.value = null
  }
  reader.onerror = () => {
    if (activeReader !== reader) return
    activeReader = null
    ElMessage.error('读取账单文件失败')
  }
  reader.readAsArrayBuffer(file)
}

function reparseBuffer() {
  if (!fileBuffer.value) return
  const buf = fileBuffer.value
  const res = parseBillBuffer(buf, fileName.value, props.target, {
    formatOverride: selectedFormat.value,
    customMapping: selectedFormat.value === 'custom' ? customMapping.value : undefined,
  })
  if (selectedFormat.value === 'custom' && res.csvMatrix && res.rows.length === 0) {
    customMapping.value = inferDefaultMapping(res.csvMatrix, props.target)
  }
  parseResult.value = res
  rowOverrides.value = {}
  previewResult.value = null
}

function onCustomMappingChange(next: CustomColumnMapping) {
  customMapping.value = next
  reparseBuffer()
}

function buildCommitRows(): BillImportRowInput[] {
  const rows = parseResult.value?.rows ?? []
  return rows.map((r) => {
    const ov = rowOverrides.value[r.row_index]
    return {
      row_index: r.row_index,
      date: r.date,
      amount: r.amount,
      currency: r.currency,
      type: r.type,
      source_type: r.source_type,
      asset_id: ov?.asset_id ?? r.asset_id,
      asset_name: ov?.asset_id ? undefined : r.asset_name,
      symbol: r.symbol,
      linked_asset_id: r.linked_asset_id,
      linked_asset_name: r.linked_asset_name,
      category_id: ov?.category_id ?? r.category_id,
      category_name: ov?.category_id ? undefined : r.category_name,
      price: r.price,
      quantity: r.quantity,
      fee: r.fee,
      counterparty: r.counterparty,
      note: r.note,
      external_id: r.external_id,
    }
  })
}

async function runPreview() {
  if (!parseResult.value || parseResult.value.rows.length === 0) return
  previewLoading.value = true
  try {
    previewResult.value = await billImportApi.previewDedup({
      target: props.target,
      source: parseResult.value.format,
      default_asset_id: defaultAssetId.value,
      default_category_id: defaultCategoryId.value,
      rows: buildCommitRows(),
    })
  } catch (err: unknown) {
    ElMessage.error(extractErrorMessage(err, '预览去重校验失败'))
  } finally {
    previewLoading.value = false
  }
}

async function goPreviewStep() {
  activeStep.value = 1
  await runPreview()
}

function onDefaultAssetChange(val: number | undefined) {
  defaultAssetId.value = val
  void runPreview()
}

function onDefaultCategoryChange(val: number | undefined) {
  defaultCategoryId.value = val
  void runPreview()
}

function onRowOverride(rowIndex: number, patch: RowOverride) {
  rowOverrides.value = { ...rowOverrides.value, [rowIndex]: patch }
  void runPreview()
}

async function handleCommit() {
  if (!parseResult.value) return
  committing.value = true
  try {
    const res = await billImportApi.commit({
      target: props.target,
      source: parseResult.value.format,
      default_asset_id: defaultAssetId.value,
      default_category_id: defaultCategoryId.value,
      skip_duplicates: skipDuplicates.value,
      rows: buildCommitRows(),
    })
    commitResult.value = res
    activeStep.value = 2
    if (res.imported > 0) {
      ElMessage.success(`成功导入 ${res.imported} 条记录`)
      emit('imported')
    }
  } catch (err: unknown) {
    ElMessage.error(extractErrorMessage(err, '提交导入失败'))
  } finally {
    committing.value = false
  }
}

onBeforeUnmount(() => {
  activeReader?.abort()
  activeReader = null
})
</script>

<style scoped>
.wizard-steps {
  margin-bottom: 16px;
}

.wizard-panel {
  min-height: 220px;
}

.import-upload {
  width: 100%;
}

.format-bar {
  margin-top: 12px;
  display: flex;
  flex-wrap: wrap;
  justify-content: space-between;
  align-items: center;
  gap: 8px;
}

.format-meta,
.format-selector {
  display: flex;
  align-items: center;
  gap: 8px;
}

.format-label {
  font-size: 12px;
  color: var(--mf-text-muted);
}

.result-card {
  display: flex;
  align-items: flex-start;
  gap: 12px;
  padding: 16px;
  border-radius: var(--mf-radius-md);
  border: 1px solid var(--mf-border);
}

.result-icon {
  font-size: 24px;
  color: var(--el-color-success);
  margin-top: 2px;
}

.result-title {
  font-size: 15px;
  font-weight: 600;
  margin-bottom: 6px;
}

.result-line {
  font-size: 13px;
  color: var(--mf-text-muted);
}

.result-errors {
  margin-top: 10px;
  padding: 8px;
  border-radius: 6px;
  background: rgba(245, 108, 108, 0.08);
  color: var(--el-color-danger);
  font-size: 12px;
  max-height: 160px;
  overflow: auto;
  white-space: pre-wrap;
}

.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 10px;
}
</style>
