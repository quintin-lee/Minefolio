<template>
  <AuthEditorialShell class="login-shell-root">
    <el-card class="login-card">
      <template #header>
        <div class="card-header">
          <div class="brand-emblem">
            <AppLogo :size="36" :animated="false" />
          </div>
          <h1 class="app-title">Minefolio</h1>
          <p class="subtitle">{{ t('login.subtitle') }}</p>

          <div v-if="isTwoFactorStep" class="auth-mode-pill">
            {{ t('login.twoFactorCodeLabel') }}
          </div>
          <div v-else class="auth-segmented" role="tablist">
            <button
              type="button"
              role="tab"
              class="auth-segment-btn"
              :class="{ active: !isRegister }"
              :aria-selected="!isRegister"
              @click="setAuthMode(false)"
            >
              {{ t('login.login') }}
            </button>
            <button
              type="button"
              role="tab"
              class="auth-segment-btn"
              :class="{ active: isRegister }"
              :aria-selected="isRegister"
              @click="setAuthMode(true)"
            >
              {{ t('login.register') }}
            </button>
          </div>
        </div>
      </template>

      <div v-if="isTwoFactorStep" class="two-factor-box auth-panel">
        <p class="two-factor-hint">{{ t('login.twoFactorHint') }}</p>
        <el-form label-position="top" class="login-form" @submit.prevent>
          <el-form-item :label="t('login.twoFactorCodeLabel')">
            <el-input
              v-model="twoFactorCode"
              :placeholder="t('login.twoFactorCodePlaceholder')"
              prefix-icon="Key"
              size="large"
              autofocus
              @keyup.enter="handle2FaSubmit"
            />
          </el-form-item>
          <el-form-item class="submit-item">
            <el-button
              type="primary"
              size="large"
              :loading="loading"
              class="submit-btn"
              @click="handle2FaSubmit"
            >
              {{ t('login.verifyAndLogin') }}
            </el-button>
          </el-form-item>
          <div class="switch-mode">
            <el-button link type="info" class="switch-btn" @click="handleBackToPassword">
              {{ t('login.backToPasswordLogin') }}
            </el-button>
          </div>
        </el-form>
      </div>

      <el-form
        v-else
        :key="isRegister ? 'register' : 'login'"
        ref="formRef"
        :model="form"
        :rules="rules"
        label-position="top"
        class="login-form auth-panel"
      >
        <el-form-item :label="t('login.username')" prop="username">
          <el-input
            v-model="form.username"
            :placeholder="t('login.usernamePlaceholder')"
            prefix-icon="User"
            size="large"
          />
        </el-form-item>

        <el-form-item :label="t('login.password')" prop="password">
          <el-input
            v-model="form.password"
            type="password"
            :placeholder="
              isRegister
                ? t('login.registerPasswordPlaceholder')
                : t('login.passwordLoginPlaceholder')
            "
            prefix-icon="Lock"
            show-password
            size="large"
            @keyup.enter="handleSubmit"
          />
        </el-form-item>

        <el-form-item
          v-if="isRegister"
          :label="t('login.confirmPasswordLabel')"
          prop="confirmPassword"
        >
          <el-input
            v-model="form.confirmPassword"
            type="password"
            :placeholder="t('login.confirmPasswordPlaceholder')"
            prefix-icon="Lock"
            show-password
            size="large"
            @keyup.enter="handleSubmit"
          />
        </el-form-item>

        <el-form-item class="submit-item">
          <el-button
            type="primary"
            size="large"
            :loading="loading"
            class="submit-btn"
            @click="handleSubmit"
          >
            {{ isRegister ? t('login.submitRegister') : t('login.submitLogin') }}
          </el-button>
        </el-form-item>

        <div class="card-security-note">
          <el-icon><Lock /></el-icon>
          <span>{{ t('login.encryptedNotice') }}</span>
        </div>

        <div v-if="oauthProviders.length > 0" class="oauth-container">
          <div class="oauth-divider">
            <span>{{ t('login.oauthDividerText') }}</span>
          </div>
          <div class="oauth-btns">
            <button
              v-for="p in oauthProviders"
              :key="p.id"
              type="button"
              class="oauth-btn"
              @click="handleOAuthLogin(p)"
            >
              <el-icon class="oauth-icon"><Key /></el-icon>
              <span>{{ p.name }}</span>
            </button>
          </div>
        </div>
      </el-form>
    </el-card>
  </AuthEditorialShell>
</template>

<script setup lang="ts">
import { ref, reactive, onMounted, onBeforeUnmount } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { Key, Lock } from '@element-plus/icons-vue'
import { useAuthStore } from '@/stores/auth'
import { authApi } from '@/api/auth'
import type { OAuthProvider } from '@/types'
import { extractErrorMessage } from '@/utils/error-i18n'
import { t } from '@/utils/locale'
import { buildOAuthAuthUrl } from '@/utils/oauth-state'
import {
  normalize2FaCode,
  save2FaTempSession,
  load2FaTempSession,
  clear2FaTempSession,
} from '@/utils/two-factor'
import AppLogo from '@/components/AppLogo.vue'
import AuthEditorialShell from '@/components/auth/AuthEditorialShell.vue'

const router = useRouter()
const auth = useAuthStore()
const formRef = ref()
const loading = ref(false)
const isRegister = ref(false)
const oauthProviders = ref<OAuthProvider[]>([])

const form = reactive({ username: '', password: '', confirmPassword: '' })
const isTwoFactorStep = ref(false)
const tempToken = ref('')
const twoFactorCode = ref('')
let isUnmounted = false

function handleOAuthLogin(p: OAuthProvider) {
  if (p.auth_url) {
    window.location.href = buildOAuthAuthUrl(p.auth_url)
  }
}

const rules = {
  username: [
    { required: true, message: () => t('login.usernameRequired'), trigger: 'blur' },
    { min: 2, message: () => t('login.usernameMin'), trigger: 'blur' },
  ],
  password: [
    { required: true, message: () => t('login.passwordRequired'), trigger: 'blur' },
    { min: 6, message: () => t('login.passwordMin6'), trigger: 'blur' },
  ],
  confirmPassword: [
    {
      validator: (_rule: unknown, value: string, callback: (err?: Error) => void) => {
        if (isRegister.value && !value) {
          callback(new Error(t('login.confirmPasswordRequired')))
        } else if (isRegister.value && value !== form.password) {
          callback(new Error(t('login.confirmPasswordMismatch')))
        } else {
          callback()
        }
      },
      trigger: 'blur',
    },
  ],
}

function toggleMode() {
  isRegister.value = !isRegister.value
  isTwoFactorStep.value = false
  tempToken.value = ''
  twoFactorCode.value = ''
  clear2FaTempSession()
  form.password = ''
  form.confirmPassword = ''
  formRef.value?.clearValidate?.()
}

function setAuthMode(register: boolean) {
  if (isRegister.value !== register) {
    toggleMode()
  }
}

function handleBackToPassword() {
  isTwoFactorStep.value = false
  tempToken.value = ''
  twoFactorCode.value = ''
  clear2FaTempSession()
}

async function navigateAfterAuth() {
  try {
    const failure = await router.push('/dashboard')
    if (failure) {
      window.location.assign('/dashboard')
    }
  } catch {
    // 路由懒加载 chunk 失效（如前端刚重新构建）时通过整页跳转加载最新入口
    window.location.assign('/dashboard')
  }
}

async function handleSubmit() {
  if (loading.value) return
  await formRef.value.validate(async (valid: boolean) => {
    if (!valid) return
    loading.value = true
    let authSucceeded = false
    try {
      if (isRegister.value) {
        await auth.register(form.username, form.password)
        ElMessage.success(t('login.registerSuccess'))
        authSucceeded = true
      } else {
        const res = await auth.login(form.username, form.password)
        if (res?.require_2fa) {
          isTwoFactorStep.value = true
          tempToken.value = res.temp_token || ''
          if (tempToken.value) {
            save2FaTempSession(tempToken.value)
          }
          twoFactorCode.value = ''
          ElMessage.info(t('login.twoFactorPrompt'))
          return
        }
        ElMessage.success(t('login.loginSuccess'))
        authSucceeded = true
      }
    } catch (e: unknown) {
      const errObj =
        e && typeof e === 'object'
          ? (e as {
              response?: { data?: { message?: string } }
              crypto_failed?: boolean
              message?: string
            })
          : null
      ElMessage.error(
        errObj?.response?.data?.message ||
          (errObj?.crypto_failed && errObj?.message ? errObj.message : null) ||
          (isRegister.value ? t('login.registerFailed') : t('login.loginFailed')),
      )
    } finally {
      loading.value = false
    }
    if (authSucceeded) {
      await navigateAfterAuth()
    }
  })
}

async function handle2FaSubmit() {
  if (loading.value) return
  if (!tempToken.value) {
    tempToken.value = load2FaTempSession() || ''
  }
  if (!tempToken.value) {
    ElMessage.warning(t('login.twoFactorFailed'))
    handleBackToPassword()
    return
  }
  const cleanCode = normalize2FaCode(twoFactorCode.value)
  if (!cleanCode) {
    ElMessage.warning(t('login.twoFactorCodeRequired'))
    return
  }
  twoFactorCode.value = cleanCode
  loading.value = true
  let verified = false
  try {
    await auth.verify2FaLogin(tempToken.value, cleanCode)
    clear2FaTempSession()
    ElMessage.success(t('login.twoFactorSuccess'))
    verified = true
  } catch (e: unknown) {
    ElMessage.error(extractErrorMessage(e, t('login.twoFactorFailed')))
  } finally {
    loading.value = false
  }
  if (verified) {
    await navigateAfterAuth()
  }
}

onMounted(async () => {
  const saved2Fa = load2FaTempSession()
  if (saved2Fa) {
    tempToken.value = saved2Fa
    isTwoFactorStep.value = true
  }

  try {
    const res = await authApi.getOAuthProviders()
    if (isUnmounted) return
    if (res && res.providers) {
      oauthProviders.value = res.providers
    }
  } catch {
    /* ignore optional oauth providers fetch failure */
  }
})

onBeforeUnmount(() => {
  isUnmounted = true
})
</script>

<style scoped>
.login-shell-root {
  min-height: 100vh;
  min-height: 100dvh;
}

.login-card {
  position: relative;
  overflow: hidden;
  width: min(420px, calc(100vw - 32px));
  max-width: 100%;
  box-sizing: border-box;
  padding: 8px;
  border-radius: var(--mf-radius-xl) !important;
  background: var(--mf-surface-card) !important;
  border: 1px solid var(--mf-border) !important;
  box-shadow: var(--mf-shadow-lg) !important;
}

.login-card::before {
  content: '';
  position: absolute;
  top: 0;
  left: 0;
  right: 0;
  height: 1px;
  background: linear-gradient(
    90deg,
    transparent 0%,
    rgba(var(--mf-primary-rgb), 0.72) 35%,
    rgba(var(--mf-accent-rgb), 0.55) 65%,
    transparent 100%
  );
}

:deep(.el-card__header) {
  border-bottom: 1px solid var(--mf-border-subtle) !important;
  padding: 20px 20px 18px !important;
}

.card-header {
  text-align: center;
}

.brand-emblem {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 56px;
  height: 56px;
  border-radius: var(--mf-radius-lg);
  background: var(--mf-primary-light);
  border: 1px solid var(--mf-primary-border);
  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.06);
  margin-bottom: 12px;
}

.app-title {
  margin: 0;
  font-family: var(--mf-font-serif);
  font-size: 28px;
  font-weight: 600;
  color: var(--mf-text-main);
  letter-spacing: -0.02em;
  line-height: 1.15;
}

.subtitle {
  margin: 6px 0 0;
  color: var(--mf-text-muted);
  font-size: 13px;
  letter-spacing: 0.03em;
}

.auth-mode-pill {
  display: inline-flex;
  align-items: center;
  margin-top: 14px;
  padding: 4px 12px;
  border-radius: var(--mf-radius-pill);
  font-size: 11px;
  font-weight: 600;
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  border: 1px solid var(--mf-primary-border);
}

.auth-segmented {
  display: grid;
  grid-template-columns: 1fr 1fr;
  gap: 4px;
  margin-top: 16px;
  padding: 4px;
  border-radius: var(--mf-radius-md);
  background: var(--mf-surface-blank);
  border: 1px solid var(--mf-border-subtle);
}

.auth-segment-btn {
  border: 1px solid transparent;
  background: transparent;
  color: var(--mf-text-muted);
  font-family: var(--mf-font-family);
  font-size: 13px;
  font-weight: 500;
  padding: 7px 12px;
  border-radius: calc(var(--mf-radius-md) - 3px);
  cursor: pointer;
  transition: var(--mf-transition);
}

.auth-segment-btn:hover {
  color: var(--mf-text-main);
}

.auth-segment-btn.active {
  background: var(--mf-surface-card);
  color: var(--mf-text-main);
  font-weight: 600;
  border-color: var(--mf-primary-border);
  box-shadow: var(--mf-shadow-sm);
}

.auth-panel {
  animation: authPanelIn 0.22s cubic-bezier(0.16, 1, 0.3, 1);
}

@keyframes authPanelIn {
  from {
    opacity: 0;
    transform: translateY(4px);
  }
  to {
    opacity: 1;
    transform: translateY(0);
  }
}

.login-form {
  margin-top: 4px;
}

:deep(.el-form-item__label) {
  color: var(--mf-text-regular);
  font-weight: 500;
  font-size: 12px;
  letter-spacing: 0.03em;
}

:deep(.el-input__wrapper) {
  min-height: 42px;
  background-color: var(--mf-surface-blank) !important;
  box-shadow: 0 0 0 1px var(--mf-border) inset !important;
  transition: var(--mf-transition);
}

:deep(.el-input__wrapper:hover) {
  box-shadow: 0 0 0 1px var(--mf-border-hover) inset !important;
}

:deep(.el-input__wrapper.is-focus) {
  box-shadow:
    0 0 0 1.5px var(--mf-primary) inset,
    var(--mf-shadow-glow) !important;
}

:deep(.el-input__inner) {
  color: var(--mf-text-main);
}

.submit-item {
  margin-top: 22px;
  margin-bottom: 0;
}

.submit-btn {
  width: 100%;
  height: 44px;
  font-size: 14.5px;
  font-weight: 600;
  letter-spacing: 0.02em;
  border-radius: var(--mf-radius-md);
  transition: var(--mf-transition);
}

.submit-btn:hover:not(:disabled) {
  transform: translateY(-1px);
  box-shadow: var(--mf-shadow-glow-strong);
}

.card-security-note {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 6px;
  margin-top: 18px;
  color: var(--mf-text-muted);
  font-size: 12px;
  letter-spacing: 0.02em;
}

.card-security-note .el-icon {
  color: var(--mf-primary);
  font-size: 13px;
}

.switch-mode {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 4px;
  margin-top: 18px;
  color: var(--mf-text-muted);
  font-size: 13.5px;
}

.switch-btn {
  font-size: 13.5px;
  font-weight: 600;
  color: var(--mf-primary);
}

.switch-btn:hover {
  color: var(--mf-primary-hover);
}

.oauth-container {
  margin-top: 20px;
}

.oauth-divider {
  display: flex;
  align-items: center;
  text-align: center;
  margin-bottom: 14px;
}

.oauth-divider::before,
.oauth-divider::after {
  content: '';
  flex: 1;
  border-bottom: 1px solid var(--mf-border-subtle);
}

.oauth-divider span {
  padding: 0 12px;
  color: var(--mf-text-muted);
  font-size: 12px;
}

.oauth-btns {
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.oauth-btn {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 8px;
  width: 100%;
  height: 40px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  border-radius: var(--mf-radius-md);
  color: var(--mf-text-regular);
  font-size: 14px;
  font-weight: 500;
  cursor: pointer;
  transition: var(--mf-transition);
}

.oauth-btn:hover {
  background: var(--mf-surface-hover);
  border-color: var(--mf-border-hover);
  color: var(--mf-text-main);
}

.oauth-icon {
  font-size: 16px;
}

.two-factor-hint {
  font-size: 13px;
  line-height: 1.6;
  color: var(--mf-text-muted);
  margin: 0 0 16px;
  text-align: center;
}

@media (prefers-reduced-motion: reduce) {
  .auth-panel {
    animation: none;
  }

  .submit-btn:hover:not(:disabled) {
    transform: none;
  }
}
</style>
