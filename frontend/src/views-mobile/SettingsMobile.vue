<template>
  <div class="settings-mobile">
    <div class="page-header">
      <h2>{{ t('nav.settings') }}</h2>
    </div>

    <div class="theme-card">
      <div class="card-title">{{ t('viewsMobileCore.settings.themeTitle') }}</div>
      <p class="card-hint">{{ t('viewsMobileCore.settings.themeHint') }}</p>
      <div
        class="theme-options"
        role="radiogroup"
        :aria-label="t('viewsMobileCore.settings.themeTitle')"
      >
        <button
          v-for="opt in themeOptions"
          :key="opt.value"
          type="button"
          class="theme-option"
          :class="{ active: theme.mode === opt.value }"
          role="radio"
          :aria-checked="theme.mode === opt.value"
          @click="theme.setMode(opt.value)"
        >
          <el-icon :size="18" class="opt-icon"><component :is="opt.icon" /></el-icon>
          <span class="opt-label">{{ opt.label }}</span>
          <el-icon v-if="theme.mode === opt.value" :size="15" class="opt-check"><Select /></el-icon>
        </button>
      </div>
      <div class="theme-current">
        {{ t('viewsMobileCore.settings.themeCurrent', { label: resolvedLabel }) }}
      </div>
    </div>

    <div class="theme-card">
      <div class="card-title">{{ t('viewsMobileCore.settings.languageTitle') }}</div>
      <p class="card-hint">{{ t('viewsMobileCore.settings.languageHint') }}</p>
      <div
        class="theme-options"
        role="radiogroup"
        :aria-label="t('viewsMobileCore.settings.languageTitle')"
      >
        <button
          v-for="opt in languageOptions"
          :key="opt.value"
          type="button"
          class="theme-option"
          :class="{ active: locale === opt.value }"
          role="radio"
          :aria-checked="locale === opt.value"
          @click="setLocale(opt.value)"
        >
          <span class="opt-label">{{ opt.label }}</span>
          <el-icon v-if="locale === opt.value" :size="15" class="opt-check"><Select /></el-icon>
        </button>
      </div>
    </div>

    <!-- 服务端地址设置卡片 -->
    <div class="server-card">
      <div class="server-card-header">
        <div>
          <div class="card-title">{{ t('viewsMobileCore.settings.serverTitle') }}</div>
          <p class="card-hint">{{ t('viewsMobileCore.settings.serverHint') }}</p>
        </div>
        <el-tag :type="isCustom ? 'warning' : 'info'" size="small">
          {{
            isCustom
              ? t('viewsMobileCore.settings.tagCustom')
              : t('viewsMobileCore.settings.tagDefault')
          }}
        </el-tag>
      </div>

      <div class="server-input-row">
        <el-input
          v-model="inputUrl"
          :placeholder="t('viewsMobileCore.settings.serverPlaceholder')"
          clearable
          :disabled="testing || saving"
        >
          <template #prefix>
            <el-icon><Connection /></el-icon>
          </template>
        </el-input>
      </div>

      <div class="server-tips">
        <span>{{ t('viewsMobileCore.settings.serverTips') }}</span>
      </div>

      <div
        v-if="testResult"
        class="test-result-banner"
        :class="{ 'is-ok': testResult.ok, 'is-err': !testResult.ok }"
      >
        <el-icon class="test-banner-icon">
          <component :is="testResult.ok ? SuccessFilled : CircleCloseFilled" />
        </el-icon>
        <span class="test-banner-msg">{{ testResult.message }}</span>
      </div>

      <div class="server-actions">
        <el-button :loading="testing" @click="handleTest">
          {{ t('viewsMobileCore.settings.testConnectionBtn') }}
        </el-button>
        <el-button
          v-if="isCustom || inputUrl !== serverUrl"
          type="info"
          plain
          :disabled="testing || saving"
          @click="handleReset"
        >
          {{ t('viewsMobileCore.settings.resetDefaultBtn') }}
        </el-button>
        <el-button type="primary" :loading="saving" :disabled="testing" @click="handleSave">
          {{ t('viewsMobileCore.settings.saveSettingsBtn') }}
        </el-button>
      </div>
    </div>

    <div class="display-card">
      <div class="card-title">{{ t('viewsMobileCore.settings.displayTitle') }}</div>
      <p class="card-hint">{{ t('viewsMobileCore.settings.displayHint') }}</p>
      <div class="display-row">
        <span class="display-label">{{ t('viewsMobileCore.settings.showAmountLabel') }}</span>
        <el-switch
          :model-value="displaySettings.showAmount"
          @change="(val) => displaySettings.set(Boolean(val))"
        />
      </div>
      <div class="display-row">
        <span class="display-label">{{ t('viewsMobileCore.settings.priceDirectionLabel') }}</span>
        <div
          class="mobile-segmented"
          role="radiogroup"
          :aria-label="t('viewsMobileCore.settings.priceDirectionLabel')"
        >
          <button
            type="button"
            class="segmented-item"
            :class="{ active: displaySettings.priceDirection === 'red-up' }"
            role="radio"
            :aria-checked="displaySettings.priceDirection === 'red-up'"
            @click="displaySettings.setPriceDirection('red-up')"
          >
            {{ t('viewsMobileCore.settings.priceDirectionRedUp') }}
          </button>
          <button
            type="button"
            class="segmented-item"
            :class="{ active: displaySettings.priceDirection === 'green-up' }"
            role="radio"
            :aria-checked="displaySettings.priceDirection === 'green-up'"
            @click="displaySettings.setPriceDirection('green-up')"
          >
            {{ t('viewsMobileCore.settings.priceDirectionGreenUp') }}
          </button>
        </div>
      </div>
      <p class="card-hint">{{ t('viewsMobileCore.settings.priceDirectionHint') }}</p>
    </div>

    <div v-if="isNativeApp" class="display-card">
      <div class="card-title">{{ t('viewsMobileCore.settings.biometricTitle') }}</div>
      <p class="card-hint">{{ t('viewsMobileCore.settings.biometricHint') }}</p>
      <div class="display-row">
        <span class="display-label">{{ t('viewsMobileCore.settings.biometricSwitchLabel') }}</span>
        <el-switch
          :model-value="auth.biometricEnabled"
          :loading="biometricLoading"
          :disabled="!biometricSupported && !auth.biometricEnabled"
          @change="handleBiometricToggle"
        />
      </div>
      <p v-if="!biometricSupported" class="card-hint">
        {{ t('viewsMobileCore.settings.biometricUnsupported') }}
      </p>
    </div>

    <div class="sync-status">
      <span
        >{{ t('viewsMobileCore.settings.pendingSync', { count: pending })
        }}<template v-if="syncConflicts.length">{{
          t('viewsMobileCore.settings.conflictSuffix', { count: syncConflicts.length })
        }}</template></span
      >
      <span>{{
        t('viewsMobileCore.settings.lastSync', {
          time: lastSync || t('viewsMobileCore.settings.neverSynced'),
        })
      }}</span>
      <el-button :loading="syncing" @click="syncNow">{{
        t('viewsMobileCore.settings.syncNowBtn')
      }}</el-button>
    </div>

    <div v-if="dbStatus.decryptFailed || dbStatus.quotaExceeded" class="sync-warning-banner">
      <div class="card-title">{{ t('viewsMobileCore.settings.localDbNoticeTitle') }}</div>
      <p class="card-hint">
        <template v-if="dbStatus.decryptFailed">{{
          t('viewsMobileCore.settings.localDbDecryptFailed')
        }}</template>
        <template v-else>{{ t('viewsMobileCore.settings.localDbQuotaExceeded') }}</template>
      </p>
    </div>

    <ImPendingActionsPanel compact :highlight-code="imConfirmCode" />

    <ConflictList
      :conflicts="syncConflicts"
      @retry="handleRetryConflict"
      @discard="handleDiscardConflict"
    />
    <div class="action-buttons-group">
      <el-button class="full-width-btn" @click="goMarket">{{
        t('viewsMobileCore.settings.goMarketBtn')
      }}</el-button>
      <el-button class="full-width-btn" @click="goNews">{{
        t('viewsMobileCore.settings.goNewsBtn')
      }}</el-button>
      <el-button class="full-width-btn" @click="goPlans">{{
        t('viewsMobileCore.settings.goPlansBtn')
      }}</el-button>
      <el-button class="full-width-btn" @click="exportCsv">{{
        t('viewsMobileCore.settings.exportCsvBtn')
      }}</el-button>
      <el-button class="full-width-btn" @click="goCategories">{{
        t('viewsMobileCore.settings.goCategoriesBtn')
      }}</el-button>
      <el-button class="full-width-btn danger-btn" @click="logout">{{
        t('viewsMobileCore.settings.logoutBtn')
      }}</el-button>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, computed, watch, onMounted, onBeforeUnmount } from 'vue'
import { useRouter } from 'vue-router'
import {
  Monitor,
  Moon,
  Select,
  Sunny,
  Connection,
  SuccessFilled,
  CircleCloseFilled,
} from '@element-plus/icons-vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { useThemeStore, type ThemeMode } from '@/stores/theme'
import { useDisplaySettingsStore } from '@/stores/display-settings'
import { useSyncStore } from '@/stores/sync'
import { useAuthStore } from '@/stores/auth'
import { getLocalDbStatus } from '@/db/local'
import { dailyExpensesApi } from '@/api/daily_expenses'
import ConflictList from '@/components/mobile/ConflictList.vue'
import ImPendingActionsPanel from '@/components/settings/ImPendingActionsPanel.vue'
import { useServerUrl, type ServerConnectionTestResult } from '@/composables/useServerUrl'
import { useI18n, type AppLocale } from '@/composables/useI18n'
import { checkBiometricSupport, isNativeMobile } from '@/utils/biometric-auth'

const { t, locale, setLocale } = useI18n()
const router = useRouter()
const sync = useSyncStore()
const auth = useAuthStore()
const theme = useThemeStore()
const displaySettings = useDisplaySettingsStore()
const {
  serverUrl,
  isCustom,
  setUrl,
  resetUrl,
  testConnection,
  isValidServerUrl,
  normalizeServerUrl,
} = useServerUrl()

const inputUrl = ref(serverUrl.value)
const testing = ref(false)
const saving = ref(false)
const testResult = ref<ServerConnectionTestResult | null>(null)

watch(serverUrl, (val) => {
  inputUrl.value = val
})

const languageOptions = computed<{ value: AppLocale; label: string }[]>(() => [
  { value: 'zh-CN', label: t('viewsMobileCore.settings.languageZhCN') },
  { value: 'en-US', label: t('viewsMobileCore.settings.languageEnUS') },
])
const themeOptions = computed<{ value: ThemeMode; label: string; icon: typeof Moon }[]>(() => [
  { value: 'dark', label: t('viewsMobileCore.settings.themeDark'), icon: Moon },
  { value: 'light', label: t('viewsMobileCore.settings.themeLight'), icon: Sunny },
  { value: 'auto', label: t('viewsMobileCore.settings.themeAuto'), icon: Monitor },
])
const resolvedLabel = computed(() =>
  theme.resolvedTheme === 'dark'
    ? t('viewsMobileCore.settings.themeDarkShort')
    : t('viewsMobileCore.settings.themeLightShort'),
)

const pending = computed(() => sync.activePendingCount)
const syncConflicts = computed(() => sync.conflicts)
const lastSync = computed(() => sync.lastSyncAt)
const syncing = computed(() => sync.syncing)
const dbStatus = ref(getLocalDbStatus())
const isNativeApp = isNativeMobile()
const biometricSupported = ref(false)
const biometricLoading = ref(false)
const imConfirmCode = computed(() => {
  const q = router.currentRoute?.value?.query?.confirm
  return typeof q === 'string' ? q.trim().toUpperCase() : ''
})

function refreshDbStatus() {
  dbStatus.value = getLocalDbStatus()
}

async function handleBiometricToggle(val: string | number | boolean) {
  const next = Boolean(val)
  biometricLoading.value = true
  try {
    if (next) {
      await auth.enableBiometricLogin(t('viewsMobileCore.settings.biometricEnableReason'))
      ElMessage.success(t('viewsMobileCore.settings.biometricEnableSuccess'))
    } else {
      await auth.disableBiometricLogin()
      ElMessage.success(t('viewsMobileCore.settings.biometricDisableSuccess'))
    }
  } catch (err: unknown) {
    const code = (err as { code?: string })?.code
    if (code === 'userCancel' || code === 'systemCancel' || code === 'appCancel') {
      ElMessage.info(t('viewsMobileCore.login.biometricCancelled'))
      return
    }
    const msg =
      err instanceof Error ? err.message : t('viewsMobileCore.settings.biometricEnableFailed')
    ElMessage.error(msg || t('viewsMobileCore.settings.biometricEnableFailed'))
  } finally {
    biometricLoading.value = false
  }
}

onMounted(async () => {
  refreshDbStatus()
  window.addEventListener('minefolio:localdb-quota-exceeded', refreshDbStatus)
  if (isNativeApp) {
    const info = await checkBiometricSupport()
    biometricSupported.value = info.isAvailable
  }
})

onBeforeUnmount(() => {
  window.removeEventListener('minefolio:localdb-quota-exceeded', refreshDbStatus)
})

async function syncNow() {
  await sync.syncNow()
  // 校验/权限类永久失败的离线项已由引擎放弃入队，这里逐条提示用户
  for (const err of sync.pushErrors) ElMessage.error(err.message)
  if (sync.pushErrors.length > 0) sync.clearPushErrors()
  refreshDbStatus()
}
async function handleRetryConflict(id: number) {
  await sync.resolveConflictRetry(id)
}
function handleDiscardConflict(id: number) {
  sync.resolveConflictDiscard(id)
  ElMessage.info(t('viewsMobileCore.settings.conflictDiscardedInfo'))
}
function goMarket() {
  router.push('/m/market')
}
function goNews() {
  router.push('/m/news')
}
function goPlans() {
  router.push('/m/plans')
}
function goCategories() {
  router.push('/m/categories')
}

async function handleTest() {
  const target = inputUrl.value.trim()
  if (target && !isValidServerUrl(target)) {
    ElMessage.warning(t('viewsMobileCore.settings.invalidUrlWarning'))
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

async function handleSave() {
  const target = inputUrl.value.trim()
  if (target && !isValidServerUrl(target)) {
    ElMessage.warning(t('viewsMobileCore.settings.invalidUrlExampleWarning'))
    return
  }

  if (sync.pendingCount > 0) {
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
    } catch {
      return
    }
  }

  saving.value = true
  try {
    const normalized = normalizeServerUrl(target)
    const serverChanged = normalized !== serverUrl.value
    const hadSession = Boolean(auth.token)
    if (serverChanged && hadSession) {
      sync.abortInFlight?.()
      await auth.logout({ skipServer: true })
    }
    setUrl(normalized)
    inputUrl.value = normalized
    ElMessage.success(t('viewsMobileCore.settings.serverSavedSuccess'))
    if (serverChanged && hadSession) {
      await router.replace('/m/login')
    }
  } finally {
    saving.value = false
  }
}

async function handleReset() {
  const serverChanged = Boolean(serverUrl.value)
  if (serverChanged && sync.pendingCount > 0) {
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
    } catch {
      return
    }
  }
  const hadSession = Boolean(auth.token)
  if (serverChanged && hadSession) {
    sync.abortInFlight?.()
    await auth.logout({ skipServer: true })
  }
  resetUrl()
  inputUrl.value = ''
  testResult.value = null
  ElMessage.info(t('viewsMobileCore.settings.serverResetInfo'))
  if (serverChanged && hadSession) {
    await router.replace('/m/login')
  }
}

async function exportCsv() {
  try {
    const blob = await dailyExpensesApi.exportCsv()
    const fileName = 'daily_expenses.csv'
    if (
      isNativeApp &&
      typeof File !== 'undefined' &&
      typeof navigator !== 'undefined' &&
      typeof navigator.share === 'function' &&
      typeof navigator.canShare === 'function'
    ) {
      const file = new File([blob], fileName, { type: 'text/csv;charset=utf-8' })
      if (navigator.canShare({ files: [file] })) {
        await navigator.share({ files: [file], title: fileName })
        return
      }
      ElMessage.warning(t('viewsMobileCore.settings.exportCsvUnsupported'))
      return
    }
    const url = URL.createObjectURL(blob)
    const a = document.createElement('a')
    a.href = url
    a.download = fileName
    a.click()
    URL.revokeObjectURL(url)
  } catch (err: unknown) {
    if ((err as { name?: string })?.name === 'AbortError') return
    ElMessage.error(t('viewsMobileCore.settings.exportCsvFailed'))
  }
}
async function logout() {
  try {
    await ElMessageBox.confirm(
      t('viewsMobileCore.settings.logoutConfirmMessage'),
      t('viewsMobileCore.settings.logoutConfirmTitle'),
      {
        type: 'warning',
        confirmButtonText: t('viewsMobileCore.settings.logoutConfirmBtn'),
        cancelButtonText: t('viewsMobileCore.settings.cancelBtn'),
      },
    )
    await auth.logout()
    router.replace('/m/login')
  } catch {
    // ignore
  }
}
</script>

<style scoped>
.display-card {
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 16px;
  display: flex;
  flex-direction: column;
  gap: 8px;
}
.display-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
}
.display-label {
  font-size: 14px;
  color: var(--mf-text-regular);
}

.sync-status {
  display: flex;
  flex-direction: column;
  gap: 8px;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 16px;
  margin-bottom: 12px;
}
.settings-mobile > * {
  margin-bottom: 12px;
}

.server-card {
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 16px;
  display: flex;
  flex-direction: column;
  gap: 10px;
}
.server-card-header {
  display: flex;
  justify-content: space-between;
  align-items: flex-start;
}
.server-tips {
  font-size: 11px;
  color: var(--mf-text-muted);
}
.test-result-banner {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 8px 12px;
  border-radius: 8px;
  font-size: 13px;
}
.test-result-banner.is-ok {
  background: var(--mf-success-light);
  border: 1px solid var(--mf-success-border);
  color: var(--mf-success);
}
.test-result-banner.is-err {
  background: var(--mf-danger-light);
  border: 1px solid var(--mf-danger-border);
  color: var(--mf-danger);
}
.test-banner-icon {
  font-size: 16px;
  flex-shrink: 0;
}
.test-banner-msg {
  word-break: break-all;
}
.server-actions {
  display: flex;
  justify-content: flex-end;
  gap: 8px;
  margin-top: 4px;
}

.theme-card {
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 16px;
}
.card-title {
  font-size: 15px;
  font-weight: 600;
  color: var(--mf-text-main);
}
.card-hint {
  font-size: 12px;
  color: var(--mf-text-muted);
  margin: 4px 0 12px;
}
.theme-options {
  display: flex;
  flex-direction: column;
  gap: 8px;
}
.theme-option {
  display: flex;
  align-items: center;
  gap: 10px;
  width: 100%;
  padding: 12px 14px;
  border-radius: 10px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-muted);
  color: var(--mf-text-regular);
  font-size: 14px;
  cursor: pointer;
  transition: var(--mf-transition);
  text-align: left;
}
.theme-option.active {
  border-color: var(--mf-primary);
  background: var(--mf-primary-light);
  color: var(--mf-primary);
}
.opt-label {
  flex: 1;
}
.opt-check {
  color: var(--mf-primary);
}
.theme-current {
  margin-top: 12px;
  font-size: 12px;
  color: var(--mf-text-muted);
}
.action-buttons-group {
  margin-top: 16px;
  display: flex;
  flex-direction: column;
  gap: 10px;
}
.full-width-btn {
  width: 100%;
  margin-left: 0 !important;
  height: 42px;
  font-size: 14px;
  border-radius: 8px;
}
.full-width-btn.danger-btn {
  color: var(--mf-danger);
  border-color: var(--mf-danger-border);
}
.sync-warning-banner {
  margin-top: 12px;
  background: var(--mf-surface);
  border: 1px solid var(--mf-danger-border);
  border-radius: 12px;
  padding: 14px;
}
</style>
