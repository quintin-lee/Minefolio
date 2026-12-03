// @vitest-environment jsdom
import { describe, it, expect, vi, beforeEach } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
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
import Scheduler from '@/views/Scheduler.vue'
import { schedulerApi, toSchedulerFlag } from '@/api/scheduler'
import {
  parseCronExpr,
  formatTriggerConfig,
  isBuiltinScheduledJob,
  canOperateScheduledJob,
  canDeleteScheduledJob,
} from '@/composables/useSchedulerPage'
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
    setActivePinia(createPinia())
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

  it('normalizes stringified is_builtin/enabled flags and never treats "0" as builtin', async () => {
    expect(toSchedulerFlag(0)).toBe(false)
    expect(toSchedulerFlag('0')).toBe(false)
    expect(toSchedulerFlag(false)).toBe(false)
    expect(toSchedulerFlag('false')).toBe(false)
    expect(toSchedulerFlag(null)).toBe(false)
    expect(toSchedulerFlag(undefined)).toBe(false)
    expect(toSchedulerFlag(1)).toBe(true)
    expect(toSchedulerFlag('1')).toBe(true)
    expect(toSchedulerFlag(true)).toBe(true)
    expect(toSchedulerFlag('true')).toBe(true)

    getMock.mockResolvedValueOnce({
      items: [
        {
          ...makeJob({
            id: '9' as any,
            user_id: '1' as any,
            is_builtin: '0' as any,
            enabled: '0' as any,
          }),
        },
        {
          ...makeJob({
            id: '1' as any,
            user_id: '0' as any,
            is_builtin: '1' as any,
            enabled: '1' as any,
          }),
        },
      ],
      total: '2',
      page: '1',
      page_size: '20',
    })

    const listed = await schedulerApi.listJobs()
    expect(listed.total).toBe(2)
    expect(listed.items[0].id).toBe(9)
    expect(listed.items[0].is_builtin).toBe(false)
    expect(listed.items[0].enabled).toBe(false)
    expect(listed.items[1].is_builtin).toBe(true)
    expect(listed.items[1].enabled).toBe(true)

    postMock.mockResolvedValueOnce(
      makeJob({
        id: '12' as any,
        user_id: '1' as any,
        is_builtin: '0' as any,
        enabled: '1' as any,
      }),
    )
    const created = await schedulerApi.createJob({
      name: '黄金行情',
      job_type: 'ai_prompt',
      trigger_type: 'cron',
      trigger_config: '{"cron":"0 18 * * 1-5"}',
    })
    expect(created.id).toBe(12)
    expect(created.is_builtin).toBe(false)
    expect(created.enabled).toBe(true)

    const wrapper = mount(JobDialog, {
      global: {
        plugins: [ElementPlus],
        stubs: {
          Icon: true,
          'el-dialog': { template: '<div><slot /><slot name="footer" /></div>' },
        },
      },
    })

    ;(wrapper.vm as any).open(makeJob({ is_builtin: '0' as any }))
    await flushPromises()
    expect(wrapper.text()).not.toContain('系统内置任务：支持启停和修改执行计划与推送配置')
    expect(wrapper.text()).toContain('AI 提示词 (Prompt)')

    wrapper.unmount()
  })

  it('allows built-in scheduled jobs only for admin users', () => {
    expect(isBuiltinScheduledJob({ is_builtin: 0, job_type: 'ai_prompt' })).toBe(false)
    expect(isBuiltinScheduledJob({ is_builtin: '0' as any, job_type: 'ai_prompt' })).toBe(false)
    expect(isBuiltinScheduledJob({ is_builtin: false, job_type: 'structured_report' })).toBe(false)
    expect(isBuiltinScheduledJob({ is_builtin: 1, job_type: 'ai_prompt' })).toBe(true)
    expect(isBuiltinScheduledJob({ is_builtin: '1' as any, job_type: 'ai_prompt' })).toBe(true)
    expect(isBuiltinScheduledJob({ is_builtin: 0, job_type: 'system_builtin' })).toBe(true)

    expect(canDeleteScheduledJob({ is_builtin: 0, job_type: 'ai_prompt' })).toBe(true)
    expect(canDeleteScheduledJob({ is_builtin: '0' as any, job_type: 'structured_report' })).toBe(
      true,
    )
    expect(canDeleteScheduledJob({ is_builtin: 1, job_type: 'ai_prompt' })).toBe(false)
    expect(canDeleteScheduledJob({ is_builtin: 0, job_type: 'system_builtin' })).toBe(false)

    expect(canOperateScheduledJob({ is_builtin: 1, job_type: 'system_builtin' }, false)).toBe(false)
    expect(canOperateScheduledJob({ is_builtin: 0, job_type: 'system_builtin' }, false)).toBe(false)
    expect(canOperateScheduledJob({ is_builtin: 1, job_type: 'ai_prompt' }, false)).toBe(false)
    expect(canOperateScheduledJob({ is_builtin: '0' as any, job_type: 'ai_prompt' }, false)).toBe(
      true,
    )
    expect(canOperateScheduledJob({ is_builtin: 0, job_type: 'ai_prompt' }, false)).toBe(true)

    expect(canOperateScheduledJob({ is_builtin: 1, job_type: 'system_builtin' }, true)).toBe(true)
    expect(canOperateScheduledJob({ is_builtin: 0, job_type: 'system_builtin' }, true)).toBe(true)
    expect(canOperateScheduledJob({ is_builtin: 1, job_type: 'ai_prompt' }, true)).toBe(true)
    expect(canOperateScheduledJob({ is_builtin: 0, job_type: 'ai_prompt' }, true)).toBe(true)
  })

  it('renders delete button for self-created jobs with sufficient action column width', async () => {
    getMock.mockImplementation(async (url: string) => {
      if (url === '/scheduler/dashboard') {
        return {
          active_jobs: 2,
          today_runs: 0,
          next_run_job: { name: '', next_run_at: '' },
          push_channel: { channel_type: 'none', channel_name: '', is_active: 0 },
        }
      }
      if (url === '/scheduler/jobs') {
        return {
          items: [
            makeJob({
              id: 1,
              user_id: 0,
              name: '每日行情同步',
              job_type: 'system_builtin',
              is_builtin: 1,
            }),
            makeJob({
              id: 2,
              user_id: 1,
              name: '自建黄金提醒',
              job_type: 'ai_prompt',
              is_builtin: '0' as any,
            }),
          ],
          total: 2,
          page: 1,
          page_size: 20,
        }
      }
      return {}
    })

    const wrapper = mount(Scheduler, {
      global: {
        plugins: [ElementPlus],
        stubs: {
          Icon: true,
          ChannelConfigDialog: true,
          JobDialog: true,
          JobLogDrawer: true,
        },
      },
    })
    await flushPromises()

    const actionCol = wrapper
      .findAllComponents({ name: 'ElTableColumn' })
      .find((col) => col.props('label') === '操作')
    expect(actionCol).toBeDefined()
    expect(Number(actionCol!.props('width'))).toBeGreaterThanOrEqual(190)

    const rows = wrapper.findAll('.el-table__body-wrapper tbody tr')
    expect(rows).toHaveLength(2)

    const builtinRowButtons = rows[0].findAll('.row-actions button').map((b) => b.text().trim())
    expect(builtinRowButtons).toEqual(['立即执行', '日志', '编辑'])

    const customRowButtons = rows[1].findAll('.row-actions button').map((b) => b.text().trim())
    expect(customRowButtons).toEqual(['立即执行', '日志', '编辑', '删除'])

    wrapper.unmount()
  })
})
