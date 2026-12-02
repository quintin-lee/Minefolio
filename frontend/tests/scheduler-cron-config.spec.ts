// @vitest-environment jsdom
import { describe, it, expect, vi, beforeEach } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import ElementPlus, { ElMessage } from 'element-plus'

const { postMock, putMock, getMock } = vi.hoisted(() => ({
  postMock: vi.fn(),
  putMock: vi.fn(),
  getMock: vi.fn(),
}))

vi.mock('@/utils/http', () => ({
  default: {
    get: getMock,
    post: postMock,
    put: putMock,
    delete: vi.fn(),
  },
}))

import JobDialog from '@/components/scheduler/JobDialog.vue'
import { parseCronExpr, formatTriggerConfig } from '@/composables/useSchedulerPage'
import type { ScheduledJob } from '@/types'

const makeJob = (overrides: Partial<ScheduledJob> = {}): ScheduledJob => ({
  id: 101,
  user_id: 1,
  name: '黄金行情',
  description: '',
  job_type: 'ai_prompt',
  trigger_type: 'cron',
  trigger_config: '{"cron":"0 18 * * 1-5"}',
  payload_config: '{"prompt":"test","with_holdings":false,"with_web_search":true}',
  delivery_channel: 'user_default',
  delivery_config: '{}',
  enabled: 1,
  is_builtin: 0,
  created_at: '2026-12-01 00:00:00',
  updated_at: '2026-12-01 00:00:00',
  ...overrides,
})

describe('scheduler cron trigger_config format', () => {
  beforeEach(() => {
    postMock.mockReset()
    putMock.mockReset()
    getMock.mockReset()
    vi.restoreAllMocks()
  })

  it('parseCronExpr and formatTriggerConfig support both canonical cron and legacy cron_expr', () => {
    expect(parseCronExpr('{"cron":"0 18 * * 1-5"}')).toBe('0 18 * * 1-5')
    expect(parseCronExpr('{"cron_expr":"0 18 * * 1-5"}')).toBe('0 18 * * 1-5')
    expect(parseCronExpr('invalid-json')).toBe('')

    expect(formatTriggerConfig(makeJob({ trigger_config: '{"cron":"0 18 * * 1-5"}' }))).toBe(
      '工作日收盘 18:00',
    )
    expect(formatTriggerConfig(makeJob({ trigger_config: '{"cron_expr":"0 18 * * 1-5"}' }))).toBe(
      '工作日收盘 18:00',
    )
    expect(formatTriggerConfig(makeJob({ trigger_config: '{"cron":"15 10 * * *"}' }))).toBe(
      'Cron 定时调度',
    )
  })

  it('creates job with canonical {"cron": ...} trigger_config', async () => {
    vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as any)
    postMock.mockResolvedValue({ id: 200 })

    const wrapper = mount(JobDialog, {
      global: {
        plugins: [ElementPlus],
        stubs: {
          Icon: true,
          'el-dialog': { template: '<div><slot /><slot name="footer" /></div>' },
        },
      },
    })

    ;(wrapper.vm as any).open()
    await flushPromises()

    const nameInput = wrapper.find('input[placeholder*="每日早晨持仓早报"]')
    await nameInput.setValue('黄金行情')
    const cronInput = wrapper.find('input[placeholder*="0 8 * * *"]')
    await cronInput.setValue('0 18 * * 1-5')

    const submitBtn = wrapper.findAll('button').find((b) => b.text().includes('立即创建'))
    expect(submitBtn).toBeDefined()
    await submitBtn!.trigger('click')
    await flushPromises()

    expect(postMock).toHaveBeenCalledTimes(1)
    expect(postMock).toHaveBeenCalledWith(
      '/scheduler/jobs',
      expect.objectContaining({
        name: '黄金行情',
        job_type: 'ai_prompt',
        trigger_type: 'cron',
        trigger_config: '{"cron":"0 18 * * 1-5"}',
      }),
    )

    wrapper.unmount()
  })

  it('reads existing cron and legacy cron_expr in edit mode and saves canonical {"cron": ...}', async () => {
    vi.spyOn(ElMessage, 'success').mockImplementation(() => ({}) as any)
    putMock.mockResolvedValue({ id: 101 })

    const wrapper = mount(JobDialog, {
      global: {
        plugins: [ElementPlus],
        stubs: {
          Icon: true,
          'el-dialog': { template: '<div><slot /><slot name="footer" /></div>' },
        },
      },
    })

    ;(wrapper.vm as any).open(makeJob({ trigger_config: '{"cron":"0 21 * * *"}' }))
    await flushPromises()
    let cronInput = wrapper.find('input[placeholder*="0 8 * * *"]')
    expect((cronInput.element as HTMLInputElement).value).toBe('0 21 * * *')

    ;(wrapper.vm as any).open(makeJob({ trigger_config: '{"cron_expr":"0 9 * * 1"}' }))
    await flushPromises()
    cronInput = wrapper.find('input[placeholder*="0 8 * * *"]')
    expect((cronInput.element as HTMLInputElement).value).toBe('0 9 * * 1')

    const submitBtn = wrapper.findAll('button').find((b) => b.text().includes('保存修改'))
    expect(submitBtn).toBeDefined()
    await submitBtn!.trigger('click')
    await flushPromises()

    expect(putMock).toHaveBeenCalledWith(
      '/scheduler/jobs/101',
      expect.objectContaining({
        trigger_type: 'cron',
        trigger_config: '{"cron":"0 9 * * 1"}',
      }),
    )

    wrapper.unmount()
  })
})
