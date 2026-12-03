import { beforeEach, describe, expect, it, vi } from 'vitest'
import http from '@/utils/http'
import { holdingImportApi } from '@/api/holdingImport'
import { TaskCancelledError } from '@/api/tasks'

vi.mock('@/utils/http', () => ({
  default: {
    get: vi.fn(),
    post: vi.fn(),
  },
}))

describe('holdingImportApi', () => {
  beforeEach(() => {
    vi.clearAllMocks()
  })

  it('polls async scan task and resolves HoldingScanResult', async () => {
    vi.mocked(http.post).mockResolvedValueOnce({
      task_id: 88,
      task_type: 'holding_screenshot_scan',
      status: 'pending',
      deduplicated: false,
    })
    vi.mocked(http.get).mockResolvedValueOnce({
      id: 88,
      status: 'completed',
      progress: 100,
      message: '已完成',
      result: {
        batch_id: 'hs_123',
        detected_platform: 'alipay',
        snapshot_date: '2026-12-03',
        account_id: 5,
        warnings: [],
        items: [],
      },
    })

    const res = await holdingImportApi.scan({
      images: ['data:image/png;base64,iVBORw0KGgo='],
      account_id: 5,
      platform_hint: 'alipay',
    })

    expect(http.post).toHaveBeenCalledWith(
      '/holdings/import/scan',
      {
        images: ['data:image/png;base64,iVBORw0KGgo='],
        account_id: 5,
        platform_hint: 'alipay',
      },
      undefined,
    )
    expect(http.get).toHaveBeenCalledWith('/tasks/88')
    expect(res.batch_id).toBe('hs_123')
    expect(res.detected_platform).toBe('alipay')
  })

  it('aborts scan polling when AbortSignal is triggered', async () => {
    const controller = new AbortController()
    controller.abort()

    vi.mocked(http.post).mockResolvedValueOnce({
      task_id: 89,
      task_type: 'holding_screenshot_scan',
      status: 'pending',
      deduplicated: false,
    })

    await expect(
      holdingImportApi.scan(
        { images: ['data:image/png;base64,iVBORw0KGgo='] },
        { signal: controller.signal },
      ),
    ).rejects.toThrow(TaskCancelledError)
  })

  it('submits commit payload to /holdings/import/commit', async () => {
    vi.mocked(http.post).mockResolvedValueOnce({
      created: 1,
      reconciled: 2,
      updated_cash: 0,
      skipped: 0,
      asset_ids: [10, 11, 12],
    })

    const res = await holdingImportApi.commit({
      batch_id: 'hs_123',
      account_id: 5,
      snapshot_date: '2026-12-03',
      items: [],
    })

    expect(http.post).toHaveBeenCalledWith('/holdings/import/commit', {
      batch_id: 'hs_123',
      account_id: 5,
      snapshot_date: '2026-12-03',
      items: [],
    })
    expect(res.created).toBe(1)
    expect(res.reconciled).toBe(2)
  })
})
