<template>
  <el-dialog
    v-model="visible"
    :title="t('viewsMobileCore.mobileComponents.serverConfigDialog.title')"
    width="90%"
    class="server-config-dialog"
    :close-on-click-modal="!testing && !saving"
    :append-to-body="true"
    @open="handleOpen"
  >
    <div class="server-config-content">
      <p class="dialog-desc">
        {{ t('viewsMobileCore.mobileComponents.serverConfigDialog.desc') }}
      </p>

      <el-form label-position="top">
        <el-form-item :label="t('viewsMobileCore.mobileComponents.serverConfigDialog.urlLabel')">
          <el-input
            v-model="inputUrl"
            :placeholder="t('viewsMobileCore.mobileComponents.serverConfigDialog.urlPlaceholder')"
            clearable
            :disabled="testing || saving"
          >
            <template #prefix>
              <el-icon><Connection /></el-icon>
            </template>
          </el-input>
        </el-form-item>
      </el-form>

      <div class="dialog-tips">
        <div class="tip-item">
          {{ t('viewsMobileCore.mobileComponents.serverConfigDialog.tipLan') }}
        </div>
        <div class="tip-item">
          {{ t('viewsMobileCore.mobileComponents.serverConfigDialog.tipPublic') }}
        </div>
        <div class="tip-item">
          {{ t('viewsMobileCore.mobileComponents.serverConfigDialog.tipEmpty') }}
        </div>
      </div>

      <div
        v-if="testResult"
        class="test-result-box"
        :class="{ 'is-ok': testResult.ok, 'is-err': !testResult.ok }"
      >
        <el-icon class="test-icon">
          <component :is="testResult.ok ? SuccessFilled : CircleCloseFilled" />
        </el-icon>
        <div class="test-msg">{{ testResult.message }}</div>
      </div>
    </div>

    <template #footer>
      <div class="dialog-footer-actions">
        <el-button :loading="testing" :disabled="saving" @click="handleTest">{{
          t('viewsMobileCore.mobileComponents.serverConfigDialog.testBtn')
        }}</el-button>
        <el-button
          v-if="isCustom"
          type="info"
          plain
          :disabled="testing || saving"
          @click="handleReset"
        >
          {{ t('viewsMobileCore.mobileComponents.serverConfigDialog.resetBtn') }}
        </el-button>
        <el-button type="primary" :loading="saving" :disabled="testing" @click="handleSave">
          {{ t('viewsMobileCore.mobileComponents.serverConfigDialog.saveBtn') }}
        </el-button>
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { ref, computed, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { Connection, SuccessFilled, CircleCloseFilled } from '@element-plus/icons-vue'
import { useI18n } from '@/composables/useI18n'
import { useSyncStore } from '@/stores/sync'
import { useServerUrl, type ServerConnectionTestResult } from '@/composables/useServerUrl'

const { t } = useI18n()
const sync = useSyncStore()

const props = defineProps<{
  modelValue: boolean
}>()

const emit = defineEmits<{
  (e: 'update:modelValue', val: boolean): void
  (e: 'saved', newUrl: string): void
}>()

const visible = computed({
  get: () => props.modelValue,
  set: (val: boolean) => emit('update:modelValue', val),
})

const {
  serverUrl,
  isCustom,
  setUrl,
  resetUrl,
  testConnection,
  isValidServerUrl,
  normalizeServerUrl,
} = useServerUrl()

const inputUrl = ref('')
const testing = ref(false)
const saving = ref(false)
const testResult = ref<ServerConnectionTestResult | null>(null)

function handleOpen() {
  inputUrl.value = serverUrl.value
  testResult.value = null
}

watch(
  () => props.modelValue,
  (open) => {
    if (open) {
      handleOpen()
    }
  },
)

async function handleTest() {
  const target = inputUrl.value.trim()
  if (target && !isValidServerUrl(target)) {
    ElMessage.warning(t('viewsMobileCore.mobileComponents.serverConfigDialog.invalidUrl'))
    return
  }

  testing.value = true
  testResult.value = null
  try {
    const res = await testConnection(target)
    testResult.value = res
    if (res.ok) {
      ElMessage.success(res.message)
    } else {
      ElMessage.error(res.message)
    }
  } finally {
    testing.value = false
  }
}

async function confirmPendingSyncIfNeeded(serverChanged: boolean): Promise<boolean> {
  if (!serverChanged || sync.pendingCount <= 0) return true
  try {
    await ElMessageBox.confirm(
      t('viewsMobileCore.settings.unsyncedSaveConfirm', { count: sync.pendingCount }),
      t('viewsMobileCore.settings.confirmTitle'),
      {
        confirmButtonText: t('viewsMobileCore.settings.continueSaveBtn'),
        cancelButtonText: t('viewsMobileCore.settings.cancelBtn'),
        type: 'warning',
      },
    )
    return true
  } catch {
    return false
  }
}

async function handleSave() {
  const target = inputUrl.value.trim()
  if (target && !isValidServerUrl(target)) {
    ElMessage.warning(t('viewsMobileCore.mobileComponents.serverConfigDialog.invalidUrlExample'))
    return
  }

  const normalized = normalizeServerUrl(target)
  const serverChanged = normalized !== serverUrl.value
  if (!(await confirmPendingSyncIfNeeded(serverChanged))) return

  saving.value = true
  try {
    setUrl(normalized)
    ElMessage.success(t('viewsMobileCore.mobileComponents.serverConfigDialog.savedSuccess'))
    emit('saved', normalized)
    visible.value = false
  } finally {
    saving.value = false
  }
}

async function handleReset() {
  if (!(await confirmPendingSyncIfNeeded(Boolean(serverUrl.value)))) return
  resetUrl()
  inputUrl.value = ''
  testResult.value = null
  ElMessage.info(t('viewsMobileCore.mobileComponents.serverConfigDialog.resetInfo'))
  emit('saved', '')
  visible.value = false
}
</script>

<style scoped>
:deep(.server-config-dialog) {
  border-radius: 16px;
  max-width: 440px;
}

.server-config-content {
  display: flex;
  flex-direction: column;
  gap: 12px;
}

.dialog-desc {
  font-size: 13px;
  color: var(--mf-text-muted);
  line-height: 1.5;
  margin: 0;
}

.dialog-tips {
  background: var(--mf-surface-muted);
  border-radius: 8px;
  padding: 10px 12px;
  display: flex;
  flex-direction: column;
  gap: 4px;
}

.tip-item {
  font-size: 12px;
  color: var(--mf-text-muted);
  font-family: monospace;
}

.test-result-box {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 8px 12px;
  border-radius: 8px;
  font-size: 13px;
  margin-top: 4px;
}

.test-result-box.is-ok {
  background: var(--mf-success-light);
  border: 1px solid var(--mf-success-border);
  color: var(--mf-success);
}

.test-result-box.is-err {
  background: var(--mf-danger-light);
  border: 1px solid var(--mf-danger-border);
  color: var(--mf-danger);
}

.test-icon {
  font-size: 16px;
  flex-shrink: 0;
}

.test-msg {
  flex: 1;
  word-break: break-all;
}

.dialog-footer-actions {
  display: flex;
  justify-content: flex-end;
  gap: 8px;
  flex-wrap: wrap;
}
</style>
