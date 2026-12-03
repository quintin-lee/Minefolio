<template>
  <el-container class="layout-container" :class="{ 'is-sidebar-collapsed': isCollapsed }">
    <el-aside
      :width="isCollapsed ? '64px' : '260px'"
      class="aside"
      :class="{ 'is-open': mobileMenuOpen, 'is-collapsed': isCollapsed }"
    >
      <div class="logo" @click="goTo('/dashboard')">
        <AppLogo :size="32" :with-text="!isCollapsed" />
      </div>
      <el-menu
        :default-active="activeMenu"
        class="sidebar-menu"
        :collapse="isCollapsed"
        :collapse-transition="false"
      >
        <div class="nav-group-label">{{ t('navGroups.assetsOverview') }}</div>
        <el-menu-item index="/dashboard" @click="goTo('/dashboard')">
          <Icon icon="ph:squares-four-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.dashboard') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/assets" @click="goTo('/assets')">
          <Icon icon="ph:vault-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.assets') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/holdings" @click="goTo('/holdings')">
          <Icon icon="ph:trend-up-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.holdings') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/reports" @click="goTo('/reports')">
          <Icon icon="ph:presentation-chart-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.reports') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/market" @click="goTo('/market')">
          <Icon icon="ph:chart-line-up-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.market') }}</span></template
          >
        </el-menu-item>

        <div class="nav-group-label">{{ t('navGroups.incomeExpense') }}</div>
        <el-menu-item index="/transactions" @click="goTo('/transactions')">
          <Icon icon="ph:arrows-left-right-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.transactions') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/daily-expenses" @click="goTo('/daily-expenses')">
          <Icon icon="ph:receipt-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.dailyExpenses') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/plans" @click="goTo('/plans')">
          <Icon icon="ph:target-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.plans') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/categories" @click="goTo('/categories')">
          <Icon icon="ph:tree-structure-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.categories') }}</span></template
          >
        </el-menu-item>

        <div class="nav-group-label">{{ t('navGroups.aiSpace') }}</div>
        <el-menu-item index="/chat" @click="goTo('/chat')">
          <Icon icon="ph:sparkle-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.aiChat') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/skills" @click="goTo('/skills')">
          <Icon icon="ph:magic-wand-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.skills') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/mcp" @click="goTo('/mcp')">
          <Icon icon="ph:plugs-connected-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.mcp') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/news" @click="goTo('/news')">
          <Icon icon="ph:newspaper-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.news') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/ai-traces" @click="goTo('/ai-traces')">
          <Icon icon="ph:activity-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.aiTraces') }}</span></template
          >
        </el-menu-item>

        <div class="nav-group-label">{{ t('navGroups.system') }}</div>
        <el-menu-item index="/scheduler" @click="goTo('/scheduler')">
          <Icon icon="ph:clock-countdown-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.scheduler') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/audit-logs" @click="goTo('/audit-logs')">
          <Icon icon="ph:shield-check-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.auditLogs') }}</span></template
          >
        </el-menu-item>
        <el-menu-item index="/settings" @click="goTo('/settings')">
          <Icon icon="ph:sliders-horizontal-duotone" class="nav-icon" />
          <template #title
            ><span>{{ t('nav.settings') }}</span></template
          >
        </el-menu-item>
      </el-menu>
    </el-aside>

    <el-container class="main-container">
      <el-header class="header">
        <div class="header-left">
          <el-icon
            class="hamburger"
            :class="{ 'is-active': mobileMenuOpen }"
            @click="mobileMenuOpen = !mobileMenuOpen"
          >
            <Grid />
          </el-icon>
          <AppLogo :size="22" :with-text="false" class="header-mobile-logo" />
          <el-tooltip
            :content="isCollapsed ? t('common.expandMenu') : t('common.collapseMenu')"
            placement="bottom"
            :show-after="300"
          >
            <div class="collapse-btn" @click="toggleCollapse">
              <Icon icon="ph:sidebar-simple" class="collapse-icon" />
            </div>
          </el-tooltip>
          <div class="header-breadcrumb">
            <span v-if="currentNavGroup" class="breadcrumb-group">{{ currentNavGroup }}</span>
            <span v-if="currentNavGroup" class="breadcrumb-sep">/</span>
            <span class="page-title">{{ pageTitle }}</span>
          </div>
          <div class="search-command-btn" @click="commandPaletteVisible = true">
            <Icon icon="ph:magnifying-glass" class="search-btn-icon" />
            <span class="search-btn-placeholder">快速搜索...</span>
            <span class="shortcut-key">{{ isMac ? '⌘K' : 'Ctrl+K' }}</span>
          </div>
        </div>
        <div class="header-right">
          <el-tooltip :content="t('nav.quickAddHint')" placement="bottom" :show-after="300">
            <el-button
              type="primary"
              size="small"
              class="quick-add-btn"
              @click="quickRecordVisible = true"
            >
              <Icon icon="ph:plus-bold" class="btn-icon" />
              <span>{{ t('nav.quickAdd') }}</span>
            </el-button>
          </el-tooltip>
          <el-tooltip content="AI 助手 (⌘J / Ctrl+J)" placement="bottom" :show-after="300">
            <el-button
              size="small"
              class="copilot-toggle-btn"
              :class="{
                'is-active': copilotStore.isOpen,
                'is-streaming': chatStore.isStreaming && !copilotStore.isOpen,
              }"
              @click="copilotStore.toggle()"
            >
              <Icon icon="ph:sparkle-duotone" class="btn-icon" />
              <span>AI 助手</span>
            </el-button>
          </el-tooltip>
          <LedgerSelector />
          <NotificationBell />
          <AmountMaskToggle />
          <ThemeToggle />
          <el-dropdown trigger="click" @command="handleCommand">
            <div class="user-profile">
              <div class="avatar-circle">
                {{ auth.user?.username?.charAt(0).toUpperCase() || 'U' }}
              </div>
              <span class="username">{{ auth.user?.username }}</span>
              <el-icon><ArrowDown /></el-icon>
            </div>
            <template #dropdown>
              <el-dropdown-menu class="user-dropdown">
                <el-dropdown-item command="settings">
                  <el-icon><Setting /></el-icon>
                  {{ t('nav.changePassword') }}
                </el-dropdown-item>
                <el-dropdown-item command="logout" class="danger-item">
                  <el-icon><SwitchButton /></el-icon>
                  {{ t('nav.logout') }}
                </el-dropdown-item>
              </el-dropdown-menu>
            </template>
          </el-dropdown>
        </div>
      </el-header>

      <el-main class="main" :class="{ 'is-full-bleed': route.meta.fullBleed }">
        <router-view v-slot="{ Component, route: viewRoute }">
          <transition name="fade-transform" mode="out-in">
            <KeepAlive :key="routerViewKey" :include="['Categories']">
              <component :is="Component" :key="viewRoute.fullPath" />
            </KeepAlive>
          </transition>
        </router-view>
      </el-main>
    </el-container>

    <!-- 全局嵌入式 AI Copilot 侧栏 -->
    <CopilotSidebar />

    <!-- 全局快捷记账弹窗 -->
    <QuickRecordDialog v-model="quickRecordVisible" />

    <!-- 全局指令搜索面板 -->
    <CommandPalette
      v-model="commandPaletteVisible"
      @quick-record="quickRecordVisible = true"
      @open-copilot="copilotStore.open()"
    />
    />

    <!-- 响应式移动端抽屉遮罩 -->
    <div v-if="mobileMenuOpen" class="mobile-backdrop" @click="mobileMenuOpen = false" />
  </el-container>
</template>

<script setup lang="ts">
import { computed, ref, watch, onMounted, onBeforeUnmount } from 'vue'
import { Grid } from '@element-plus/icons-vue'
import { Icon } from '@iconify/vue'
import { useRouter, useRoute } from 'vue-router'
import { ElMessage } from 'element-plus'
import { useAuthStore } from '@/stores/auth'
import { useCategoryStore } from '@/stores/category'
import { useMarketStore } from '@/stores/market'
import { useChatStore } from '@/stores/chat'
import { useCopilotStore, type CopilotPageKey } from '@/stores/copilot'
import { resetFinancialEntities } from '@/composables/useFinancialEntities'
import { t } from '@/utils/locale'
import LedgerSelector from '@/components/LedgerSelector.vue'
import NotificationBell from '@/components/NotificationBell.vue'
import ThemeToggle from '@/components/ThemeToggle.vue'
import AmountMaskToggle from '@/components/AmountMaskToggle.vue'
import QuickRecordDialog from '@/components/QuickRecordDialog.vue'
import CommandPalette from '@/components/CommandPalette.vue'
import CopilotSidebar from '@/components/copilot/CopilotSidebar.vue'
import AppLogo from '@/components/AppLogo.vue'

const router = useRouter()
const route = useRoute()
const auth = useAuthStore()
const categoryStore = useCategoryStore()
const marketStore = useMarketStore()
const chatStore = useChatStore()
const copilotStore = useCopilotStore()

const activeMenu = computed(() => {
  if (route.path.startsWith('/assets/')) return '/assets'
  if (route.path.startsWith('/ai-traces/')) return '/ai-traces'
  return route.path
})
const mobileMenuOpen = ref(false)
const isCollapsed = ref(localStorage.getItem('sidebar_collapsed') === 'true')
const quickRecordVisible = ref(false)
const commandPaletteVisible = ref(false)
const routerViewKey = ref(0)
const isMac = typeof navigator !== 'undefined' && /Mac|iPod|iPhone|iPad/.test(navigator.userAgent)

function toggleCollapse() {
  isCollapsed.value = !isCollapsed.value
  localStorage.setItem('sidebar_collapsed', String(isCollapsed.value))
}

function handleResize() {
  if (window.innerWidth >= 768) mobileMenuOpen.value = false
}

function handleLedgerChanged() {
  categoryStore.invalidate()
  marketStore.reset()
  resetFinancialEntities()
  routerViewKey.value++
}

function handleKeydown(e: KeyboardEvent) {
  if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'k') {
    e.preventDefault()
    commandPaletteVisible.value = !commandPaletteVisible.value
    return
  }
  if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'j') {
    const target = e.target as HTMLElement | null
    if (e.isComposing) return
    if (
      target &&
      (target.tagName === 'INPUT' || target.tagName === 'TEXTAREA' || target.isContentEditable)
    ) {
      if (!copilotStore.isOpen) return
    }
    e.preventDefault()
    copilotStore.toggle()
    return
  }
  if (!e.ctrlKey && !e.metaKey && !e.altKey && (e.key === 'n' || e.key === 'N')) {
    const target = e.target as HTMLElement
    if (
      target &&
      (target.tagName === 'INPUT' || target.tagName === 'TEXTAREA' || target.isContentEditable)
    ) {
      return
    }
    e.preventDefault()
    quickRecordVisible.value = true
  }
}

onMounted(() => {
  window.addEventListener('resize', handleResize)
  window.addEventListener('keydown', handleKeydown)
  window.addEventListener('minefolio:ledger-changed', handleLedgerChanged)
  handleResize()
})
onBeforeUnmount(() => {
  window.removeEventListener('resize', handleResize)
  window.removeEventListener('keydown', handleKeydown)
  window.removeEventListener('minefolio:ledger-changed', handleLedgerChanged)
})

const ROUTE_FALLBACK_MAP: Record<
  string,
  { page_key: CopilotPageKey; label: string; prompts: string[] }
> = {
  Assets: {
    page_key: 'assets',
    label: '资产账户',
    prompts: ['总结当前各账户资产分布与流动性', '排查是否有闲置或低效资金'],
  },
  Transactions: {
    page_key: 'transactions',
    label: '交易明细',
    prompts: ['梳理近期主要买卖交易记录', '统计近期手续费与交易频次'],
  },
  Plans: {
    page_key: 'plans',
    label: '定投计划与现金流',
    prompts: ['检查本月待执行定投与固定账单', '评估当前储蓄目标达成进度'],
  },
  Market: {
    page_key: 'market',
    label: '市场行情',
    prompts: ['结合当前市场行情分析主要指数走势', '总结主要外币近期汇率变化'],
  },
  Categories: {
    page_key: 'categories',
    label: '分类与标签',
    prompts: ['分析现有收支分类体系是否合理'],
  },
  News: {
    page_key: 'news',
    label: '财经早报',
    prompts: ['结合最新财经早报分析对我持仓的潜在影响'],
  },
}

watch(
  () => route.name,
  (name) => {
    const meta = name ? ROUTE_FALLBACK_MAP[String(name)] : undefined
    if (!meta) {
      copilotStore.setFallbackRegistration(null)
      return
    }
    copilotStore.setFallbackRegistration({
      context: { page_key: meta.page_key },
      label: meta.label,
      suggestions: meta.prompts.map((p, idx) => ({
        id: `fallback-${meta.page_key}-${idx}`,
        label: p,
        mode: 'send',
        prompt: p,
      })),
    })
  },
  { immediate: true },
)

function goTo(path: string) {
  mobileMenuOpen.value = false
  router.push(path)
}

const routeMetaMap = computed<Record<string, { title: string; group: string }>>(() => ({
  '/dashboard': { title: t('nav.dashboard'), group: t('navGroups.assetsOverview') },
  '/assets': { title: t('nav.assets'), group: t('navGroups.assetsOverview') },
  '/holdings': { title: t('nav.holdings'), group: t('navGroups.assetsOverview') },
  '/reports': { title: t('nav.reports'), group: t('navGroups.assetsOverview') },
  '/market': { title: t('nav.market'), group: t('navGroups.assetsOverview') },
  '/transactions': { title: t('nav.transactions'), group: t('navGroups.incomeExpense') },
  '/daily-expenses': { title: t('nav.dailyExpenses'), group: t('navGroups.incomeExpense') },
  '/plans': { title: t('nav.plans'), group: t('navGroups.incomeExpense') },
  '/categories': { title: t('nav.categories'), group: t('navGroups.incomeExpense') },
  '/chat': { title: t('nav.aiChat'), group: t('navGroups.aiSpace') },
  '/skills': { title: t('nav.skills'), group: t('navGroups.aiSpace') },
  '/mcp': { title: t('nav.mcp'), group: t('navGroups.aiSpace') },
  '/news': { title: t('nav.news'), group: t('navGroups.aiSpace') },
  '/ai-traces': { title: t('nav.aiTraces'), group: t('navGroups.aiSpace') },
  '/scheduler': { title: t('nav.scheduler'), group: t('navGroups.system') },
  '/notifications': { title: t('nav.notifications'), group: t('navGroups.system') },
  '/audit-logs': { title: t('nav.auditLogs'), group: t('navGroups.system') },
  '/settings': { title: t('nav.settings'), group: t('navGroups.system') },
}))

const currentNavGroup = computed(() => {
  if (route.path.startsWith('/assets/')) return t('navGroups.assetsOverview')
  if (route.path.startsWith('/ai-traces/')) return t('navGroups.aiSpace')
  return routeMetaMap.value[route.path]?.group || ''
})

const pageTitle = computed(() => {
  if (route.path.startsWith('/assets/')) return t('nav.assets')
  if (route.path.startsWith('/ai-traces/')) return t('nav.aiTraces')
  return routeMetaMap.value[route.path]?.title || 'Minefolio'
})

async function handleCommand(cmd: string) {
  if (cmd === 'settings') {
    router.push('/settings')
  } else if (cmd === 'logout') {
    await auth.logout()
    ElMessage.success(t('common.logoutSuccess'))
    router.push('/login')
  }
}
</script>

<style scoped>
.layout-container {
  --mf-sidebar-width: 260px;
  height: 100vh;
  height: 100dvh;
  overflow: hidden;
}
.layout-container.is-sidebar-collapsed {
  --mf-sidebar-width: 64px;
}
.aside {
  background: linear-gradient(
    180deg,
    var(--mf-background) 0%,
    color-mix(in srgb, var(--mf-background) 70%, var(--mf-primary)) 100%
  );
  height: 100%;
  min-height: 0;
  overflow-y: auto;
  box-shadow: var(--mf-shadow-md);
  z-index: 10;
  display: flex;
  flex-direction: column;
  transition: width 0.25s cubic-bezier(0.4, 0, 0.2, 1);
  overflow-x: hidden;
}
.aside.is-collapsed .logo {
  padding: 0;
  justify-content: center;
}
.aside.is-collapsed .nav-group-label {
  font-size: 0;
  height: 1px;
  padding: 0;
  margin: 10px 12px;
  background: var(--mf-border-subtle);
  overflow: hidden;
}
.aside.is-collapsed .nav-group-label:first-child {
  display: none;
}
.logo {
  height: 64px;
  flex-shrink: 0;
  display: flex;
  align-items: center;
  padding: 0 20px;
  cursor: pointer;
  color: var(--mf-text-main);
  border-bottom: 1px solid var(--mf-border);
  transition: padding 0.25s cubic-bezier(0.4, 0, 0.2, 1);
}
.sidebar-menu {
  border-right: none;
  background: transparent;
  padding: 8px 8px;
  flex: 1;
}
.nav-group-label {
  font-size: 11px;
  font-weight: 600;
  text-transform: uppercase;
  letter-spacing: 0.6px;
  color: var(--mf-text-placeholder);
  padding: 10px 12px 4px;
  line-height: 14px;
  user-select: none;
}
.nav-group-label:first-child {
  padding-top: 4px;
}
.sidebar-menu :deep(.el-menu-item) {
  color: var(--mf-text-muted);
  border-radius: var(--mf-radius-md);
  margin-bottom: 2px;
  height: 36px;
  line-height: 36px;
  font-weight: 500;
  transition: var(--mf-transition);
}
.sidebar-menu :deep(.el-menu-item .el-icon) {
  font-size: 18px;
  margin-right: 10px;
}
.sidebar-menu :deep(.nav-icon) {
  font-size: 19px;
  margin-right: 12px;
  color: currentColor;
  opacity: 0.85;
  transition:
    transform 0.2s cubic-bezier(0.34, 1.56, 0.64, 1),
    filter 0.2s ease,
    opacity 0.2s ease,
    color 0.2s ease;
}
.sidebar-menu :deep(.el-menu-item:hover .nav-icon) {
  opacity: 1;
  transform: scale(1.12);
  color: var(--mf-primary);
}
.sidebar-menu :deep(.el-menu-item.is-active .nav-icon) {
  opacity: 1;
  color: var(--mf-primary);
  filter: drop-shadow(0 0 6px var(--mf-primary-light));
}
.sidebar-menu :deep(.el-menu-item:hover) {
  color: var(--mf-text-main);
  background: var(--mf-surface-hover) !important;
}
.sidebar-menu :deep(.el-menu-item.is-active) {
  color: var(--mf-primary) !important;
  background: var(--mf-primary-light) !important;
  font-weight: 600;
  position: relative;
}
.sidebar-menu :deep(.el-menu-item.is-active::before) {
  content: '';
  position: absolute;
  left: 0;
  top: 15%;
  height: 70%;
  width: 3px;
  background: var(--mf-primary);
  border-radius: 0 2px 2px 0;
}

.sidebar-menu.el-menu--collapse {
  width: 64px;
  padding: 10px 6px;
}
.sidebar-menu.el-menu--collapse :deep(.el-menu-item) {
  padding: 0 !important;
  justify-content: center;
  text-align: center;
}
.sidebar-menu.el-menu--collapse :deep(.nav-icon) {
  margin-right: 0;
}
.sidebar-menu.el-menu--collapse :deep(.el-menu-item.is-active::before) {
  left: 0;
  width: 3px;
}

@media (max-height: 780px) {
  .sidebar-menu {
    padding: 4px 8px;
  }
  .nav-group-label {
    padding: 6px 12px 2px;
  }
  .sidebar-menu :deep(.el-menu-item) {
    height: 31px;
    line-height: 31px;
    font-size: 13px;
  }
}

.main-container {
  display: flex;
  flex-direction: column;
  flex: 1;
  min-width: 0;
  height: 100%;
  min-height: 0;
  overflow: hidden;
}
.header {
  background: var(--mf-surface);
  backdrop-filter: blur(16px);
  -webkit-backdrop-filter: blur(16px);
  height: 64px;
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 0 28px;
  box-shadow: var(--mf-shadow-sm);
  border-bottom: 1px solid var(--mf-border);
  z-index: 5;
}
.header-left {
  display: flex;
  align-items: center;
}
.header-right {
  display: flex;
  align-items: center;
  gap: 12px;
}
.quick-add-btn {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-weight: 600;
  border-radius: var(--mf-radius-md);
  padding: 0 14px;
  height: 34px;
  background: linear-gradient(
    135deg,
    var(--mf-primary) 0%,
    var(--mf-primary-hover) 100%
  ) !important;
  border: none !important;
  box-shadow: 0 2px 10px rgba(59, 130, 246, 0.35) !important;
  transition: var(--mf-transition) !important;
}
.quick-add-btn:hover {
  box-shadow: 0 4px 16px rgba(59, 130, 246, 0.5) !important;
  transform: translateY(-1px);
}
.quick-add-btn:active {
  transform: translateY(0) scale(0.98);
}
.quick-add-btn .btn-icon {
  font-size: 14px;
}
.collapse-btn {
  display: flex;
  align-items: center;
  justify-content: center;
  width: 34px;
  height: 34px;
  border-radius: var(--mf-radius-md);
  cursor: pointer;
  color: var(--mf-text-muted);
  margin-right: 14px;
  transition: var(--mf-transition);
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
}
.collapse-btn:hover {
  color: var(--mf-primary);
  background: var(--mf-surface-hover);
  border-color: var(--mf-border-hover);
}
.collapse-icon {
  font-size: 19px;
}
.header-breadcrumb {
  display: flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
}
.breadcrumb-group {
  font-size: 13px;
  font-weight: 500;
  color: var(--mf-text-muted);
  white-space: nowrap;
}
.breadcrumb-sep {
  font-size: 12px;
  color: var(--mf-text-placeholder);
  user-select: none;
}
.page-title {
  font-size: 13px;
  font-weight: 600;
  color: var(--mf-text-regular);
  margin: 0;
  white-space: nowrap;
  flex-shrink: 0;
}
.search-command-btn {
  display: flex;
  align-items: center;
  gap: 8px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border-subtle);
  border-radius: var(--mf-radius-md);
  padding: 5px 10px;
  cursor: pointer;
  margin-left: 16px;
  transition: all 0.15s ease;
  user-select: none;
  min-width: 0;
  flex-shrink: 1;
}
.search-command-btn:hover {
  border-color: var(--mf-primary);
  background: var(--mf-surface-hover);
}
.search-btn-icon {
  font-size: 15px;
  color: var(--mf-text-muted);
}
.search-btn-placeholder {
  font-size: 12px;
  color: var(--mf-text-muted);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
  min-width: 0;
}
.shortcut-key {
  white-space: nowrap;
  font-size: 10px;
  font-family: var(--mf-font-mono);
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border-subtle);
  padding: 1px 5px;
  border-radius: 3px;
  color: var(--mf-text-muted);
}
.user-profile {
  display: flex;
  align-items: center;
  gap: 10px;
  cursor: pointer;
  padding: 4px 10px;
  border-radius: 30px;
  transition: var(--mf-transition);
  border: 1px solid transparent;
}
.user-profile:hover {
  background: var(--mf-surface-hover);
  border-color: var(--mf-border);
}
.avatar-circle {
  width: 32px;
  height: 32px;
  border-radius: 50%;
  background: linear-gradient(135deg, var(--mf-primary) 0%, var(--mf-accent) 100%);
  color: white;
  display: flex;
  align-items: center;
  justify-content: center;
  font-weight: 600;
  font-size: 14px;
  box-shadow: 0 2px 8px rgba(59, 130, 246, 0.35);
}
.username {
  font-weight: 500;
  color: var(--mf-text-regular);
  font-size: 14px;
}
.user-dropdown .danger-item {
  color: var(--mf-danger);
}
.user-dropdown .danger-item:hover {
  background-color: var(--mf-danger-light);
  color: var(--mf-danger);
}
.main {
  padding: 24px 28px;
  padding-bottom: 28px;
  background-color: var(--mf-background);
  flex: 1 1 0%;
  min-height: 0;
  overflow-y: auto;
  scrollbar-gutter: stable;
  scrollbar-width: thin;
  scrollbar-color: rgba(148, 163, 184, 0.45) transparent;
  display: flex;
  flex-direction: column;
}
.main:not(.is-full-bleed) > :deep(*) {
  width: 100%;
  max-width: var(--mf-content-max-width, 1600px);
  margin-inline: auto;
}
.main.is-full-bleed {
  padding: 0;
  overflow: hidden;
}
.fade-transform-enter-active {
  transition:
    opacity 0.12s cubic-bezier(0.4, 0, 0.2, 1),
    transform 0.12s cubic-bezier(0.4, 0, 0.2, 1);
}
.fade-transform-leave-active {
  transition:
    opacity 0.08s cubic-bezier(0.4, 0, 0.2, 1),
    transform 0.08s cubic-bezier(0.4, 0, 0.2, 1);
}
.fade-transform-enter-from {
  opacity: 0;
  transform: translateY(4px);
}
.fade-transform-leave-to {
  opacity: 0;
  transform: translateY(-4px);
}
.page-loading {
  display: flex;
  align-items: center;
  justify-content: center;
  height: 200px;
  color: #64748b;
  font-size: 14px;
}

.hamburger {
  display: none;
  font-size: 22px;
  cursor: pointer;
  color: var(--mf-text-muted);
  padding: 4px;
  margin-right: 12px;
  transition: color 0.2s;
}
.hamburger.is-active {
  color: var(--mf-primary);
}
.hamburger:hover {
  color: var(--mf-text-main);
}
.header-mobile-logo {
  display: none;
}

@media (max-width: 1024px) {
  .search-btn-placeholder,
  .shortcut-key {
    display: none;
  }
  .search-command-btn {
    padding: 6px 8px;
    margin-left: 12px;
  }
}

@media (max-width: 768px) {
  .layout-container,
  .layout-container.is-sidebar-collapsed {
    --mf-sidebar-width: 0px;
  }
  .search-command-btn {
    display: none;
  }
  .quick-add-btn span {
    display: none;
  }
  .quick-add-btn {
    padding: 6px !important;
  }
  .header-left {
    min-width: 0;
    gap: 6px;
  }
  .header-right {
    gap: 6px;
  }
  .breadcrumb-group,
  .breadcrumb-sep {
    display: none;
  }
  .page-title {
    font-size: 15px;
    font-weight: 600;
    color: var(--mf-text-main);
    margin: 0;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .header-mobile-logo {
    display: inline-flex;
    margin-right: 8px;
  }
  .aside {
    position: fixed;
    left: -260px;
    top: 0;
    height: 100vh;
    height: 100dvh;
    z-index: var(--mf-z-sidebar, 100);
    transition: left 0.3s ease;
  }
  .aside.is-open {
    left: 0;
  }
  .collapse-btn {
    display: none;
  }
  .hamburger {
    display: flex;
    align-items: center;
  }
  .main {
    padding: 16px;
    width: 100%;
  }
  .header {
    padding: 0 16px;
  }
  .username {
    display: none;
  }
}

.mobile-backdrop {
  position: fixed;
  inset: 0;
  background: var(--el-mask-color);
  backdrop-filter: blur(4px);
  -webkit-backdrop-filter: blur(4px);
  z-index: var(--mf-z-backdrop, 90);
  animation: fadeIn 0.2s ease;
}

.copilot-toggle-btn.is-active {
  color: var(--el-color-primary);
  border-color: var(--el-color-primary-light-5);
  background: var(--el-color-primary-light-9);
}

.copilot-toggle-btn.is-streaming {
  animation: copilotPulse 1.6s ease-in-out infinite;
}

@keyframes copilotPulse {
  0%,
  100% {
    box-shadow: 0 0 0 0 rgba(59, 130, 246, 0.25);
  }
  50% {
    box-shadow: 0 0 0 4px rgba(59, 130, 246, 0.12);
  }
}
</style>
