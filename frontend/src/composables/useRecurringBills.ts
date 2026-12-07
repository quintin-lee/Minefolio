import { onBeforeUnmount, ref } from 'vue'
import { recurringApi } from '@/api/recurring'
import type {
  AmortizationPreviewRequest,
  AmortizationPreviewResponse,
  RecurringBill,
  RecurringBillCreateRequest,
  RecurringBillUpdateRequest,
  RecurringConfirmRequest,
  RecurringOccurrence,
  RecurringShortfallWarning,
} from '@/types'

const LIABILITY_TYPES = new Set(['loan', 'credit_card', 'other_liability'])

export function isLiabilityAsset(asset: { asset_type?: string | null }): boolean {
  return Boolean(asset.asset_type && LIABILITY_TYPES.has(asset.asset_type))
}

export function requiresLiabilityAsset(billType: string): boolean {
  return billType === 'loan' || billType === 'installment' || billType === 'credit_card_bill'
}

export function supportsAmortization(billType: string): boolean {
  return billType === 'loan' || billType === 'installment'
}

export function useRecurringBills() {
  const bills = ref<RecurringBill[]>([])
  const pendingItems = ref<RecurringOccurrence[]>([])
  const shortfallWarnings = ref<RecurringShortfallWarning[]>([])
  const total = ref(0)
  const page = ref(1)
  const pageSize = ref(20)
  const billTypeFilter = ref('')
  const statusFilter = ref('')
  const loading = ref(false)
  const previewLoading = ref(false)
  const previewResult = ref<AmortizationPreviewResponse | null>(null)
  const actionBusyId = ref<number | null>(null)

  let reqSeq = 0
  let previewSeq = 0
  let isUnmounted = false

  async function loadBills() {
    const seq = ++reqSeq
    loading.value = true
    try {
      const res = await recurringApi.listBills({
        page: page.value,
        page_size: pageSize.value,
        bill_type: billTypeFilter.value || undefined,
        status: statusFilter.value || undefined,
      })
      if (isUnmounted || seq !== reqSeq) return
      bills.value = res?.list || []
      total.value = res?.total || 0
    } finally {
      if (!isUnmounted && seq === reqSeq) loading.value = false
    }
  }

  async function loadPending() {
    const res = await recurringApi.listPending()
    if (isUnmounted) return
    pendingItems.value = res?.items || []
    shortfallWarnings.value = res?.shortfall_warnings || []
  }

  async function loadAll() {
    await Promise.allSettled([loadBills(), loadPending()])
  }

  async function createBill(payload: RecurringBillCreateRequest) {
    const normalized: RecurringBillCreateRequest =
      payload.bill_type === 'credit_card_bill' ? { ...payload, auto_post: false } : payload
    const created = await recurringApi.createBill(normalized)
    await loadAll()
    return created
  }

  async function updateBill(id: number, payload: RecurringBillUpdateRequest) {
    const normalized: RecurringBillUpdateRequest =
      payload.bill_type === 'credit_card_bill' ? { ...payload, auto_post: false } : payload
    await recurringApi.updateBill(id, normalized)
    await loadAll()
  }

  async function toggleStatus(bill: RecurringBill) {
    actionBusyId.value = bill.id
    try {
      const nextStatus = bill.status === 'active' ? 'paused' : 'active'
      await recurringApi.updateBill(bill.id, { status: nextStatus })
      await loadAll()
      return nextStatus
    } finally {
      actionBusyId.value = null
    }
  }

  async function deleteBill(id: number) {
    actionBusyId.value = id
    try {
      await recurringApi.deleteBill(id)
      await loadAll()
    } finally {
      actionBusyId.value = null
    }
  }

  async function confirmOccurrence(occId: number, payload?: RecurringConfirmRequest) {
    actionBusyId.value = occId
    try {
      const res = await recurringApi.confirmOccurrence(occId, payload)
      await loadAll()
      return res
    } finally {
      actionBusyId.value = null
    }
  }

  async function skipOccurrence(occId: number) {
    actionBusyId.value = occId
    try {
      const res = await recurringApi.skipOccurrence(occId)
      await loadAll()
      return res
    } finally {
      actionBusyId.value = null
    }
  }

  async function previewAmortization(payload: AmortizationPreviewRequest) {
    const seq = ++previewSeq
    previewLoading.value = true
    try {
      const res = await recurringApi.previewAmortization(payload)
      if (!isUnmounted && seq === previewSeq) {
        previewResult.value = res
      }
      return res
    } finally {
      if (!isUnmounted && seq === previewSeq) previewLoading.value = false
    }
  }

  onBeforeUnmount(() => {
    isUnmounted = true
    reqSeq++
    previewSeq++
  })

  return {
    bills,
    pendingItems,
    shortfallWarnings,
    total,
    page,
    pageSize,
    billTypeFilter,
    statusFilter,
    loading,
    previewLoading,
    previewResult,
    actionBusyId,
    loadBills,
    loadPending,
    loadAll,
    createBill,
    updateBill,
    toggleStatus,
    deleteBill,
    confirmOccurrence,
    skipOccurrence,
    previewAmortization,
  }
}
