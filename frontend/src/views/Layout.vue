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
            <span class="search-btn-placeholder">{{ t('viewsCore.layoutQuickSearch') }}</span>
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
          <el-tooltip
            :content="`${t('nav.aiChat')} (⌘J / Ctrl+J)`"
            placement="bottom"
            :show-after="300"
          >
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
              <span>{{ t('nav.aiChat') }}</span>
            </el-button>
          </el-tooltip>
          <LedgerSelector />
          <span class="header-divider" aria-hidden="true" />
          <div class="header-utility-group">
            <NotificationBell />
            <AmountMaskToggle />
            <ThemeToggle />
          </div>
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
          <transition name="mf-page" mode="out-in">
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
  { page_key: CopilotPageKey; labelKey: string; promptKeys: string[] }
> = {
  Assets: {
    page_key: 'assets',
    labelKey: 'viewsCore.layoutFallback.assetsLabel',
    promptKeys: ['viewsCore.layoutFallback.assetsP1', 'viewsCore.layoutFallback.assetsP2'],
  },
  Transactions: {
    page_key: 'transactions',
    labelKey: 'viewsCore.layoutFallback.txLabel',
    promptKeys: ['viewsCore.layoutFallback.txP1', 'viewsCore.layoutFallback.txP2'],
  },
  Plans: {
    page_key: 'plans',
    labelKey: 'viewsCore.layoutFallback.plansLabel',
    promptKeys: ['viewsCore.layoutFallback.plansP1', 'viewsCore.layoutFallback.plansP2'],
  },
  Market: {
    page_key: 'market',
    labelKey: 'viewsCore.layoutFallback.marketLabel',
    promptKeys: ['viewsCore.layoutFallback.marketP1', 'viewsCore.layoutFallback.marketP2'],
  },
  Categories: {
    page_key: 'categories',
    labelKey: 'viewsCore.layoutFallback.catLabel',
    promptKeys: ['viewsCore.layoutFallback.catP1'],
  },
  News: {
    page_key: 'news',
    labelKey: 'viewsCore.layoutFallback.newsLabel',
    promptKeys: ['viewsCore.layoutFallback.newsP1'],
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
      label: t(meta.labelKey),
      suggestions: meta.promptKeys.map((pk, idx) => {
        const text = t(pk)
        return {
          id: `fallback-${meta.page_key}-${idx}`,
          label: text,
          mode: 'send',
          prompt: text,
        }
      }),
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

<style scoped src="@/styles/layout.css"></style>
