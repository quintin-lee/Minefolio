// frontend/src/router/mobile.ts
import { createRouter, createWebHistory } from 'vue-router'
import { useAuthStore } from '@/stores/auth'

const router = createRouter({
  history: createWebHistory(),
  routes: [
    {
      path: '/',
      redirect: '/m/dashboard',
    },
    {
      path: '/m/login',
      name: 'MobileLogin',
      component: () => import('@/views-mobile/LoginMobile.vue'),
      meta: { requiresAuth: false },
    },
    {
      path: '/oauth/callback',
      name: 'MobileOAuthCallback',
      component: () => import('@/views/OAuthCallback.vue'),
      meta: { public: true, requiresAuth: false },
    },
    {
      path: '/m',
      component: () => import('@/views-mobile/MobileLayout.vue'),
      meta: { requiresAuth: true },
      children: [
        { path: '', redirect: '/m/dashboard' },
        {
          path: 'dashboard',
          name: 'MobileDashboard',
          component: () => import('@/views-mobile/DashboardMobile.vue'),
        },
        {
          path: 'expenses',
          name: 'MobileExpenses',
          component: () => import('@/views-mobile/DailyExpensesMobile.vue'),
        },
        {
          path: 'transactions',
          name: 'MobileTransactions',
          component: () => import('@/views-mobile/TransactionsMobile.vue'),
        },
        {
          path: 'assets',
          name: 'MobileAssets',
          component: () => import('@/views-mobile/AssetsMobile.vue'),
        },
        {
          path: 'holdings',
          name: 'MobileHoldings',
          component: () => import('@/views-mobile/HoldingsMobile.vue'),
        },
        {
          path: 'plans',
          name: 'MobilePlans',
          component: () => import('@/views-mobile/PlansMobile.vue'),
        },
        {
          path: 'chat',
          name: 'MobileChat',
          component: () => import('@/views-mobile/ChatMobile.vue'),
          meta: { fullBleed: true },
        },
        {
          path: 'reports',
          name: 'MobileReports',
          component: () => import('@/views-mobile/ReportsMobile.vue'),
        },
        {
          path: 'settings',
          name: 'MobileSettings',
          component: () => import('@/views-mobile/SettingsMobile.vue'),
        },
        {
          path: 'categories',
          name: 'MobileCategories',
          component: () => import('@/views-mobile/CategoryManageMobile.vue'),
        },
        {
          path: 'assets/:id',
          name: 'MobileAssetDetail',
          component: () => import('@/views/AssetDetail.vue'),
        },
        { path: 'market', name: 'MobileMarket', component: () => import('@/views/Market.vue') },
        { path: 'news', name: 'MobileNews', component: () => import('@/views/NewsPulse.vue') },
        {
          path: 'notifications',
          name: 'MobileNotifications',
          component: () => import('@/views/Notifications.vue'),
        },
      ],
    },
    {
      path: '/:pathMatch(.*)*',
      name: 'MobileNotFound',
      component: () => import('@/views/NotFound.vue'),
      meta: { requiresAuth: false },
    },
  ],
})

router.beforeEach(async (to, _from, next) => {
  const auth = useAuthStore()
  if (auth.isInitialized === null) {
    if (auth.token) {
      auth.isInitialized = true
      void auth.checkSystemStatus({ timeout: 3000 })
    } else if (typeof navigator !== 'undefined' && navigator.onLine === false) {
      auth.isInitialized = true
    } else {
      await auth.checkSystemStatus({ timeout: 2500 })
    }
  }
  if (auth.isInitialized === false) {
    if (to.path !== '/m/login') {
      return next('/m/login')
    }
    return next()
  }
  if (to.meta.requiresAuth !== false && !auth.token) {
    if (to.path !== '/m/login') {
      return next('/m/login')
    }
    return next()
  }
  if (to.path === '/m/login' && auth.token) {
    return next('/m/dashboard')
  }
  next()
})

export default router
