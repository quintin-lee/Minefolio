<template>
  <div class="login-container">
    <div class="login-ambient" aria-hidden="true" />
    <div class="login-top-bar">
      <ThemeToggle />
    </div>

    <div class="auth-shell">
      <el-card class="login-card mf-animate-in">
        <template #header>
          <div class="card-header">
            <div class="login-brand-header">
              <AppLogo :size="40" :animated="false" />
              <h1 class="app-title">Minefolio</h1>
            </div>
            <p class="subtitle">{{ t('login.subtitle') }}</p>
            <div v-if="isTwoFactorStep || isRegister" class="auth-mode-pill">
              {{ isTwoFactorStep ? t('login.twoFactorCodeLabel') : t('login.submitRegister') }}
            </div>
          </div>
        </template>

        <div v-if="isTwoFactorStep" class="two-factor-box">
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
          ref="formRef"
          :model="form"
          :rules="rules"
          label-position="top"
          class="login-form"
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

          <div class="switch-mode">
            <span>{{ isRegister ? t('login.hasAccount') : t('login.noAccount') }}</span>
            <el-button link type="primary" class="switch-btn" @click="toggleMode">
              {{ isRegister ? t('login.backToLogin') : t('login.registerNow') }}
            </el-button>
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
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, reactive, onMounted, onBeforeUnmount } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { Key } from '@element-plus/icons-vue'
import { useAuthStore } from '@/stores/auth'
import { authApi } from '@/api/auth'
import type { OAuthProvider } from '@/types'
import { t } from '@/utils/locale'
import { buildOAuthAuthUrl } from '@/utils/oauth-state'
import {
  normalize2FaCode,
  save2FaTempSession,
  load2FaTempSession,
  clear2FaTempSession,
} from '@/utils/two-factor'
import AppLogo from '@/components/AppLogo.vue'
import ThemeToggle from '@/components/ThemeToggle.vue'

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
      validator: (_rule: any, value: string, callback: any) => {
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
  formRef.value?.clearValidate()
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
    } catch (e: any) {
      ElMessage.error(
        e?.response?.data?.message ||
          (e?.crypto_failed && e?.message ? e.message : null) ||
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
  } catch (e: any) {
    ElMessage.error(e?.response?.data?.message || t('login.twoFactorFailed'))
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
.login-container {
  min-height: 100vh;
  min-height: 100dvh;
  display: flex;
  align-items: center;
  justify-content: center;
  padding: 20px 16px;
  box-sizing: border-box;
  position: relative;
  overflow: hidden;
  background-color: var(--mf-background);
}

.login-ambient {
  position: absolute;
  inset: 0;
  pointer-events: none;
  background:
    radial-gradient(
      ellipse 65% 45% at 50% -8%,
      rgba(var(--mf-primary-rgb), 0.18) 0%,
      transparent 70%
    ),
    radial-gradient(circle at 88% 86%, rgba(var(--mf-accent-rgb), 0.12) 0%, transparent 50%),
    radial-gradient(circle at 12% 82%, var(--mf-info-light) 0%, transparent 45%);
}

:global([data-theme='light']) .login-ambient,
:global(html.light) .login-ambient {
  background:
    radial-gradient(
      ellipse 65% 45% at 50% -8%,
      rgba(var(--mf-primary-rgb), 0.09) 0%,
      transparent 70%
    ),
    radial-gradient(circle at 88% 86%, rgba(var(--mf-accent-rgb), 0.06) 0%, transparent 50%);
}

.login-top-bar {
  position: fixed;
  top: 20px;
  right: 24px;
  z-index: 10;
}

.auth-shell {
  position: relative;
  z-index: 2;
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
    rgba(var(--mf-primary-rgb), 0.7) 35%,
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

.login-brand-header {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 10px;
}

.app-title {
  margin: 0;
  font-size: 26px;
  font-weight: 700;
  color: var(--mf-text-main);
  letter-spacing: -0.02em;
}

.subtitle {
  margin: 8px 0 0;
  color: var(--mf-text-muted);
  font-size: 13.5px;
  letter-spacing: 0.02em;
}

.auth-mode-pill {
  display: inline-flex;
  align-items: center;
  margin-top: 12px;
  padding: 3px 10px;
  border-radius: var(--mf-radius-pill);
  font-size: 11px;
  font-weight: 600;
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  border: 1px solid var(--mf-primary-border);
}

.login-form {
  margin-top: 6px;
}

:deep(.el-form-item__label) {
  color: var(--mf-text-regular);
  font-weight: 500;
  font-size: 13px;
}

:deep(.el-input__wrapper) {
  background-color: var(--mf-surface-blank) !important;
  box-shadow: 0 0 0 1px var(--mf-border) inset !important;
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
  font-size: 15px;
  font-weight: 600;
  border-radius: var(--mf-radius-md);
}

.switch-mode {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 4px;
  margin-top: 20px;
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
  margin-top: 22px;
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
</style>
