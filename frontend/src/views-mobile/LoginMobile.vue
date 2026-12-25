<template>
  <div class="login-mobile">
    <div class="brand-header">
      <AppLogo :size="44" :with-text="true" />
    </div>

    <!-- 服务端地址快捷设置入口 -->
    <div class="server-bar" role="button" tabindex="0" @click="showServerDialog = true">
      <el-icon class="server-bar-icon"><Connection /></el-icon>
      <div class="server-bar-info">
        <span class="server-bar-label">{{ t('viewsMobileCore.login.serverLabel') }}</span>
        <span class="server-bar-url">{{ displayUrl }}</span>
      </div>
      <el-tag size="small" :type="isCustom ? 'warning' : 'info'" class="server-bar-tag">
        {{
          isCustom ? t('viewsMobileCore.login.tagCustom') : t('viewsMobileCore.login.tagDefault')
        }}
      </el-tag>
      <el-icon class="server-bar-arrow"><ArrowRight /></el-icon>
    </div>

    <ServerConfigDialog v-model="showServerDialog" @saved="handleServerSaved" />

    <div v-if="biometricReady && !isTwoFactorStep" class="biometric-mobile-card">
      <div v-if="biometricUsername" class="biometric-user-hint">
        {{ t('viewsMobileCore.login.biometricUserHint', { username: biometricUsername }) }}
      </div>
      <el-button
        type="success"
        plain
        :loading="biometricLoading"
        class="biometric-btn"
        @click="handleBiometricLogin(false)"
      >
        {{ t('viewsMobileCore.login.biometricLoginBtn') }}
      </el-button>
    </div>

    <el-alert
      v-if="auth.isInitialized === false"
      type="warning"
      show-icon
      :title="t('viewsMobileCore.login.uninitTitle')"
      :description="t('viewsMobileCore.login.uninitDesc')"
      :closable="false"
    />

    <div v-if="isTwoFactorStep" class="two-factor-mobile-box">
      <p class="two-factor-hint">
        {{ t('viewsMobileCore.login.twoFactorHint') }}
      </p>
      <el-form label-position="top" @submit.prevent>
        <el-form-item :label="t('viewsMobileCore.login.twoFactorLabel')">
          <div class="two-factor-input-row">
            <el-input
              v-model="twoFactorCode"
              :placeholder="t('viewsMobileCore.login.twoFactorPlaceholder')"
              size="large"
              autofocus
              autocomplete="one-time-code"
              autocapitalize="off"
              autocorrect="off"
              spellcheck="false"
              @keyup.enter="handle2FaSubmit"
            />
            <el-button type="info" plain size="large" class="paste-btn" @click="handlePasteCode">
              {{ t('viewsMobileCore.login.pasteBtn') }}
            </el-button>
          </div>
        </el-form-item>
        <el-button type="primary" :loading="loading" class="submit-btn" @click="handle2FaSubmit">
          {{ t('viewsMobileCore.login.verifyAndLoginBtn') }}
        </el-button>
        <div class="switch-mode-mobile">
          <el-button link type="info" @click="handleBackToPassword">
            {{ t('viewsMobileCore.login.backToPasswordBtn') }}
          </el-button>
        </div>
      </el-form>
    </div>

    <el-form v-else :model="form" label-position="top" @submit.prevent="submit">
      <el-form-item :label="t('viewsMobileCore.login.usernameLabel')">
        <el-input
          v-model="form.username"
          :placeholder="t('viewsMobileCore.login.usernamePlaceholder')"
          autocapitalize="off"
          autocomplete="username"
        />
      </el-form-item>
      <el-form-item :label="t('viewsMobileCore.login.passwordLabel')">
        <el-input
          v-model="form.password"
          type="password"
          show-password
          :placeholder="
            isRegister
              ? t('viewsMobileCore.login.registerPasswordPlaceholder')
              : t('viewsMobileCore.login.loginPasswordPlaceholder')
          "
          :autocomplete="isRegister ? 'new-password' : 'current-password'"
          @keyup.enter="submit"
        />
      </el-form-item>
      <el-form-item v-if="isRegister" :label="t('viewsMobileCore.login.confirmPasswordLabel')">
        <el-input
          v-model="form.confirmPassword"
          type="password"
          show-password
          :placeholder="t('viewsMobileCore.login.confirmPasswordPlaceholder')"
          autocomplete="new-password"
          @keyup.enter="submit"
        />
      </el-form-item>
      <el-button type="primary" :loading="loading" class="submit-btn" @click="submit">
        {{
          isRegister
            ? t('viewsMobileCore.login.registerSubmitBtn')
            : t('viewsMobileCore.login.loginSubmitBtn')
        }}
      </el-button>

      <div class="switch-mode-mobile">
        <span>{{
          isRegister
            ? t('viewsMobileCore.login.hasAccountHint')
            : t('viewsMobileCore.login.noAccountHint')
        }}</span>
        <el-button link type="primary" @click="isRegister = !isRegister">
          {{
            isRegister
              ? t('viewsMobileCore.login.switchToLoginBtn')
              : t('viewsMobileCore.login.switchToRegisterBtn')
          }}
        </el-button>
      </div>

      <div v-if="oauthProviders.length > 0" class="oauth-mobile-section">
        <div class="oauth-divider-mobile">
          <span>{{ t('viewsMobileCore.login.oauthDivider') }}</span>
        </div>
        <button
          v-for="p in oauthProviders"
          :key="p.id"
          type="button"
          class="oauth-btn-mobile"
          @click="handleOAuth(p)"
        >
          {{ p.name }}{{ t('viewsMobileCore.login.oauthButtonSuffix') }}
        </button>
      </div>
    </el-form>
  </div>
</template>

<script setup lang="ts">
import { reactive, ref, onMounted } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { Connection, ArrowRight } from '@element-plus/icons-vue'
import { useAuthStore } from '@/stores/auth'
import { authApi } from '@/api/auth'
import { isNetworkError } from '@/utils/http'
import AppLogo from '@/components/AppLogo.vue'
import ServerConfigDialog from '@/components/mobile/ServerConfigDialog.vue'
import { useServerUrl } from '@/composables/useServerUrl'
import { useI18n } from '@/composables/useI18n'
import type { OAuthProvider } from '@/types'
import { buildOAuthAuthUrl } from '@/utils/oauth-state'
import {
  normalize2FaCode,
  save2FaTempSession,
  load2FaTempSession,
  clear2FaTempSession,
} from '@/utils/two-factor'
import {
  checkBiometricSupport,
  getBiometricUsername,
  isBiometricLoginEnabled,
} from '@/utils/biometric-auth'

const { t } = useI18n()
const router = useRouter()
const auth = useAuthStore()
const { displayUrl, isCustom } = useServerUrl()

const loading = ref(false)
const isRegister = ref(false)
const showServerDialog = ref(false)
const form = reactive({ username: '', password: '', confirmPassword: '' })
const isTwoFactorStep = ref(false)
const tempToken = ref('')
const twoFactorCode = ref('')
const oauthProviders = ref<OAuthProvider[]>([])
const biometricReady = ref(false)
const biometricLoading = ref(false)
const biometricUsername = ref('')

function handleOAuth(p: OAuthProvider) {
  if (p.auth_url) {
    window.location.href = buildOAuthAuthUrl(p.auth_url)
  }
}

async function loadOAuthProviders() {
  try {
    const res = await authApi.getOAuthProviders()
    if (res && res.providers) {
      oauthProviders.value = res.providers
    } else {
      oauthProviders.value = []
    }
  } catch {
    oauthProviders.value = []
  }
}

async function handleServerSaved() {
  await auth.checkSystemStatus()
  await loadOAuthProviders()
}

async function handlePasteCode() {
  try {
    if (typeof navigator !== 'undefined' && navigator.clipboard?.readText) {
      const text = await navigator.clipboard.readText()
      if (text) {
        twoFactorCode.value = normalize2FaCode(text)
        ElMessage.success(t('viewsMobileCore.login.pastedFromClipboard'))
        return
      }
    }
  } catch {
    /* clipboard unavailable */
  }
  ElMessage.info(t('viewsMobileCore.login.clipboardManualHint'))
}

async function handleBiometricLogin(silentCancel: boolean) {
  if (biometricLoading.value) return
  biometricLoading.value = true
  try {
    await auth.loginWithBiometric(
      t('viewsMobileCore.login.biometricPromptReason'),
      t('viewsMobileCore.login.biometricCancelBtn'),
    )
    ElMessage.success(t('viewsMobileCore.login.biometricSuccess'))
    router.replace('/m/dashboard')
  } catch (err: unknown) {
    const code = (err as { code?: string })?.code
    const respStatus = (err as { response?: { status?: number; data?: { code?: number } } })
      ?.response
    const isMissing = err instanceof Error && err.message === 'BIOMETRIC_CREDENTIAL_MISSING'
    if (isMissing || respStatus?.status === 401 || respStatus?.data?.code === 1001) {
      biometricReady.value = false
      ElMessage.warning(t('viewsMobileCore.login.biometricExpired'))
      return
    }
    if (code === 'userCancel' || code === 'systemCancel' || code === 'appCancel') {
      if (!silentCancel) ElMessage.info(t('viewsMobileCore.login.biometricCancelled'))
      return
    }
    if (!silentCancel) {
      ElMessage.error(
        isNetworkError(err)
          ? t('viewsMobileCore.login.networkError')
          : err instanceof Error
            ? err.message
            : t('viewsMobileCore.login.biometricExpired'),
      )
    }
  } finally {
    biometricLoading.value = false
  }
}

onMounted(async () => {
  void loadOAuthProviders()
  const saved = load2FaTempSession()
  if (saved) {
    tempToken.value = saved
    isTwoFactorStep.value = true
    return
  }
  if (isBiometricLoginEnabled()) {
    const support = await checkBiometricSupport()
    if (support.isAvailable) {
      biometricReady.value = true
      biometricUsername.value = getBiometricUsername()
      void handleBiometricLogin(true)
    }
  }
})

function handleBackToPassword() {
  isTwoFactorStep.value = false
  twoFactorCode.value = ''
  tempToken.value = ''
  clear2FaTempSession()
}

async function submit() {
  if (!form.username || !form.password)
    return ElMessage.warning(t('viewsMobileCore.login.missingCredentialsWarning'))
  if (isRegister.value) {
    if (form.password.length < 6)
      return ElMessage.warning(t('viewsMobileCore.login.passwordMinWarning'))
    if (form.password !== form.confirmPassword)
      return ElMessage.warning(t('viewsMobileCore.login.passwordMismatchWarning'))
  }

  loading.value = true
  try {
    if (isRegister.value) {
      await auth.register(form.username, form.password)
      ElMessage.success(t('viewsMobileCore.login.registerSuccess'))
      router.replace('/m/dashboard')
    } else {
      const res = await auth.login(form.username, form.password)
      if (res?.require_2fa) {
        isTwoFactorStep.value = true
        tempToken.value = res.temp_token || ''
        if (tempToken.value) {
          save2FaTempSession(tempToken.value)
        }
        twoFactorCode.value = ''
        ElMessage.info(t('viewsMobileCore.login.twoFactorRequiredInfo'))
        return
      }
      ElMessage.success(t('viewsMobileCore.login.loginSuccess'))
      router.replace('/m/dashboard')
    }
  } catch (e: unknown) {
    const isNetworkErr = isNetworkError(e)
    const errObj =
      e && typeof e === 'object'
        ? (e as {
            response?: { data?: { message?: string } }
            crypto_failed?: boolean
          })
        : null
    if (isNetworkErr) {
      ElMessage.error(t('viewsMobileCore.login.networkError'))
    } else if (errObj?.crypto_failed) {
      ElMessage.error(t('viewsMobileCore.login.cryptoFailedError'))
    } else {
      ElMessage.error(
        errObj?.response?.data?.message ||
          (isRegister.value
            ? t('viewsMobileCore.login.registerFailed')
            : t('viewsMobileCore.login.loginFailed')),
      )
    }
  } finally {
    loading.value = false
  }
}

async function handle2FaSubmit() {
  if (loading.value) return
  if (!tempToken.value) {
    tempToken.value = load2FaTempSession() || ''
  }
  if (!tempToken.value) {
    ElMessage.warning(t('viewsMobileCore.login.sessionExpiredWarning'))
    handleBackToPassword()
    return
  }

  const cleanCode = normalize2FaCode(twoFactorCode.value)
  if (!cleanCode) {
    ElMessage.warning(t('viewsMobileCore.login.missing2FaCodeWarning'))
    return
  }
  twoFactorCode.value = cleanCode
  loading.value = true
  try {
    await auth.verify2FaLogin(tempToken.value, cleanCode)
    clear2FaTempSession()
    ElMessage.success(t('viewsMobileCore.login.loginSuccess'))
    router.replace('/m/dashboard')
  } catch (e: unknown) {
    const isNetworkErr = isNetworkError(e)
    if (isNetworkErr) {
      ElMessage.error(t('viewsMobileCore.login.networkError'))
    } else {
      // 2FA 失败时后端会返回 data.server_unix_ts + data.hint (时钟诊断)，一并展示
      const errObj =
        e && typeof e === 'object'
          ? (e as {
              response?: {
                data?: { message?: string; data?: { hint?: string; server_unix_ts?: number } }
              }
            })
          : null
      const body = errObj?.response?.data
      const hint = body?.data?.hint as string | undefined
      const ts = body?.data?.server_unix_ts as number | undefined
      const base = body?.message || t('viewsMobileCore.login.invalid2FaCodeError')
      const tsLine = ts
        ? t('viewsMobileCore.login.serverTimeNote', {
            time: new Date(ts * 1000).toLocaleString(),
          })
        : ''
      const hintLine = hint ? `\n${hint}` : ''
      ElMessage.error({
        message: `${base}${tsLine}${hintLine}`,
        duration: 8000,
        showClose: true,
      })
    }
  } finally {
    loading.value = false
  }
}
</script>

<style scoped>
.login-mobile {
  padding: calc(40px + env(safe-area-inset-top)) calc(24px + env(safe-area-inset-right))
    calc(24px + env(safe-area-inset-bottom)) calc(24px + env(safe-area-inset-left));
  display: flex;
  flex-direction: column;
  gap: 20px;
  min-height: 100vh;
  min-height: 100dvh;
  box-sizing: border-box;
}
.brand-header {
  display: flex;
  justify-content: center;
  align-items: center;
  margin-bottom: 4px;
}

.server-bar {
  display: flex;
  align-items: center;
  gap: 8px;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  padding: 10px 14px;
  cursor: pointer;
  transition: var(--mf-transition);
}
.server-bar:hover,
.server-bar:active {
  border-color: var(--mf-primary);
  background: var(--mf-surface-hover);
}
.server-bar-icon {
  font-size: 16px;
  color: var(--mf-primary);
  flex-shrink: 0;
}
.server-bar-info {
  flex: 1;
  display: flex;
  align-items: center;
  overflow: hidden;
  font-size: 13px;
}
.server-bar-label {
  color: var(--mf-text-muted);
  flex-shrink: 0;
}
.server-bar-url {
  color: var(--mf-text-main);
  font-weight: 500;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.server-bar-tag {
  flex-shrink: 0;
}
.server-bar-arrow {
  font-size: 14px;
  color: var(--mf-text-muted);
  flex-shrink: 0;
}

.switch-mode-mobile {
  text-align: center;
  margin-top: 18px;
  font-size: 14px;
  color: var(--mf-text-regular);
}
.oauth-mobile-section {
  margin-top: 24px;
}
.oauth-divider-mobile {
  text-align: center;
  font-size: 12px;
  color: var(--mf-text-muted);
  margin-bottom: 12px;
}
.oauth-btn-mobile {
  width: 100%;
  height: 40px;
  border-radius: 8px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card);
  color: var(--mf-text-main);
  font-size: 14px;
  font-weight: 500;
  cursor: pointer;
  margin-bottom: 8px;
}
.two-factor-mobile-box {
  margin-top: 12px;
}
.two-factor-hint {
  font-size: 13px;
  color: var(--mf-text-muted);
  line-height: 1.5;
  margin-bottom: 16px;
}
.two-factor-input-row {
  display: flex;
  gap: 8px;
  width: 100%;
}
.two-factor-input-row :deep(.el-input) {
  flex: 1;
}
.paste-btn {
  flex-shrink: 0;
  padding: 0 16px;
}
.submit-btn {
  width: 100%;
  margin-top: 12px;
  height: 42px;
  font-size: 15px;
  font-weight: 600;
  border-radius: 8px;
}
.biometric-mobile-card {
  margin: 12px 0 16px;
  padding: 12px;
  border-radius: 10px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-card);
}
.biometric-user-hint {
  font-size: 12px;
  color: var(--mf-text-muted);
  margin-bottom: 8px;
  text-align: center;
}
.biometric-btn {
  width: 100%;
  height: 42px;
  font-size: 15px;
  font-weight: 600;
  border-radius: 8px;
}
</style>
