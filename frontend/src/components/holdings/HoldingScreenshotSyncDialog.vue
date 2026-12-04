<template>
  <el-dialog
    :model-value="visible"
    title="持仓截图同步与对账"
    :width="isMobile ? '96%' : '980px'"
    :close-on-click-modal="false"
    @update:model-value="onDialogVisibleChange"
  >
    <!-- Step 1: 上传截图与选择账户 -->
    <div v-if="step === 'upload'" class="wizard-step">
      <div class="form-row">
        <div class="form-field">
          <label class="field-label">目标平台账户</label>
          <el-select
            v-model="selectedAccountId"
            placeholder="选择持仓所属平台账户"
            style="width: 100%"
          >
            <el-option v-for="acc in accounts" :key="acc.id" :value="acc.id" :label="acc.name" />
          </el-select>
          <div class="quick-presets">
            <span class="preset-hint">快速创建：</span>
            <button
              v-for="preset in ACCOUNT_PRESETS"
              :key="preset.name"
              type="button"
              class="preset-btn"
              :disabled="creatingAccount"
              @click="quickCreateAccount(preset)"
            >
              + {{ preset.name }}
            </button>
          </div>
        </div>
        <div class="form-field" style="max-width: 220px">
          <label class="field-label">平台线索（可选）</label>
          <el-select v-model="platformHint" style="width: 100%">
            <el-option value="auto" label="自动识别" />
            <el-option value="alipay" label="支付宝 / 蚂蚁财富" />
            <el-option value="tiantian" label="天天基金" />
            <el-option value="eastmoney" label="东方财富" />
            <el-option value="wechat" label="微信理财通" />
            <el-option value="bank" label="银行卡 / 银行理财" />
          </el-select>
        </div>
      </div>

      <el-upload
        action=""
        :auto-upload="false"
        :show-file-list="false"
        multiple
        accept="image/png,image/jpeg,image/webp,image/gif"
        drag
        class="upload-zone"
        @change="onFileSelect"
      >
        <div class="upload-text">
          拖拽或点击选择 1~5 张持仓截图<br />
          <span class="muted">支持桌面端 Ctrl+V / Cmd+V 直接粘贴截图，自动本地压缩后识别</span>
        </div>
      </el-upload>

      <div v-if="images.length > 0" class="thumb-strip">
        <div v-for="(img, idx) in images" :key="idx" class="thumb-item">
          <img :src="img" alt="持仓截图预览" />
          <button type="button" class="thumb-remove" @click="removeImage(idx)">×</button>
        </div>
      </div>
    </div>

    <!-- Step 2: 识别进度 -->
    <div v-else-if="step === 'scanning'" class="wizard-step scanning-box">
      <el-progress :percentage="scanTask.progress.value" :stroke-width="8" />
      <p class="scanning-msg">
        {{ scanTask.message.value || '正在调用多模态视觉模型解析持仓...' }}
      </p>
      <el-button size="small" @click="cancelScan">取消识别</el-button>
    </div>

    <!-- Step 3: 对账单核对与提交 -->
    <div v-else-if="step === 'review' && scanResult" class="wizard-step">
      <div class="review-header">
        <div class="review-meta">
          <span
            >识别平台：<b>{{ scanResult.detected_platform }}</b></span
          >
          <label class="date-label">
            对账日期：
            <el-date-picker
              v-model="snapshotDate"
              type="date"
              value-format="YYYY-MM-DD"
              size="small"
              style="width: 140px"
            />
          </label>
        </div>
        <div v-if="scanResult.warnings.length > 0" class="review-warnings">
          <span v-for="(w, i) in scanResult.warnings" :key="i" class="warning-pill">{{ w }}</span>
        </div>
      </div>

      <HoldingReconcileTable
        :items="editableItems"
        :categories="flatAssetCategories"
        :is-mobile="isMobile"
        @update:items="editableItems = $event"
      />
    </div>

    <template #footer>
      <div class="dialog-footer">
        <el-button @click="closeDialog">关闭</el-button>
        <el-button v-if="step === 'review'" @click="step = 'upload'"> 重新上传 </el-button>
        <el-button
          v-if="step === 'upload'"
          type="primary"
          :disabled="images.length === 0"
          @click="startScan"
        >
          开始 AI 识图对账
        </el-button>
        <el-button
          v-if="step === 'review'"
          type="primary"
          :loading="committing"
          :disabled="selectedCommitCount === 0"
          @click="submitCommit"
        >
          确认同步 ({{ selectedCommitCount }} 项)
        </el-button>
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import { accountsApi } from '@/api/accounts'
import { holdingImportApi, type HoldingScanItem, type HoldingScanResult } from '@/api/holdingImport'
import { useAsyncTaskProgress } from '@/composables/useAsyncTaskProgress'
import { useCategoryStore } from '@/stores/category'
import type { Account, Category } from '@/types'
import { localToday } from '@/utils/format'
import { compressImageToDataUrl } from '@/utils/imageCompress'
import HoldingReconcileTable from './HoldingReconcileTable.vue'

const ACCOUNT_PRESETS = [
  { name: '支付宝', institution: 'platform' },
  { name: '天天基金', institution: 'fund_platform' },
  { name: '东方财富', institution: 'broker' },
  { name: '微信理财通', institution: 'platform' },
  { name: '银行卡', institution: 'bank_card' },
]

const props = withDefaults(
  defineProps<{
    visible: boolean
    isMobile?: boolean
  }>(),
  { isMobile: false },
)

const emit = defineEmits<{
  'update:visible': [v: boolean]
  committed: []
}>()

const categoryStore = useCategoryStore()
const scanTask = useAsyncTaskProgress()

const step = ref<'upload' | 'scanning' | 'review'>('upload')
const accounts = ref<Account[]>([])
const selectedAccountId = ref<number | undefined>(undefined)
const platformHint = ref('auto')
const images = ref<string[]>([])
const creatingAccount = ref(false)
const committing = ref(false)
const scanResult = ref<HoldingScanResult | null>(null)
const editableItems = ref<HoldingScanItem[]>([])
const snapshotDate = ref(localToday())

const flatAssetCategories = computed<Category[]>(() => {
  const out: Category[] = []
  const visit = (nodes: Category[]) => {
    for (const n of nodes) {
      out.push(n)
      if (Array.isArray(n.children) && n.children.length > 0) {
        visit(n.children)
      }
    }
  }
  visit(categoryStore.assetCategories)
  return out
})

const selectedCommitCount = computed(
  () => editableItems.value.filter((x) => x.selected && x.action !== 'unchanged').length,
)

async function loadMetadata() {
  try {
    const [accRes] = await Promise.allSettled([
      accountsApi.list({ page: 1, page_size: 200 }),
      categoryStore.loadCategories('asset'),
    ])
    if (accRes.status === 'fulfilled') {
      accounts.value = accRes.value.list ?? []
      const firstAcc = accounts.value[0]
      if (!selectedAccountId.value && firstAcc) {
        selectedAccountId.value = firstAcc.id
      }
    }
  } catch (err) {
    console.error('[HoldingScreenshotSyncDialog] loadMetadata failed:', err)
  }
}

onMounted(() => {
  void loadMetadata()
  if (typeof window !== 'undefined') {
    window.addEventListener('paste', handlePaste)
  }
})

onBeforeUnmount(() => {
  scanTask.cancel()
  if (typeof window !== 'undefined') {
    window.removeEventListener('paste', handlePaste)
  }
})

watch(
  () => props.visible,
  (v) => {
    if (v) {
      void loadMetadata()
    }
  },
)

async function appendFiles(files: File[]) {
  for (const file of files) {
    if (images.value.length >= 5) {
      ElMessage.warning('单次最多上传 5 张持仓截图')
      break
    }
    try {
      const dataUrl = await compressImageToDataUrl(file)
      images.value = [...images.value, dataUrl]
    } catch {
      ElMessage.error(`读取图片 ${file.name} 失败`)
    }
  }
}

function onFileSelect(raw: { raw?: File }) {
  if (raw?.raw) {
    void appendFiles([raw.raw])
  }
}

function handlePaste(e: ClipboardEvent) {
  if (!props.visible || step.value !== 'upload' || !e.clipboardData) return
  const files: File[] = []
  for (const item of Array.from(e.clipboardData.items)) {
    if (item.kind === 'file' && item.type.startsWith('image/')) {
      const f = item.getAsFile()
      if (f) files.push(f)
    }
  }
  if (files.length > 0) {
    e.preventDefault()
    void appendFiles(files)
  }
}

function removeImage(idx: number) {
  images.value = images.value.filter((_, i) => i !== idx)
}

async function quickCreateAccount(preset: { name: string; institution: string }) {
  const existing = accounts.value.find((a) => a.name === preset.name)
  if (existing) {
    selectedAccountId.value = existing.id
    return
  }
  creatingAccount.value = true
  try {
    const res = await accountsApi.create({
      name: preset.name,
      institution: preset.institution,
      currency: 'CNY',
    })
    await loadMetadata()
    if (res?.id) {
      selectedAccountId.value = res.id
    }
    ElMessage.success(`已创建账户「${preset.name}」`)
  } catch (err) {
    ElMessage.error(err instanceof Error ? err.message : '创建账户失败')
  } finally {
    creatingAccount.value = false
  }
}

async function startScan() {
  if (images.value.length === 0) return
  step.value = 'scanning'
  try {
    const result = await scanTask.run(
      (opts) =>
        holdingImportApi.scan(
          {
            images: images.value,
            account_id: selectedAccountId.value ?? 0,
            platform_hint: platformHint.value,
          },
          opts,
        ),
      '正在上传并解析持仓截图...',
    )
    scanResult.value = result
    editableItems.value = result.items ?? []
    snapshotDate.value = result.snapshot_date || localToday()
    step.value = 'review'
  } catch (err) {
    if (!scanTask.isCancelledError(err)) {
      ElMessage.error(err instanceof Error ? err.message : '持仓识别失败')
    }
    step.value = 'upload'
  }
}

function cancelScan() {
  scanTask.cancel()
  step.value = 'upload'
}

async function submitCommit() {
  if (!scanResult.value) return
  committing.value = true
  try {
    const res = await holdingImportApi.commit({
      batch_id: scanResult.value.batch_id,
      account_id: selectedAccountId.value ?? scanResult.value.account_id ?? 0,
      snapshot_date: snapshotDate.value || localToday(),
      items: editableItems.value.map((it) => ({
        index: it.index,
        selected: it.selected,
        action: it.action,
        matched_asset_id: it.matched_asset_id,
        category_id: it.category_id,
        name: it.raw_name,
        symbol: it.symbol,
        quote_source: it.quote_source,
        asset_type: it.asset_type,
        currency: it.currency,
        target_quantity: it.target_quantity,
        target_cost_basis: it.target_cost_basis,
        target_market_value: it.target_market_value,
        latest_nav: it.latest_nav,
      })),
    })
    ElMessage.success(
      `同步完成：新建 ${res.created} 项，校准 ${res.reconciled} 项，现金更新 ${res.updated_cash} 项`,
    )
    emit('committed')
    closeDialog()
  } catch (err) {
    ElMessage.error(err instanceof Error ? err.message : '提交持仓校准失败')
  } finally {
    committing.value = false
  }
}

function resetWizard() {
  scanTask.cancel()
  step.value = 'upload'
  images.value = []
  scanResult.value = null
  editableItems.value = []
  snapshotDate.value = localToday()
}

function closeDialog() {
  resetWizard()
  emit('update:visible', false)
}

function onDialogVisibleChange(val: boolean) {
  if (!val) {
    closeDialog()
  } else {
    emit('update:visible', true)
  }
}
</script>

<style scoped>
.wizard-step {
  display: flex;
  flex-direction: column;
  gap: 14px;
}
.form-row {
  display: flex;
  gap: 12px;
  flex-wrap: wrap;
}
.form-field {
  flex: 1;
  min-width: 220px;
  display: flex;
  flex-direction: column;
  gap: 6px;
}
.field-label {
  font-size: 12px;
  font-weight: 600;
}
.quick-presets {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  align-items: center;
}
.preset-hint,
.muted {
  font-size: 12px;
  color: var(--el-text-color-secondary);
}
.preset-btn {
  border: 1px dashed var(--el-border-color);
  background: transparent;
  border-radius: 999px;
  padding: 2px 10px;
  font-size: 12px;
  cursor: pointer;
}
.preset-btn:hover {
  border-color: var(--el-color-primary);
  color: var(--el-color-primary);
}
.thumb-strip {
  display: flex;
  gap: 10px;
  flex-wrap: wrap;
}
.thumb-item {
  position: relative;
  width: 84px;
  height: 84px;
  border-radius: 8px;
  overflow: hidden;
  border: 1px solid var(--el-border-color);
}
.thumb-item img {
  width: 100%;
  height: 100%;
  object-fit: cover;
}
.thumb-remove {
  position: absolute;
  top: 2px;
  right: 2px;
  width: 20px;
  height: 20px;
  border-radius: 50%;
  border: none;
  background: rgba(0, 0, 0, 0.6);
  color: #fff;
  cursor: pointer;
}
.scanning-box {
  padding: 28px 16px;
  align-items: center;
  text-align: center;
}
.scanning-msg {
  font-size: 13px;
  color: var(--el-text-color-secondary);
}
.review-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
}
.review-meta {
  display: flex;
  align-items: center;
  gap: 16px;
  flex-wrap: wrap;
  font-size: 13px;
}
.review-warnings {
  display: flex;
  gap: 6px;
  flex-wrap: wrap;
}
.warning-pill {
  font-size: 12px;
  padding: 2px 8px;
  border-radius: 999px;
  background: var(--mf-warning-light);
  color: var(--mf-warning);
}
.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 8px;
}
</style>
