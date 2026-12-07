<template>
  <div class="setup-container">
    <div class="setup-overlay"></div>
    <el-card class="setup-card glass-panel fade-in">
      <template #header>
        <div class="card-header">
          <div class="brand-badge">
            <span class="pulse-dot"></span>
            {{ t('viewsCore.setupPage.badge') }}
          </div>
          <div class="setup-brand-header">
            <AppLogo :size="40" />
            <h2 class="app-title">{{ t('viewsCore.setupPage.title') }}</h2>
          </div>
          <p class="subtitle">{{ t('viewsCore.setupPage.subtitle') }}</p>
        </div>
      </template>

      <el-form ref="formRef" :model="form" :rules="rules" label-position="top" class="setup-form">
        <el-alert
          type="info"
          :closable="false"
          show-icon
          :title="t('viewsCore.setupPage.categorySeedTip')"
          style="margin-bottom: 20px"
        />

        <el-form-item :label="t('viewsCore.setupPage.usernameLabel')" prop="username">
          <el-input
            v-model="form.username"
            :placeholder="t('viewsCore.setupPage.usernamePlaceholder')"
            prefix-icon="User"
            size="large"
          />
        </el-form-item>

        <el-form-item :label="t('viewsCore.setupPage.passwordLabel')" prop="password">
          <el-input
            v-model="form.password"
            type="password"
            :placeholder="t('viewsCore.setupPage.passwordPlaceholder')"
            prefix-icon="Lock"
            show-password
            size="large"
          />
        </el-form-item>

        <el-form-item :label="t('viewsCore.setupPage.confirmLabel')" prop="confirmPassword">
          <el-input
            v-model="form.confirmPassword"
            type="password"
            :placeholder="t('viewsCore.setupPage.confirmPlaceholder')"
            prefix-icon="Lock"
            show-password
            size="large"
            @keyup.enter="handleSubmit"
          />
        </el-form-item>

        <el-alert
          type="info"
          :closable="false"
          show-icon
          :title="t('viewsCore.setupPage.dbEnvTip')"
          style="margin-bottom: 20px"
        />

        <el-form-item class="submit-item">
          <el-button
            type="primary"
            size="large"
            :loading="loading"
            class="submit-btn"
            @click="handleSubmit"
          >
            {{ t('viewsCore.setupPage.submitBtn') }}
          </el-button>
        </el-form-item>
      </el-form>
    </el-card>
  </div>
</template>

<script setup lang="ts">
import { ref, reactive } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { useAuthStore } from '@/stores/auth'
import AppLogo from '@/components/AppLogo.vue'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()
const router = useRouter()
const auth = useAuthStore()
const formRef = ref()
const loading = ref(false)

const form = reactive({
  username: '',
  password: '',
  confirmPassword: '',
})

const validateConfirm = (_rule: unknown, value: string, callback: (err?: Error) => void) => {
  if (value !== form.password) {
    callback(new Error(t('viewsCore.setupPage.passwordMismatch')))
  } else {
    callback()
  }
}

const rules = {
  username: [
    { required: true, message: () => t('viewsCore.setupPage.usernameRequired'), trigger: 'blur' },
    { min: 2, message: () => t('viewsCore.setupPage.usernameMin'), trigger: 'blur' },
  ],
  password: [
    { required: true, message: () => t('viewsCore.setupPage.passwordRequired'), trigger: 'blur' },
    { min: 6, message: () => t('viewsCore.setupPage.passwordMin'), trigger: 'blur' },
  ],
  confirmPassword: [
    { required: true, message: () => t('viewsCore.setupPage.confirmRequired'), trigger: 'blur' },
    { validator: validateConfirm, trigger: 'blur' },
  ],
}

async function handleSubmit() {
  if (loading.value) return
  await formRef.value.validate(async (valid: boolean) => {
    if (!valid || loading.value) return
    loading.value = true
    try {
      // 数据库连接由部署侧环境变量 MINEFOLIO_DB_DRIVER / MINEFOLIO_DB_DSN 提供，
      // setup 不再下发 db 配置 (历史上写入 config/db.json 会与 env 优先级冲突)。
      await auth.setup(form.username, form.password)
      ElMessage.success(t('viewsCore.setupPage.initSuccess'))
      router.push('/dashboard')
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
          t('viewsCore.setupPage.initFailed'),
      )
    } finally {
      loading.value = false
    }
  })
}
</script>

<style scoped>
.setup-container {
  min-height: 100vh;
  min-height: 100dvh;
  display: flex;
  align-items: center;
  justify-content: center;
  padding: 16px;
  box-sizing: border-box;
  background-color: var(--mf-background);
  position: relative;
  overflow: hidden;
}
.setup-overlay {
  position: absolute;
  top: 0;
  left: 0;
  width: 100%;
  height: 100%;
  background:
    radial-gradient(
      ellipse 65% 45% at 50% -8%,
      rgba(var(--mf-primary-rgb), 0.12) 0%,
      transparent 70%
    ),
    radial-gradient(circle at 88% 86%, rgba(var(--mf-accent-rgb), 0.08) 0%, transparent 50%);
  pointer-events: none;
}
[data-theme='light'] .setup-overlay,
html.light .setup-overlay {
  background:
    radial-gradient(
      ellipse 65% 45% at 50% -8%,
      rgba(var(--mf-primary-rgb), 0.07) 0%,
      transparent 70%
    ),
    radial-gradient(circle at 88% 86%, rgba(var(--mf-accent-rgb), 0.05) 0%, transparent 50%);
}
.setup-card {
  position: relative;
  overflow: hidden;
  width: min(440px, calc(100vw - 32px));
  max-width: 100%;
  box-sizing: border-box;
  z-index: 1;
  padding: 10px;
}
.setup-card::before {
  content: '';
  position: absolute;
  top: 0;
  left: 0;
  right: 0;
  height: 1px;
  background: linear-gradient(
    90deg,
    transparent,
    rgba(var(--mf-primary-rgb), 0.65),
    rgba(var(--mf-accent-rgb), 0.45),
    transparent
  );
  pointer-events: none;
}
.glass-panel {
  background: var(--mf-surface-card) !important;
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border: 1px solid var(--mf-border) !important;
  box-shadow: var(--mf-shadow-lg) !important;
}
:deep(.el-card__header) {
  border-bottom: 1px solid var(--mf-border);
  padding-bottom: 20px;
}
.card-header {
  text-align: center;
}
.brand-badge {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 4px 12px;
  border-radius: 9999px;
  background: var(--mf-primary-light);
  border: 1px solid var(--mf-primary-border);
  color: var(--mf-primary);
  font-size: 12px;
  font-weight: 500;
  margin-bottom: 12px;
}
.pulse-dot {
  width: 6px;
  height: 6px;
  border-radius: 50%;
  background-color: var(--mf-primary);
  box-shadow: var(--mf-shadow-glow);
}
.setup-brand-header {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 12px;
}
.app-title {
  margin: 0;
  font-family: var(--mf-font-serif);
  font-size: 28px;
  font-weight: 600;
  color: var(--mf-text-main);
  letter-spacing: -0.02em;
}
.subtitle {
  margin: 8px 0 0;
  color: var(--mf-text-muted);
  font-size: 14px;
}
.setup-form {
  margin-top: 20px;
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
  margin-top: 30px;
  margin-bottom: 0;
}
.submit-btn {
  width: 100%;
  height: 44px;
  font-size: 15px;
  font-weight: 600;
  border-radius: var(--mf-radius-md);
}

:deep(.el-divider__text) {
  color: var(--mf-text-muted);
  font-size: 13px;
  background: transparent !important;
}
</style>
