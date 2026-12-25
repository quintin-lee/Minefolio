<template>
  <div class="mobile-layout">
    <header class="mobile-top-bar">
      <LedgerSelector class="mobile-ledger" />
      <div class="top-bar-actions">
        <SyncStatusBanner
          :is-online="isOnline"
          :pending-count="syncStore.activePendingCount"
          :conflict-count="syncStore.conflicts.length"
          :syncing="syncStore.syncing"
          @click="syncStore.syncNow()"
        />
        <NotificationBell mode="mobile" />
        <AmountMaskToggle />
      </div>
    </header>
    <button
      v-if="dbWarningText"
      type="button"
      class="mobile-db-warning"
      @click="router.push('/m/settings')"
    >
      <Icon icon="ph:warning-circle-fill" class="db-warning-icon" />
      <span>{{ dbWarningText }}</span>
      <Icon icon="ph:arrow-right" class="db-warning-arrow" />
    </button>
    <main class="mobile-content" :class="{ 'full-bleed': route.meta.fullBleed }">
      <router-view v-slot="{ Component, route: viewRoute }">
        <transition name="mf-page" mode="out-in">
          <component :is="Component" :key="`${routerViewKey}-${viewRoute.fullPath}`" />
        </transition>
      </router-view>
    </main>
    <nav class="tab-bar">
      <button
        v-for="tab in tabs"
        :key="tab.name"
        class="tab-item"
        :class="{ active: isTabActive(tab.prefix) }"
        @click="go(tab)"
      >
        <Icon :icon="tab.icon" class="tab-icon" />
        <span>{{ tab.label }}</span>
      </button>
    </nav>
  </div>
</template>

<script setup lang="ts">
import { computed, ref, onMounted, onBeforeUnmount } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import LedgerSelector from '@/components/LedgerSelector.vue'
import { useCategoryStore } from '@/stores/category'
import { useMarketStore } from '@/stores/market'
import { useSyncStore } from '@/stores/sync'
import { getLocalDbStatus } from '@/db/local'
import { resetFinancialEntities } from '@/composables/useFinancialEntities'
import { t } from '@/utils/locale'
import AmountMaskToggle from '@/components/AmountMaskToggle.vue'
import NotificationBell from '@/components/NotificationBell.vue'
import SyncStatusBanner from '@/components/mobile/SyncStatusBanner.vue'

const route = useRoute()
const router = useRouter()
const categoryStore = useCategoryStore()
const marketStore = useMarketStore()
const syncStore = useSyncStore()
const routerViewKey = ref(0)
const isOnline = ref(typeof navigator !== 'undefined' ? navigator.onLine : true)
const localDbStatus = ref(getLocalDbStatus())
const dbWarningText = computed(() => {
  if (localDbStatus.value.decryptFailed) return t('viewsMobileCore.settings.localDbDecryptFailed')
  if (localDbStatus.value.quotaExceeded) return t('viewsMobileCore.settings.localDbQuotaExceeded')
  return ''
})

function refreshLocalDbStatus() {
  localDbStatus.value = getLocalDbStatus()
}

function handleOnline() {
  isOnline.value = true
  // 同步触发统一由 sync-network.ts 的 registerNetworkListeners 负责，此处只更新 UI 状态
}

function handleOffline() {
  isOnline.value = false
}

function handleLedgerChanged() {
  categoryStore.invalidate()
  marketStore.reset()
  resetFinancialEntities()
  syncStore.syncNow()
  routerViewKey.value++
}

onMounted(() => {
  // 仅保留 UI 在线状态与账本切换处理；自动同步由 main-mobile.ts 注册的
  // registerNetworkListeners 统一负责（含 visibilitychange / online / Capacitor 状态变更）
  refreshLocalDbStatus()
  window.addEventListener('online', handleOnline)
  window.addEventListener('offline', handleOffline)
  window.addEventListener('minefolio:ledger-changed', handleLedgerChanged)
  window.addEventListener('minefolio:localdb-quota-exceeded', refreshLocalDbStatus)
})

onBeforeUnmount(() => {
  window.removeEventListener('online', handleOnline)
  window.removeEventListener('offline', handleOffline)
  window.removeEventListener('minefolio:ledger-changed', handleLedgerChanged)
  window.removeEventListener('minefolio:localdb-quota-exceeded', refreshLocalDbStatus)
})

const tabs = computed(() => [
  {
    name: 'dashboard',
    label: t('nav.dashboard'),
    icon: 'ph:squares-four-duotone',
    prefix: '/m/dashboard',
  },
  {
    name: 'expenses',
    label: t('nav.dailyExpenses'),
    icon: 'ph:receipt-duotone',
    prefix: '/m/expenses',
  },
  { name: 'ai', label: t('nav.aiChat'), icon: 'ph:sparkle-duotone', prefix: '/m/chat' },
  { name: 'assets', label: t('nav.assets'), icon: 'ph:vault-duotone', prefix: '/m/assets' },
  {
    name: 'reports',
    label: t('nav.reports'),
    icon: 'ph:presentation-chart-duotone',
    prefix: '/m/reports',
  },
  {
    name: 'settings',
    label: t('nav.settings'),
    icon: 'ph:sliders-horizontal-duotone',
    prefix: '/m/settings',
  },
])

function isTabActive(prefix: string): boolean {
  const path = route.path
  if (path.startsWith(prefix)) return true
  if (prefix === '/m/expenses' && path.startsWith('/m/transactions')) return true
  if (prefix === '/m/assets' && (path.startsWith('/m/holdings') || path.startsWith('/m/market')))
    return true
  if (
    prefix === '/m/settings' &&
    (path.startsWith('/m/plans') ||
      path.startsWith('/m/categories') ||
      path.startsWith('/m/news') ||
      path.startsWith('/m/notifications'))
  )
    return true
  return false
}

function go(tab: { prefix: string }) {
  router.push(tab.prefix)
}
</script>

<style scoped>
.mobile-layout {
  display: flex;
  flex-direction: column;
  height: 100vh;
  height: 100dvh;
  overflow: hidden;
  background: var(--mf-background);
}
.mobile-top-bar {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 14px;
  padding-top: calc(8px + env(safe-area-inset-top));
  padding-left: calc(14px + env(safe-area-inset-left));
  padding-right: calc(14px + env(safe-area-inset-right));
  background: var(--mf-surface);
  backdrop-filter: blur(14px);
  -webkit-backdrop-filter: blur(14px);
  border-bottom: 1px solid var(--mf-border);
  flex-shrink: 0;
  z-index: var(--mf-z-header, 20);
}
.top-bar-actions {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-shrink: 0;
}
.mobile-ledger {
  min-width: 0;
  flex: 1;
}
.mobile-ledger :deep(.ledger-selector-wrap) {
  margin-right: 0;
  max-width: 100%;
}
.mobile-ledger :deep(.current-ledger-btn) {
  padding: 4px 10px;
  max-width: 100%;
  min-height: 36px;
}
.mobile-ledger :deep(.ledger-name) {
  max-width: 110px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  font-size: 13px;
}
.mobile-ledger :deep(.current-ledger-btn .ledger-name),
.mobile-ledger :deep(.current-ledger-btn .caret) {
  display: inline-block;
}
.mobile-db-warning {
  display: flex;
  align-items: center;
  gap: 8px;
  width: 100%;
  padding: 8px 14px;
  padding-left: calc(14px + env(safe-area-inset-left));
  padding-right: calc(14px + env(safe-area-inset-right));
  border: none;
  border-bottom: 1px solid var(--mf-danger-border);
  background: var(--mf-danger-light);
  color: var(--mf-danger);
  font-size: 12px;
  line-height: 1.4;
  text-align: left;
  cursor: pointer;
  flex-shrink: 0;
}
.mobile-db-warning span {
  flex: 1;
  min-width: 0;
}
.db-warning-icon,
.db-warning-arrow {
  flex-shrink: 0;
  font-size: 15px;
}
.mobile-content {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  -webkit-overflow-scrolling: touch;
  padding: 14px;
  padding-left: calc(14px + env(safe-area-inset-left));
  padding-right: calc(14px + env(safe-area-inset-right));
  padding-bottom: 20px;
}
.mobile-content.full-bleed {
  padding: 0;
  overflow: hidden;
}
.tab-bar {
  position: relative;
  flex-shrink: 0;
  z-index: var(--mf-z-sidebar, 100);
  width: 100%;
  height: calc(56px + env(safe-area-inset-bottom));
  display: flex;
  background: var(--mf-surface);
  backdrop-filter: blur(14px);
  -webkit-backdrop-filter: blur(14px);
  border-top: 1px solid var(--mf-border);
  padding-bottom: env(safe-area-inset-bottom);
  padding-left: env(safe-area-inset-left);
  padding-right: env(safe-area-inset-right);
  box-sizing: border-box;
}
.tab-item {
  position: relative;
  flex: 1;
  min-width: 0;
  min-height: 44px;
  padding: 0 2px;
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  gap: 2px;
  background: none;
  border: none;
  color: var(--mf-text-muted);
  font-size: 11px;
  cursor: pointer;
  transition: color 0.2s ease;
}
.tab-item span {
  max-width: 100%;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  font-size: 11px;
  line-height: 1.2;
}
.tab-icon {
  font-size: 22px;
  transition:
    transform 0.2s cubic-bezier(0.34, 1.56, 0.64, 1),
    filter 0.2s ease;
}
.tab-item.active {
  color: var(--mf-primary);
}
.tab-item.active::before {
  content: '';
  position: absolute;
  top: 0;
  width: 24px;
  height: 2px;
  border-radius: 0 0 2px 2px;
  background: linear-gradient(90deg, var(--mf-primary), var(--mf-accent));
}
.tab-item.active .tab-icon {
  transform: scale(1.1);
}
@media (prefers-reduced-motion: reduce) {
  .tab-item.active .tab-icon {
    transform: none;
  }
}
</style>
