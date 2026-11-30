<template>
  <div class="login-mobile">
    <div class="brand-header">
      <AppLogo :size="44" :with-text="true" />
    </div>

    <!-- 服务端地址快捷设置入口 -->
    <div class="server-bar" role="button" tabindex="0" @click="showServerDialog = true">
      <el-icon class="server-bar-icon"><Connection /></el-icon>
      <div class="server-bar-info">
        <span class="server-bar-label">服务端：</span>
        <span class="server-bar-url">{{ displayUrl }}</span>
      </div>
      <el-tag size="small" :type="isCustom ? 'warning' : 'info'" class="server-bar-tag">
        {{ isCustom ? '自定义' : '默认' }}
      </el-tag>
      <el-icon class="server-bar-arrow"><ArrowRight /></el-icon>
    </div>

    <ServerConfigDialog v-model="showServerDialog" @saved="handleServerSaved" />

    <el-alert
      v-if="auth.isInitialized === false"
      title="系统尚未初始化"
      type="warning"
      description="检测到服务端尚未创建管理员账号，请先通过桌面端浏览器访问 /setup 完成系统初始设置后即可使用移动端。"
      show-icon
      :closable="false"
    />

    <div v-if="isTwoFactorStep" class="two-factor-mobile-box">
      <p class="two-factor-hint">
        当前账号已开启两步验证，请输入身份验证器动态码或 8 位应急备用码：
      </p>
      <el-form label-position="top" @submit.prevent>
        <el-form-item label="动态验证码 / 备用码">
          <div class="two-factor-input-row">
            <el-input
              v-model="twoFactorCode"
              placeholder="请输入 6 位动态验证码或备用码"
              size="large"
              autofocus
              autocomplete="one-time-code"
              autocapitalize="off"
              autocorrect="off"
              spellcheck="false"
              @keyup.enter="handle2FaSubmit"
            />
            <el-button type="info" plain size="large" class="paste-btn" @click="handlePasteCode">
              粘贴
            </el-button>
          </div>
        </el-form-item>
        <el-button type="primary" :loading="loading" class="submit-btn" @click="handle2FaSubmit">
          验证并登录
        </el-button>
        <div class="switch-mode-mobile">
          <el-button link type="info" @click="handleBackToPassword"> 返回密码登录 </el-button>
        </div>
      </el-form>
    </div>

    <el-form v-else :model="form" label-position="top" @submit.prevent="submit">
      <el-form-item label="用户名">
        <el-input
          v-model="form.username"
          placeholder="请输入用户名"
          autocapitalize="off"
          autocomplete="username"
        />
      </el-form-item>
      <el-form-item label="密码">
        <el-input
          v-model="form.password"
          type="password"
          show-password
          :placeholder="isRegister ? '请设置密码 (≥6位)' : '请输入密码'"
          :autocomplete="isRegister ? 'new-password' : 'current-password'"
          @keyup.enter="submit"
        />
      </el-form-item>
      <el-form-item v-if="isRegister" label="确认密码">
        <el-input
          v-model="form.confirmPassword"
          type="password"
          show-password
          placeholder="请再次输入密码"
          autocomplete="new-password"
          @keyup.enter="submit"
        />
      </el-form-item>
      <el-button type="primary" :loading="loading" class="submit-btn" @click="submit">
        {{ isRegister ? '注册并登录' : '登录系统' }}
      </el-button>

      <div class="switch-mode-mobile">
        <span>{{ isRegister ? '已有账号？' : '还没有账号？' }}</span>
        <el-button link type="primary" @click="isRegister = !isRegister">
          {{ isRegister ? '返回登录' : '立即注册' }}
        </el-button>
      </div>

      <div v-if="oauthProviders.length > 0" class="oauth-mobile-section">
        <div class="oauth-divider-mobile"><span>第三方登录</span></div>
        <button
          v-for="p in oauthProviders"
          :key="p.id"
          type="button"
          class="oauth-btn-mobile"
          @click="handleOAuth(p)"
        >
          {{ p.name }} 登录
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
import type { OAuthProvider } from '@/types'
import { buildOAuthAuthUrl } from '@/utils/oauth-state'
import {
  normalize2FaCode,
  save2FaTempSession,
  load2FaTempSession,
  clear2FaTempSession,
} from '@/utils/two-factor'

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
        ElMessage.success('已从剪贴板粘贴')
        return
      }
    }
  } catch {
    /* clipboard unavailable */
  }
  ElMessage.info('未能自动读取剪贴板，请长按输入框选择粘贴')
}

onMounted(async () => {
  await loadOAuthProviders()
  const saved = load2FaTempSession()
  if (saved) {
    tempToken.value = saved
    isTwoFactorStep.value = true
  }
})

function handleBackToPassword() {
  isTwoFactorStep.value = false
  twoFactorCode.value = ''
  tempToken.value = ''
  clear2FaTempSession()
}

async function submit() {
  if (!form.username || !form.password) return ElMessage.warning('请输入用户名和密码')
  if (isRegister.value) {
    if (form.password.length < 6) return ElMessage.warning('密码至少需6个字符')
    if (form.password !== form.confirmPassword) return ElMessage.warning('两次输入的密码不一致')
  }

  loading.value = true
  try {
    if (isRegister.value) {
      await auth.register(form.username, form.password)
      ElMessage.success('注册成功')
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
        ElMessage.info('请输入两步验证动态码或备用码')
        return
      }
      ElMessage.success('登录成功')
      router.replace('/m/dashboard')
    }
  } catch (e: any) {
    const isNetworkErr = isNetworkError(e)
    if (isNetworkErr) {
      ElMessage.error('无法连接到服务端，请点击上方“服务端”检查地址与网络')
    } else if (e?.crypto_failed) {
      ElMessage.error(
        '密码加密失败：当前环境不支持 WebCrypto，请确认服务端使用 HTTPS 或 localhost 访问',
      )
    } else {
      ElMessage.error(e?.response?.data?.message || (isRegister.value ? '注册失败' : '登录失败'))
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
    ElMessage.warning('验证会话已过期，请重新输入密码登录')
    handleBackToPassword()
    return
  }

  const cleanCode = normalize2FaCode(twoFactorCode.value)
  if (!cleanCode) {
    ElMessage.warning('请输入 6 位动态验证码或备用码')
    return
  }
  twoFactorCode.value = cleanCode
  loading.value = true
  try {
    await auth.verify2FaLogin(tempToken.value, cleanCode)
    clear2FaTempSession()
    ElMessage.success('登录成功')
    router.replace('/m/dashboard')
  } catch (e: any) {
    const isNetworkErr = isNetworkError(e)
    if (isNetworkErr) {
      ElMessage.error('无法连接到服务端，请点击上方“服务端”检查地址与网络')
    } else {
      // 2FA 失败时后端会返回 data.server_unix_ts + data.hint (时钟诊断)，一并展示
      const body = e?.response?.data
      const hint = body?.data?.hint as string | undefined
      const ts = body?.data?.server_unix_ts as number | undefined
      const base = body?.message || '动态验证码错误或备用码失效'
      const tsLine = ts ? `（服务端时间 ${new Date(ts * 1000).toLocaleString('zh-CN')}）` : ''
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
</style>
