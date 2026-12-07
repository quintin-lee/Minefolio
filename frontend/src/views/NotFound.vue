<template>
  <div class="not-found-container">
    <div class="not-found-content">
      <div class="not-found-medallion" aria-hidden="true">
        <Icon icon="ph:compass-duotone" />
      </div>
      <h1 class="error-code">404</h1>
      <h2 class="error-title">{{ t('viewsCore.notFoundTitle') }}</h2>
      <p class="error-desc">{{ t('viewsCore.notFoundDesc') }}</p>
      <div class="actions">
        <el-button size="large" @click="router.back()">{{ t('viewsCore.notFoundBack') }}</el-button>
        <el-button type="primary" size="large" @click="goHome">{{
          t('viewsCore.notFoundHome')
        }}</el-button>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()
const router = useRouter()

function goHome() {
  const isMobile =
    router.getRoutes().some((r) => r.path === '/m/dashboard') ||
    window.location.pathname.startsWith('/m')
  router.push(isMobile ? '/m/dashboard' : '/dashboard')
}
</script>

<style scoped>
.not-found-container {
  display: flex;
  align-items: center;
  justify-content: center;
  min-height: 100vh;
  min-height: 100dvh;
  background-color: var(--mf-background);
  background-image:
    radial-gradient(circle at 30% 25%, rgba(var(--mf-primary-rgb), 0.09), transparent 50%),
    radial-gradient(circle at 75% 75%, rgba(var(--mf-accent-rgb), 0.06), transparent 50%);
  color: var(--mf-text-main);
  padding: 24px;
}

.not-found-content {
  position: relative;
  overflow: hidden;
  text-align: center;
  max-width: 480px;
  width: 100%;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: var(--mf-radius-xl);
  padding: 40px 36px;
  box-shadow: var(--mf-shadow-lg);
}

.not-found-content::before {
  content: '';
  position: absolute;
  top: 0;
  left: 0;
  right: 0;
  height: 1px;
  background: linear-gradient(
    90deg,
    transparent,
    rgba(var(--mf-primary-rgb), 0.7),
    rgba(var(--mf-accent-rgb), 0.5),
    transparent
  );
}

.not-found-medallion {
  width: 56px;
  height: 56px;
  margin: 0 auto 14px;
  border-radius: 50%;
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 28px;
  color: var(--mf-primary);
  background: var(--mf-primary-light);
  border: 1px solid var(--mf-primary-border);
}

.error-code {
  font-size: 88px;
  font-weight: 800;
  font-family: var(--mf-font-mono);
  line-height: 1;
  margin: 0 0 14px;
  background: linear-gradient(135deg, var(--mf-primary) 0%, var(--mf-accent) 100%);
  -webkit-background-clip: text;
  -webkit-text-fill-color: transparent;
}

.error-title {
  font-family: var(--mf-font-serif);
  font-size: 22px;
  font-weight: 600;
  margin: 0 0 10px;
}

.error-desc {
  font-size: 14px;
  color: var(--mf-text-muted);
  margin: 0 0 26px;
  line-height: 1.5;
}

.actions {
  display: flex;
  justify-content: center;
  flex-wrap: wrap;
  gap: 10px;
}
</style>
