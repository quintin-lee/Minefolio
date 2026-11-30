<template>
  <el-dialog
    :model-value="visible"
    title="导入收支记录 (CSV)"
    width="520px"
    class="premium-dialog"
    :show-close="false"
    @update:model-value="emit('update:visible', $event)"
  >
    <div class="import-dialog-content">
      <p class="import-hint">
        CSV 格式：日期, 资产名称, 分类名称, 类型(expense/income), 金额, 币种(可选), 备注(可选)<br />
        <span class="muted-text">示例：2024-01-15, 现金账户, 餐饮美食, expense, 50, CNY, 午餐</span>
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
        <template #tip><div class="el-upload__tip">仅支持 .csv 文件，UTF-8 编码</div></template>
      </el-upload>
      <div v-if="importTask.running.value" class="import-progress-box">
        <el-progress :percentage="importTask.progress.value" :stroke-width="6" />
        <div class="muted-text" style="margin-top: 6px; font-size: 12px">
          {{ importTask.message.value || '正在导入日常收支...' }}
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
import { onBeforeUnmount, ref } from 'vue'
import { ElMessage } from 'element-plus'
import { SuccessFilled, UploadFilled } from '@element-plus/icons-vue'
import { dailyExpensesApi } from '@/api/daily_expenses'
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
      (opts) => dailyExpensesApi.importCsv(text, opts),
      '正在上传并解析收支 CSV...',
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

onBeforeUnmount(() => {
  activeImportReader?.abort()
  activeImportReader = null
})
</script>

<style scoped>
.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 12px;
}

.cancel-btn,
.save-btn {
  border-radius: var(--mf-radius-md);
  font-weight: 500;
}

.save-btn {
  padding: 8px 24px;
}
</style>
