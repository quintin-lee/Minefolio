<template>
  <div class="login-container">
    <canvas ref="canvasRef" class="particle-canvas"></canvas>
    <div class="login-overlay"></div>

    <div class="hud-frame">
      <span class="hud-corner hud-corner-tl"></span>
      <span class="hud-corner hud-corner-tr"></span>
      <span class="hud-corner hud-corner-bl"></span>
      <span class="hud-corner hud-corner-br"></span>

      <el-card class="login-card glass-panel fade-in">
        <template #header>
          <div class="card-header">
            <div class="login-brand-header">
              <AppLogo :size="44" />
              <h2 class="app-title">Minefolio</h2>
            </div>
            <p class="subtitle">{{ t('login.subtitle') }}</p>
            <div class="status-line">
              <span class="status-dot"></span>
              <span class="status-text">{{ statusText }}</span>
              <span class="status-cursor"></span>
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
  statusText.value = isRegister.value ? 'REGISTRATION_MODE' : 'AUTHENTICATION'
}

function handleBackToPassword() {
  isTwoFactorStep.value = false
  tempToken.value = ''
  twoFactorCode.value = ''
  clear2FaTempSession()
  statusText.value = 'AUTHENTICATION'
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
          statusText.value = '2FA_CHALLENGE'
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

/* ---------- 科技感装饰: 状态指示灯 + 粒子网络 ---------- */

const statusText = ref('INITIALIZING')
let statusTimer = 0

const canvasRef = ref<HTMLCanvasElement | null>(null)

interface Particle {
  x: number
  y: number
  vx: number
  vy: number
  r: number
  purple: boolean
}

const LINK_DIST = 130
const MAX_PARTICLES = 110
const CYAN = '0, 212, 255'
const PURPLE = '124, 58, 237'

let ctx: CanvasRenderingContext2D | null = null
let particles: Particle[] = []
let rafId = 0
let resizeTimer = 0
let isUnmounted = false
let dpr = 1
const mouse = { x: -9999, y: -9999 }

function seedParticles(canvas: HTMLCanvasElement) {
  const count = Math.min(
    MAX_PARTICLES,
    Math.floor((canvas.width * canvas.height) / (16000 * dpr * dpr)),
  )
  particles = Array.from({ length: count }, () => ({
    x: Math.random() * canvas.width,
    y: Math.random() * canvas.height,
    vx: (Math.random() - 0.5) * 0.5 * dpr,
    vy: (Math.random() - 0.5) * 0.5 * dpr,
    r: (Math.random() * 1.5 + 0.8) * dpr,
    purple: Math.random() < 0.14,
  }))
}

function initCanvas() {
  const canvas = canvasRef.value
  if (!canvas) return
  dpr = Math.min(window.devicePixelRatio || 1, 2)
  canvas.width = window.innerWidth * dpr
  canvas.height = window.innerHeight * dpr
  ctx = canvas.getContext('2d')
  if (!ctx) return
  seedParticles(canvas)
}

function drawFrame() {
  if (isUnmounted) return
  const canvas = canvasRef.value
  if (!ctx || !canvas) return
  ctx.clearRect(0, 0, canvas.width, canvas.height)
  const dist = LINK_DIST * dpr

  for (const p of particles) {
    p.x += p.vx
    p.y += p.vy
    if (p.x < 0 || p.x > canvas.width) p.vx *= -1
    if (p.y < 0 || p.y > canvas.height) p.vy *= -1
  }

  // 连接线 (节点间 + 鼠标附近)
  ctx.lineWidth = dpr
  for (let i = 0; i < particles.length; i++) {
    const a = particles[i]!
    for (let j = i + 1; j < particles.length; j++) {
      const b = particles[j]!
      const dx = a.x - b.x
      const dy = a.y - b.y
      const d2 = dx * dx + dy * dy
      if (d2 < dist * dist) {
        const alpha = (1 - Math.sqrt(d2) / dist) * 0.32
        ctx.strokeStyle = `rgba(${CYAN}, ${alpha})`
        ctx.beginPath()
        ctx.moveTo(a.x, a.y)
        ctx.lineTo(b.x, b.y)
        ctx.stroke()
      }
    }
    const mdx = a.x - mouse.x * dpr
    const mdy = a.y - mouse.y * dpr
    const md2 = mdx * mdx + mdy * mdy
    if (md2 < dist * dist) {
      const alpha = (1 - Math.sqrt(md2) / dist) * 0.4
      ctx.strokeStyle = `rgba(${PURPLE}, ${alpha})`
      ctx.beginPath()
      ctx.moveTo(a.x, a.y)
      ctx.lineTo(mouse.x * dpr, mouse.y * dpr)
      ctx.stroke()
    }
  }

  // 节点
  for (const p of particles) {
    ctx.beginPath()
    ctx.arc(p.x, p.y, p.r, 0, Math.PI * 2)
    ctx.fillStyle = p.purple ? `rgba(${PURPLE}, 0.7)` : `rgba(${CYAN}, 0.75)`
    ctx.fill()
  }

  rafId = requestAnimationFrame(drawFrame)
}

function startAnimation() {
  if (isUnmounted || rafId) return
  rafId = requestAnimationFrame(drawFrame)
}

function stopAnimation() {
  cancelAnimationFrame(rafId)
  rafId = 0
}

function onVisibilityChange() {
  if (isUnmounted) return
  if (document.hidden) stopAnimation()
  else startAnimation()
}

function onResize() {
  if (isUnmounted) return
  window.clearTimeout(resizeTimer)
  resizeTimer = window.setTimeout(() => {
    if (isUnmounted) return
    initCanvas()
  }, 200)
}

function onPointerMove(e: PointerEvent) {
  mouse.x = e.clientX
  mouse.y = e.clientY
}

onMounted(async () => {
  const saved2Fa = load2FaTempSession()
  if (saved2Fa) {
    tempToken.value = saved2Fa
    isTwoFactorStep.value = true
    statusText.value = '2FA_CHALLENGE'
  }

  // 状态指示灯: 初始化 → 在线
  statusTimer = window.setTimeout(() => {
    if (isUnmounted) return
    statusText.value = 'SYSTEM ONLINE'
  }, 900)

  try {
    const res = await authApi.getOAuthProviders()
    if (isUnmounted) return
    if (res && res.providers) {
      oauthProviders.value = res.providers
    }
  } catch {
    /* ignore optional oauth providers fetch failure */
  }

  if (isUnmounted) return

  const reducedMotion = window.matchMedia?.('(prefers-reduced-motion: reduce)')?.matches ?? false
  if (reducedMotion) return

  initCanvas()
  startAnimation()
  window.addEventListener('resize', onResize)
  window.addEventListener('pointermove', onPointerMove)
  document.addEventListener('visibilitychange', onVisibilityChange)
})

onBeforeUnmount(() => {
  isUnmounted = true
  window.clearTimeout(statusTimer)
  window.clearTimeout(resizeTimer)
  stopAnimation()
  window.removeEventListener('resize', onResize)
  window.removeEventListener('pointermove', onPointerMove)
  document.removeEventListener('visibilitychange', onVisibilityChange)
})
</script>

<style scoped>
.login-container {
  min-height: 100vh;
  min-height: 100dvh;
  display: flex;
  align-items: center;
  justify-content: center;
  padding: 16px;
  box-sizing: border-box;
  --login-bg-start: var(--mf-background);
  --login-bg-mid: color-mix(in srgb, var(--mf-background) 70%, var(--mf-primary));
  --login-bg-end: color-mix(in srgb, var(--mf-background) 60%, var(--mf-accent));
  --login-overlay-start: var(--mf-primary-light);
  --login-overlay-end: transparent;
  --login-card-bg: var(--mf-surface-card);
  --login-card-border: var(--mf-border);
  --login-card-shadow: var(--mf-shadow-lg);
  --login-text: var(--mf-text-regular);
  --login-muted: var(--mf-text-muted);
  --login-input-bg: var(--mf-surface-blank);
  --login-input-border: var(--mf-border);
  --login-input-text: var(--mf-text-main);
  --login-divider: var(--mf-border-subtle);
  --login-btn-bg: var(--mf-surface-muted);
  --login-btn-border: var(--mf-border);
  --login-btn-text: var(--mf-text-regular);
  --login-btn-hover-bg: var(--mf-surface-hover);
  --login-btn-hover-border: var(--mf-primary);
  --login-glow: var(--mf-primary);

  background: linear-gradient(
    135deg,
    var(--login-bg-start) 0%,
    var(--login-bg-mid) 50%,
    var(--login-bg-end) 100%
  );
  background-size: 400% 400%;
  animation: mf-gradient-shift 15s ease infinite;
  position: relative;
  overflow: hidden;
}
.particle-canvas {
  position: fixed;
  inset: 0;
  z-index: 0;
  pointer-events: none;
}

.login-overlay {
  position: absolute;
  top: 0;
  left: 0;
  width: 100%;
  height: 100%;
  z-index: 1;
  background:
    radial-gradient(circle at top right, var(--login-overlay-start), var(--login-overlay-end) 40%),
    radial-gradient(circle at bottom left, var(--login-overlay-start), var(--login-overlay-end) 40%);
  pointer-events: none;
}

/* HUD 四角框 */
.hud-frame {
  position: relative;
  z-index: 2;
}

.hud-corner {
  position: absolute;
  width: 26px;
  height: 26px;
  pointer-events: none;
  filter: drop-shadow(0 0 6px var(--mf-primary-light));
}

.hud-corner-tl,
.hud-corner-tr,
.hud-corner-bl,
.hud-corner-br {
  border-top-color: var(--login-glow);
  border-left-color: var(--login-glow);
  border-right-color: var(--login-glow);
  border-bottom-color: var(--login-glow);
}

.hud-corner-tl {
  top: -3px;
  left: -3px;
  border-top: 2px solid var(--login-glow);
  border-left: 2px solid var(--login-glow);
  border-top-left-radius: 10px;
}
.hud-corner-tr {
  top: -3px;
  right: -3px;
  border-top: 2px solid var(--login-glow);
  border-right: 2px solid var(--login-glow);
  border-top-right-radius: 10px;
}
.hud-corner-bl {
  bottom: -3px;
  left: -3px;
  border-bottom: 2px solid var(--login-glow);
  border-left: 2px solid var(--login-glow);
  border-bottom-left-radius: 10px;
}
.hud-corner-br {
  bottom: -3px;
  right: -3px;
  border-bottom: 2px solid var(--login-glow);
  border-right: 2px solid var(--login-glow);
  border-bottom-right-radius: 10px;
}

.hud-corner {
  animation: hudPulse 3s ease-in-out infinite;
}
.hud-corner-tr,
.hud-corner-bl {
  animation-delay: 1.5s;
}
@keyframes hudPulse {
  0%,
  100% {
    opacity: 1;
  }
  50% {
    opacity: 0.45;
  }
}

/* 扫描线扫过卡片 */
.hud-frame::after {
  content: '';
  position: absolute;
  top: 0;
  left: 0;
  width: 100%;
  height: 100%;
  border-radius: 12px;
  pointer-events: none;
  background: linear-gradient(
    180deg,
    transparent 0%,
    var(--mf-primary-light) 48%,
    transparent 100%
  );
  background-size: 100% 220px;
  background-repeat: no-repeat;
  background-position: 0 -220px;
  animation: scanSweep 7s ease-in-out infinite;
}
@keyframes scanSweep {
  0% {
    background-position: 0 -220px;
  }
  60%,
  100% {
    background-position: 0 110%;
  }
}

.login-card {
  width: min(420px, calc(100vw - 32px));
  max-width: 100%;
  box-sizing: border-box;
  padding: 10px;
}

.glass-panel {
  background: var(--login-card-bg) !important;
  backdrop-filter: blur(20px);
  -webkit-backdrop-filter: blur(20px);
  border: 1px solid var(--login-card-border) !important;
  box-shadow: var(--login-card-shadow) !important;
}

:deep(.el-card__header) {
  border-bottom: 1px solid var(--login-card-border);
  padding-bottom: 20px;
}

.card-header {
  text-align: center;
}

.login-brand-header {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 12px;
}

.app-title {
  margin: 0;
  font-size: 32px;
  font-weight: 700;
  background: linear-gradient(to right, var(--login-glow), var(--mf-accent));
  -webkit-background-clip: text;
  -webkit-text-fill-color: transparent;
  letter-spacing: 2px;
  animation: titleGlow 3.2s ease-in-out infinite;
}
@keyframes titleGlow {
  0%,
  100% {
    filter: drop-shadow(0 0 5px rgba(0, 212, 255, 0.25));
  }
  50% {
    filter: drop-shadow(0 0 16px rgba(0, 212, 255, 0.55));
  }
}

.subtitle {
  margin: 8px 0 0;
  color: var(--login-muted);
  font-size: 15px;
  letter-spacing: 3px;
}

.status-line {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 7px;
  margin-top: 12px;
  font-family: 'JetBrains Mono', ui-monospace, monospace;
  font-size: 11px;
  letter-spacing: 2px;
  color: var(--login-muted);
}

.status-dot {
  width: 6px;
  height: 6px;
  border-radius: 50%;
  background: var(--mf-success);
  box-shadow: 0 0 6px var(--mf-success);
  animation: dotPulse 2s ease-in-out infinite;
}
@keyframes dotPulse {
  0%,
  100% {
    opacity: 1;
  }
  50% {
    opacity: 0.35;
  }
}

.status-cursor {
  width: 7px;
  height: 12px;
  background: var(--login-glow);
  animation: cursorBlink 1.1s steps(1) infinite;
}
@keyframes cursorBlink {
  50% {
    opacity: 0;
  }
}

.login-form {
  margin-top: 20px;
}

:deep(.el-form-item__label) {
  color: var(--login-text);
  font-weight: 500;
}

:deep(.el-input__wrapper) {
  background-color: var(--login-input-bg) !important;
  box-shadow: 0 0 0 1px var(--login-input-border) inset !important;
}

:deep(.el-input__wrapper.is-focus) {
  box-shadow:
    0 0 0 1px var(--login-glow) inset,
    0 0 10px var(--mf-primary-light) !important;
}

:deep(.el-input__inner) {
  color: var(--login-input-text);
}

.submit-item {
  margin-top: 30px;
  margin-bottom: 0;
}

.submit-btn {
  position: relative;
  width: 100%;
  height: 44px;
  font-size: 16px;
  border-radius: 8px;
  letter-spacing: 1px;
  overflow: hidden;
}

.submit-btn::after {
  content: '';
  position: absolute;
  top: 0;
  left: -120%;
  width: 55%;
  height: 100%;
  background: linear-gradient(90deg, transparent, rgba(255, 255, 255, 0.35), transparent);
  transform: skewX(-20deg);
  transition: left 0.6s ease;
  pointer-events: none;
}
.submit-btn:hover::after {
  left: 130%;
}

.switch-mode {
  text-align: center;
  margin-top: 24px;
  color: var(--login-muted);
  font-size: 14px;
}

.switch-btn {
  font-size: 14px;
  font-weight: 600;
  color: var(--login-glow);
}
.switch-btn:hover {
  color: var(--mf-primary-hover);
}

.oauth-container {
  margin-top: 24px;
}

.oauth-divider {
  display: flex;
  align-items: center;
  text-align: center;
  margin-bottom: 16px;
}
.oauth-divider::before,
.oauth-divider::after {
  content: '';
  flex: 1;
  border-bottom: 1px solid var(--login-divider);
}
.oauth-divider span {
  padding: 0 10px;
  color: var(--login-muted);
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
  background: var(--login-btn-bg);
  border: 1px solid var(--login-btn-border);
  border-radius: 8px;
  color: var(--login-btn-text);
  font-size: 14px;
  cursor: pointer;
  transition: all 0.2s;
}
.oauth-btn:hover {
  background: var(--login-btn-hover-bg);
  border-color: var(--login-btn-hover-border);
  color: var(--mf-text-main);
  transform: translateY(-1px);
}
.oauth-icon {
  font-size: 16px;
}

.two-factor-hint {
  font-size: 13px;
  line-height: 1.6;
  color: var(--login-muted);
  margin-bottom: 16px;
  text-align: center;
}

/* 减少动态效果偏好 */
@media (prefers-reduced-motion: reduce) {
  .particle-canvas {
    display: none;
  }
  .hud-corner,
  .app-title,
  .status-dot,
  .status-cursor,
  .hud-frame::after {
    animation: none;
  }
}
</style>
