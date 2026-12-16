import { describe, it, expect, vi, beforeEach } from 'vitest'

const { httpMock, toDataURLMock } = vi.hoisted(() => ({
  httpMock: {
    get: vi.fn(),
    post: vi.fn(),
    put: vi.fn(),
    delete: vi.fn(),
  },
  toDataURLMock: vi.fn(async (text: string) => `data:image/png;base64,MOCK(${text})`),
}))

vi.mock('@/utils/http', () => ({
  default: httpMock,
}))

vi.mock('qrcode', () => ({
  default: {
    toDataURL: toDataURLMock,
  },
}))

import { imApi, renderQrContentToImage } from '@/api/im'

describe('imApi & iLink QR rendering', () => {
  beforeEach(() => {
    vi.clearAllMocks()
  })

  it('calls the expected iLink instance endpoints', async () => {
    httpMock.get.mockResolvedValue({ list: [], total: 0, page: 1, page_size: 20 })
    httpMock.post.mockResolvedValue({ id: 1 })
    httpMock.delete.mockResolvedValue(null)

    await imApi.listInstances()
    expect(httpMock.get).toHaveBeenCalledWith('/im/instances', { params: undefined })

    await imApi.listInstances({ page: 2, page_size: 10 })
    expect(httpMock.get).toHaveBeenCalledWith('/im/instances', {
      params: { page: 2, page_size: 10 },
    })

    await imApi.getInstance(7)
    expect(httpMock.get).toHaveBeenCalledWith('/im/instances/7')

    await imApi.createInstance()
    expect(httpMock.post).toHaveBeenCalledWith('/im/instances', {
      platform: 'wechat',
      adapter: 'ilink',
    })

    await imApi.reloginInstance(7)
    expect(httpMock.post).toHaveBeenCalledWith('/im/instances/7/relogin')

    await imApi.verifyInstanceCode(7, '123456')
    expect(httpMock.post).toHaveBeenCalledWith('/im/instances/7/verify-code', {
      code: '123456',
    })

    await imApi.enableInstance(7)
    expect(httpMock.post).toHaveBeenCalledWith('/im/instances/7/enable')

    await imApi.disableInstance(7)
    expect(httpMock.post).toHaveBeenCalledWith('/im/instances/7/disable')

    await imApi.setInstanceCapability(7, 'query+confirm')
    expect(httpMock.post).toHaveBeenCalledWith('/im/instances/7/capability', {
      capability: 'query+confirm',
    })

    await imApi.deleteInstance(7)
    expect(httpMock.delete).toHaveBeenCalledWith('/im/instances/7')
  })

  it('calls binding capability and pending-action endpoints', async () => {
    httpMock.put.mockResolvedValue({ platform: 'qq', im_user_id: '12345', scope: 'query+confirm' })
    httpMock.get.mockResolvedValue({ list: [] })
    httpMock.post.mockResolvedValue({ reply: 'ok', record_id: 99 })

    await imApi.setBindingCapability('qq', '12345', 'query+confirm')
    expect(httpMock.put).toHaveBeenCalledWith('/im/bindings/capability', {
      platform: 'qq',
      im_user_id: '12345',
      scope: 'query+confirm',
    })

    await imApi.listPendingActions({ status: 'pending' })
    expect(httpMock.get).toHaveBeenCalledWith('/im/pending-actions', {
      params: { status: 'pending' },
    })

    await imApi.confirmPendingAction('K9M4P2TX')
    expect(httpMock.post).toHaveBeenCalledWith('/im/pending-actions/K9M4P2TX/confirm', {})

    await imApi.confirmPendingAction('K9M4P2TX', { amount: '68.50', category_id: 12 })
    expect(httpMock.post).toHaveBeenCalledWith('/im/pending-actions/K9M4P2TX/confirm', {
      overrides: { amount: '68.50', category_id: 12 },
    })

    await imApi.cancelPendingAction('K9M4P2TX')
    expect(httpMock.post).toHaveBeenCalledWith('/im/pending-actions/K9M4P2TX/cancel', {})
  })

  it('passes through data image URIs and encodes URL/raw QR payloads via qrcode', async () => {
    expect(await renderQrContentToImage('   ')).toBe('')
    expect(await renderQrContentToImage('data:image/png;base64,AAA')).toBe(
      'data:image/png;base64,AAA',
    )
    expect(toDataURLMock).not.toHaveBeenCalled()

    const ilinkUrl = 'https://liteapp.weixin.qq.com/q/7GiQu1?qrcode=abc&bot_type=3'
    const encodedUrl = await renderQrContentToImage(ilinkUrl)
    expect(toDataURLMock).toHaveBeenCalledWith(ilinkUrl, { width: 260, margin: 1 })
    expect(encodedUrl).toBe(`data:image/png;base64,MOCK(${ilinkUrl})`)

    const encodedRaw = await renderQrContentToImage('raw-ilink-qr-payload')
    expect(toDataURLMock).toHaveBeenCalledWith('raw-ilink-qr-payload', { width: 260, margin: 1 })
    expect(encodedRaw).toBe('data:image/png;base64,MOCK(raw-ilink-qr-payload)')
  })
})
