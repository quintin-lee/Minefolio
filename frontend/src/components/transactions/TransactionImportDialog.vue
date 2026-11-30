<template>
  <el-dialog
    :model-value="visible"
    title="导入交易记录 (CSV)"
    width="520px"
    class="premium-dialog"
    :show-close="false"
    @update:model-value="emit('update:visible', $event)"
  >
    <div class="import-dialog-content">
      <p class="import-hint">
        CSV 格式：日期, 资产名称, 分类名称, 交易类型, 来源类型, 金额, 单价(可选), 数量(可选), 币种,
        关联资产(可选), 备注(可选)<br />
        <span class="muted-text"
          >示例：2024-01-15, 现金账户, 餐饮美食, buy, expense, 1000, 10.50, 95.24, CNY, —,
          股票买入</span
        >
      </p>
      <el-upload
        ref="uploadRef"
        action=""
        :auto-upload="false"
        :limit="1"
        accept=".csv"
        drag
        class="import-upload"
        @change="handleFileChange"
      >
        <el-icon class="el-icon--upload"><UploadFilled /></el-icon>
        <div class="el-upload__text">拖拽文件到此处，或 <em>点击选择</em></div>
        <template #tip>
          <div class="el-upload__tip">仅支持 .csv 文件，UTF-8 编码</div>
        </template>
      </el-upload>
      <div v-if="importTask.running.value" class="import-progress-box">
        <el-progress :percentage="importTask.progress.value" :stroke-width="6" />
        <div class="muted-text" style="margin-top: 6px; font-size: 12px">
          {{ importTask.message.value || '正在导入交易记录...' }}
        </div>
      </div>
      <div v-if="importResult" class="import-result" :class="importResult.ok ? 'success' : 'error'">
        <el-icon><SuccessFilled /></el-icon>
        <span>成功导入 {{ importResult.imported }} 条，失败 {{ importResult.errors }} 条</span>
        <span v-if="importResult.errors_detail" class="import-errors">{{
          importResult.errors_detail
        }}</span>
      </div>
    </div>
    <template #footer>
      <div class="dialog-footer">
        <el-button class="cancel-btn" @click="closeImportDialog">关闭</el-button>
        <el-button
          type="primary"
          class="save-btn"
          :loading="importing"
          :disabled="!importText"
          @click="handleImport"
          >开始导入</el-button
        >
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { onUnmounted, ref } from 'vue'
import { ElMessage } from 'element-plus'
import { SuccessFilled, UploadFilled } from '@element-plus/icons-vue'
import { transactionsApi } from '@/api/transactions'
import { useAsyncTaskProgress } from '@/composables/useAsyncTaskProgress'

defineProps<{
  visible: boolean
}>()

const emit = defineEmits<{
  'update:visible': [v: boolean]
  imported: []
}>()

const uploadRef = ref()
const importFile = ref<File | null>(null)
const importText = ref<string | null>(null)
const importResult = ref<{
  imported: number
  errors: number
  errors_detail?: string
  ok: boolean
} | null>(null)
const importing = ref(false)
let activeImportReader: FileReader | null = null
const importTask = useAsyncTaskProgress()

function closeImportDialog() {
  importTask.cancel()
  emit('update:visible', false)
  importResult.value = null
  importFile.value = null
  importText.value = null
  uploadRef.value?.clearFiles()
}

function handleFileChange(raw: any) {
  activeImportReader?.abort()
  activeImportReader = null
  const file = raw.raw ?? null
  importFile.value = file
  importText.value = null
  importResult.value = null
  if (file) {
    const reader = new FileReader()
    activeImportReader = reader
    reader.onload = (e) => {
      if (activeImportReader !== reader) return
      activeImportReader = null
      importText.value = e.target?.result as string
    }
    reader.onerror = () => {
      if (activeImportReader !== reader) return
      activeImportReader = null
      ElMessage.error('读取 CSV 文件失败')
    }
    reader.readAsText(file, 'UTF-8')
  }
}

async function handleImport() {
  if (!importText.value) return
  importing.value = true
  importResult.value = null
  try {
    const text = importText.value
    const res = await importTask.run(
      (opts) => transactionsApi.importCsv(text, opts),
      '正在上传并解析交易 CSV...',
    )
    importResult.value = {
      imported: res.imported,
      errors: res.errors,
      errors_detail: res.errors_detail,
      ok: true,
    }
    if (res.errors === 0) {
      ElMessage.success(`成功导入 ${res.imported} 条记录`)
      emit('update:visible', false)
      importFile.value = null
      importText.value = null
      importResult.value = null
      uploadRef.value?.clearFiles()
      emit('imported')
    }
  } catch (err: any) {
    if (importTask.isCancelledError(err)) return
    importResult.value = {
      imported: 0,
      errors: 1,
      errors_detail: err?.message || '导入失败',
      ok: false,
    }
  } finally {
    importing.value = false
  }
}

onUnmounted(() => {
  activeImportReader?.abort()
  activeImportReader = null
})
</script>

<style scoped>
.muted-text {
  color: var(--mf-text-muted);
}

.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 12px;
}

.import-dialog-content {
  padding: 8px 0;
}

.import-hint {
  margin: 0 0 16px;
  font-size: 13px;
  color: var(--mf-text-muted);
  line-height: 1.6;
}

.import-upload {
  width: 100%;
}

.import-upload :deep(.el-upload-dragger) {
  padding: 28px 0;
  border-radius: var(--mf-radius-md);
  border: 1px dashed var(--mf-border);
  background: var(--mf-background);
}

.import-upload :deep(.el-upload-dragger:hover) {
  border-color: var(--mf-primary);
}

.import-upload :deep(.el-icon--upload) {
  font-size: 40px;
  color: var(--mf-primary);
  margin-bottom: 12px;
}

.import-result {
  margin-top: 16px;
  padding: 12px 16px;
  border-radius: var(--mf-radius-md);
  font-size: 13px;
  display: flex;
  flex-direction: column;
  gap: 4px;
}
.import-result.success {
  background: var(--mf-success-light);
  border: 1px solid var(--mf-success-border);
  color: var(--mf-success);
}
.import-result.error {
  background: var(--mf-danger-light);
  border: 1px solid var(--mf-danger-border);
  color: var(--mf-danger);
}
.import-result .el-icon {
  font-size: 16px;
}
.import-errors {
  font-size: 12px;
  color: var(--mf-danger);
  white-space: pre-wrap;
  word-break: break-all;
}
</style>
