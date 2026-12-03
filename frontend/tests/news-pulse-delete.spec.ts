import { describe, it, expect, vi, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import ElementPlus, { ElMessage, ElMessageBox } from 'element-plus'

const {
  listNewsReportsMock,
  triggerNewsAnalysisMock,
  getNewsReportByDateMock,
  deleteNewsReportMock,
} = vi.hoisted(() => ({
  listNewsReportsMock: vi.fn(),
  triggerNewsAnalysisMock: vi.fn(),
  getNewsReportByDateMock: vi.fn(),
  deleteNewsReportMock: vi.fn(),
}))

vi.mock('@/api/ai-news', () => ({
  listNewsReports: listNewsReportsMock,
  triggerNewsAnalysis: triggerNewsAnalysisMock,
  getNewsReportByDate: getNewsReportByDateMock,
  deleteNewsReport: deleteNewsReportMock,
}))

import NewsPulse from '@/views/NewsPulse.vue'
import { useLedgerStore } from '@/stores/ledger'
import type { AiNewsReport } from '@/types'

function makeReport(overrides: Partial<AiNewsReport> = {}): AiNewsReport {
  return {
    id: 1,
    report_date: '2026-12-03',
    title: '每日市场脉搏 — 2026-12-03',
    summary: '市场情绪平稳',
    analysis: '',
    affected_assets: '[]',
    sources: '[]',
    model_used: 'test-model',
    token_cost: 0,
    status: 'done',
    error_msg: '',
    created_at: '2026-12-03 08:00:00',
    ...overrides,
  }
}

describe('NewsPulse delete functionality', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()
  })

  it('cancelling confirm dialog does not call deleteNewsReport or expand card', async () => {
    const r = makeReport({ id: 101 })
    listNewsReportsMock.mockResolvedValue({
      list: [r],
      total: 1,
      page: 1,
      page_size: 10,
      has_more: false,
    })
    vi.spyOn(ElMessageBox, 'confirm').mockRejectedValueOnce('cancel')

    const wrapper = mount(NewsPulse, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()

    const delBtn = wrapper.find('.delete-report-btn')
    expect(delBtn.exists()).toBe(true)
    await delBtn.trigger('click')
    await flushPromises()

    expect(deleteNewsReportMock).not.toHaveBeenCalled()
    expect(getNewsReportByDateMock).not.toHaveBeenCalled()
    wrapper.unmount()
  })

  it('confirms deletion, collapses expanded card, clears cache, and reloads reports', async () => {
    const r = makeReport({ id: 102, report_date: '2026-12-02' })
    listNewsReportsMock
      .mockResolvedValueOnce({
        list: [r],
        total: 1,
        page: 1,
        page_size: 10,
        has_more: false,
      })
      .mockResolvedValueOnce({
        list: [],
        total: 0,
        page: 1,
        page_size: 10,
        has_more: false,
      })
    getNewsReportByDateMock.mockResolvedValueOnce({
      ...r,
      analysis: '## 市场宏观\n完整正文内容',
    })
    deleteNewsReportMock.mockResolvedValueOnce({ deleted: true, id: 102 })
    vi.spyOn(ElMessageBox, 'confirm').mockResolvedValueOnce('confirm' as any)
    const successSpy = vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as any)

    const ledgerStore = useLedgerStore()
    ledgerStore.currentLedgerId = 5

    const wrapper = mount(NewsPulse, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()

    await wrapper.find('.report-card').trigger('click')
    await flushPromises()
    expect(wrapper.find('.report-body').exists()).toBe(true)

    await wrapper.find('.delete-report-btn').trigger('click')
    await flushPromises()

    expect(deleteNewsReportMock).toHaveBeenCalledWith(102)
    expect(successSpy).toHaveBeenCalledWith('市场脉搏报告已删除')
    expect(listNewsReportsMock).toHaveBeenCalledTimes(2)
    expect(wrapper.find('.report-body').exists()).toBe(false)
    wrapper.unmount()
  })

  it('steps back to previous page when deleting the last item on page 2', async () => {
    const p1 = makeReport({ id: 1, report_date: '2026-12-03', title: 'P1' })
    const p2 = makeReport({ id: 11, report_date: '2026-11-23', title: 'P2' })
    listNewsReportsMock
      .mockResolvedValueOnce({
        list: [p1],
        total: 11,
        page: 1,
        page_size: 10,
        has_more: true,
      })
      .mockResolvedValueOnce({
        list: [p2],
        total: 11,
        page: 2,
        page_size: 10,
        has_more: false,
      })
      .mockResolvedValueOnce({
        list: [p1],
        total: 10,
        page: 1,
        page_size: 10,
        has_more: false,
      })
    deleteNewsReportMock.mockResolvedValueOnce({ deleted: true, id: 11 })
    vi.spyOn(ElMessageBox, 'confirm').mockResolvedValueOnce('confirm' as any)
    vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as any)

    const wrapper = mount(NewsPulse, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()

    const pager = wrapper.findComponent({ name: 'ElPagination' })
    pager.vm.$emit('update:current-page', 2)
    pager.vm.$emit('current-change', 2)
    await flushPromises()
    expect(listNewsReportsMock).toHaveBeenLastCalledWith(2, 10)

    await wrapper.find('.delete-report-btn').trigger('click')
    await flushPromises()

    expect(deleteNewsReportMock).toHaveBeenCalledWith(11)
    expect(listNewsReportsMock).toHaveBeenLastCalledWith(1, 10)
    wrapper.unmount()
  })

  it('surfaces backend error message when deleteNewsReport fails', async () => {
    const r = makeReport({ id: 205 })
    listNewsReportsMock.mockResolvedValueOnce({
      list: [r],
      total: 1,
      page: 1,
      page_size: 10,
      has_more: false,
    })
    deleteNewsReportMock.mockRejectedValueOnce({
      response: { data: { message: 'Forbidden: editor role required' } },
    })
    vi.spyOn(ElMessageBox, 'confirm').mockResolvedValueOnce('confirm' as any)
    const errSpy = vi.spyOn(ElMessage, 'error').mockImplementation(() => ({}) as any)

    const wrapper = mount(NewsPulse, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()

    await wrapper.find('.delete-report-btn').trigger('click')
    await flushPromises()

    expect(errSpy).toHaveBeenCalledWith('Forbidden: editor role required')
    expect(listNewsReportsMock).toHaveBeenCalledTimes(1)
    wrapper.unmount()
  })

  it('safely formats string-encoded or missing token_cost without crashing', async () => {
    const r = makeReport({
      id: 301,
      token_cost: '0.0123' as unknown as number,
    })
    listNewsReportsMock.mockResolvedValueOnce({
      list: [r],
      total: 1,
      page: 1,
      page_size: 10,
      has_more: false,
    })

    const wrapper = mount(NewsPulse, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()

    expect(wrapper.text()).toContain('$0.0123')
    wrapper.unmount()
  })
})
