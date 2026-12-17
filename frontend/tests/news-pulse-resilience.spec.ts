import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import ElementPlus, { ElMessage } from 'element-plus'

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
import type { AiNewsReport } from '@/types'

function makeReport(overrides: Partial<AiNewsReport> = {}): AiNewsReport {
  return {
    id: 1,
    report_date: '2026-12-17',
    title: '每日市场脉搏 — 2026-12-17',
    summary: '市场情绪平稳',
    analysis: '',
    affected_assets: '[]',
    sources: '[]',
    model_used: 'test-model',
    token_cost: 0,
    status: 'done',
    error_msg: '',
    created_at: '2026-12-17 08:00:00',
    ...overrides,
  }
}

describe('NewsPulse timeout, polling recovery, and retry UX', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    vi.clearAllMocks()
    vi.useFakeTimers()
  })

  afterEach(() => {
    vi.useRealTimers()
  })

  it('auto-resumes polling when mounted with a pending report and updates to done', async () => {
    const pending = makeReport({
      id: 10,
      status: 'pending',
      title: '正在生成今日市场脉搏…',
      summary: '',
    })
    const done = makeReport({ id: 10, status: 'done', summary: '分析完成摘要' })

    listNewsReportsMock
      .mockResolvedValueOnce({ list: [pending], total: 1, page: 1, page_size: 10, has_more: false })
      .mockResolvedValueOnce({ list: [done], total: 1, page: 1, page_size: 1, has_more: false })
      .mockResolvedValueOnce({ list: [done], total: 1, page: 1, page_size: 10, has_more: false })
    const successSpy = vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as any)

    const wrapper = mount(NewsPulse, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()
    expect(wrapper.text()).toContain('生成中…')

    await vi.advanceTimersByTimeAsync(3000)
    await flushPromises()

    expect(successSpy).toHaveBeenCalledWith('AI 分析报告已生成完毕')
    expect(wrapper.text()).toContain('已完成')
    expect(wrapper.text()).toContain('分析完成摘要')
    wrapper.unmount()
  })

  it('stops polling and warns after consecutive poll failures', async () => {
    const pending = makeReport({ id: 11, status: 'pending' })
    listNewsReportsMock
      .mockResolvedValueOnce({ list: [pending], total: 1, page: 1, page_size: 10, has_more: false })
      .mockRejectedValue(new Error('Network timeout'))
    const warnSpy = vi.spyOn(ElMessage, 'warning').mockImplementation(() => ({}) as any)

    const wrapper = mount(NewsPulse, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()

    for (let i = 0; i < 5; i++) {
      await vi.advanceTimersByTimeAsync(3000)
      await flushPromises()
    }

    expect(warnSpy).toHaveBeenCalledWith('报告生成等待超时，请点击「刷新」查看结果或重试')
    const callsAfterStop = listNewsReportsMock.mock.calls.length
    await vi.advanceTimersByTimeAsync(6000)
    await flushPromises()
    expect(listNewsReportsMock.mock.calls.length).toBe(callsAfterStop)
    wrapper.unmount()
  })

  it('collapses expanded card on detail fetch error and recovers on retry click', async () => {
    const report = makeReport({ id: 12, report_date: '2026-12-16' })
    listNewsReportsMock.mockResolvedValueOnce({
      list: [report],
      total: 1,
      page: 1,
      page_size: 10,
      has_more: false,
    })
    getNewsReportByDateMock
      .mockRejectedValueOnce(new Error('timeout of 20000ms exceeded'))
      .mockResolvedValueOnce({ ...report, analysis: '## 重试成功\n详细内容' })
    const errSpy = vi.spyOn(ElMessage, 'error').mockImplementation(() => ({}) as any)

    const wrapper = mount(NewsPulse, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()

    await wrapper.find('.report-card').trigger('click')
    await flushPromises()
    expect(errSpy).toHaveBeenCalledWith('timeout of 20000ms exceeded')
    expect(wrapper.find('.report-body').exists()).toBe(false)

    await wrapper.find('.report-card').trigger('click')
    await flushPromises()
    expect(wrapper.find('.report-body').exists()).toBe(true)
    expect(wrapper.find('.report-body').text()).toContain('重试成功')
    wrapper.unmount()
  })

  it('triggers analysis from inline retry button on error report card', async () => {
    const failed = makeReport({ id: 13, status: 'error', error_msg: 'AI 请求超时' })
    const pending = makeReport({ id: 13, status: 'pending', error_msg: '' })
    listNewsReportsMock
      .mockResolvedValueOnce({ list: [failed], total: 1, page: 1, page_size: 10, has_more: false })
      .mockResolvedValueOnce({ list: [pending], total: 1, page: 1, page_size: 10, has_more: false })
    triggerNewsAnalysisMock.mockResolvedValueOnce({ report_id: 13, ledger_id: 1, message: 'ok' })
    vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as any)

    const wrapper = mount(NewsPulse, {
      global: { plugins: [ElementPlus], stubs: { Icon: true } },
    })
    await flushPromises()

    const retryBtn = wrapper.find('.retry-report-btn')
    expect(retryBtn.exists()).toBe(true)
    await retryBtn.trigger('click')
    await flushPromises()

    expect(triggerNewsAnalysisMock).toHaveBeenCalledTimes(1)
    wrapper.unmount()
  })
})
