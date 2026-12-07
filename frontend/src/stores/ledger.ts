/**
 * @file 账本空间与多用户协作状态管理 Store
 * @description 管理多账本切换、当前激活账本上下文 (注入 X-Ledger-Id 请求头)、用户角色权限判断 (Owner/Editor/Viewer) 等
 */

import { defineStore } from 'pinia'
import { ref, computed } from 'vue'
import type { Ledger, PageResult } from '@/types'
import { ledgerApi } from '@/api/ledgers'
import { useCategoryStore } from './category'

/** LocalStorage 存储当前选中账本 ID 的键名 */
const STORAGE_KEY = 'minefolio_active_ledger_id'

/**
 * 账本协作与空间状态 Pinia Store
 */
export const useLedgerStore = defineStore('ledger', () => {
  /** 当前用户可访问的账本列表（已加载页） */
  const ledgers = ref<Ledger[]>([])
  /** 账本总数（来自后端分页响应） */
  const total = ref(0)
  const page = ref(1)
  const pageSize = ref(20)
  const hasMore = computed(() => ledgers.value.length < total.value)
  /** 从本地持久化存储中读取上次激活的账本 ID */
  const saved = localStorage.getItem(STORAGE_KEY)
  /** 当前选中的激活账本 ID */
  const currentLedgerId = ref<number | null>(saved ? Number(saved) : null)
  /** 账本列表加载中状态 */
  const loading = ref(false)

  /**
   * 当前激活的账本对象实体计算属性 (若未匹配则回退到默认账本或首个账本)
   */
  const currentLedger = computed(() => {
    if (!ledgers.value.length) return null
    return (
      ledgers.value.find((l) => l.id === currentLedgerId.value) ||
      ledgers.value.find((l) => Boolean(l.is_default)) ||
      ledgers.value[0]
    )
  })

  /** 当前用户在当前激活账本中是否仅为访客/只读权限 (Viewer) */
  const isViewer = computed(() => currentLedger.value?.my_role === 'viewer')
  /** 当前用户在当前激活账本中是否为所有者 (Owner) */
  const isOwner = computed(() => currentLedger.value?.my_role === 'owner')
  /** 当前用户在当前激活账本中是否具备编辑与记账权限 (Owner 或 Editor) */
  const isEditor = computed(() => {
    const r = currentLedger.value?.my_role
    return r === 'owner' || r === 'editor'
  })

  /** 账本列表加载请求序号：防止登出 reset() 或并发拉取后过期响应写回状态/localStorage */
  let fetchSeq = 0

  function ensureActiveLedgerSelected() {
    if (ledgers.value.length > 0) {
      const found = ledgers.value.find((l) => l.id === currentLedgerId.value)
      if (!found) {
        const def = ledgers.value.find((l) => Boolean(l.is_default)) || ledgers.value[0]
        if (def) {
          currentLedgerId.value = def.id
          localStorage.setItem(STORAGE_KEY, String(def.id))
        }
      }
    }
  }

  /**
   * 从服务端分页拉取当前用户参与的账本列表，并初始化选中当前激活账本
   */
  async function fetchLedgers(targetPage = 1, targetPageSize = pageSize.value) {
    const seq = ++fetchSeq
    loading.value = true
    try {
      const res: PageResult<Ledger> | Ledger[] = await ledgerApi.list({
        page: targetPage,
        page_size: targetPageSize,
      })
      if (seq !== fetchSeq) return
      const list = Array.isArray(res) ? res : Array.isArray(res?.list) ? res.list : []
      const serverTotal = Array.isArray(res)
        ? res.length
        : typeof res?.total === 'number'
          ? res.total
          : list.length
      ledgers.value = list
      total.value = serverTotal
      page.value = targetPage
      pageSize.value = targetPageSize
      ensureActiveLedgerSelected()
    } finally {
      if (seq === fetchSeq) {
        loading.value = false
      }
    }
  }

  /**
   * 加载下一页账本并追加到列表
   */
  async function loadMoreLedgers() {
    if (loading.value || !hasMore.value) return
    const seq = fetchSeq
    const nextPage = page.value + 1
    loading.value = true
    try {
      const res: PageResult<Ledger> | Ledger[] = await ledgerApi.list({
        page: nextPage,
        page_size: pageSize.value,
      })
      if (seq !== fetchSeq) return
      const nextList: Ledger[] = Array.isArray(res) ? res : Array.isArray(res?.list) ? res.list : []
      const serverTotal = Array.isArray(res)
        ? nextList.length
        : typeof res?.total === 'number'
          ? res.total
          : total.value
      const seen = new Set(ledgers.value.map((l) => l.id))
      for (const item of nextList) {
        if (!seen.has(item.id)) {
          ledgers.value.push(item)
          seen.add(item.id)
        }
      }
      total.value = serverTotal
      page.value = nextPage
      ensureActiveLedgerSelected()
    } finally {
      if (seq === fetchSeq) {
        loading.value = false
      }
    }
  }

  /**
   * 切换当前激活的账本空间
   * @param id 目标账本 ID
   */
  function setCurrentLedger(id: number) {
    currentLedgerId.value = id
    localStorage.setItem(STORAGE_KEY, String(id))
    try {
      useCategoryStore().invalidate()
    } catch {
      // Pinia might not be active in some test environments
    }
    if (typeof window !== 'undefined') {
      window.dispatchEvent(new CustomEvent('minefolio:ledger-changed', { detail: { id } }))
    }
  }

  /**
   * 清空账本状态 (退出登录时调用，防止上一账号的账本列表与选中项残留
   * 到同一设备上的下一位登录用户；登录后 LedgerSelector 会重新拉取)
   */
  function reset() {
    fetchSeq++
    ledgers.value = []
    total.value = 0
    page.value = 1
    currentLedgerId.value = null
    loading.value = false
    if (typeof localStorage !== 'undefined') {
      localStorage.removeItem(STORAGE_KEY)
    }
  }

  return {
    ledgers,
    total,
    page,
    pageSize,
    hasMore,
    currentLedgerId,
    currentLedger,
    loading,
    isViewer,
    isOwner,
    isEditor,
    fetchLedgers,
    loadMoreLedgers,
    setCurrentLedger,
    reset,
  }
})
