import { describe, expect, it } from 'vitest'
import { unwrapEnvelope } from '@/utils/http'

describe('unwrapEnvelope shape check', () => {
  it('unwraps standard API envelope { code, message, data }', () => {
    expect(unwrapEnvelope({ code: 0, message: 'ok', data: { a: 1 } })).toEqual({ a: 1 })
  })

  it('does not unwrap domain payloads that happen to contain a data field', () => {
    const payload = { symbol: 'AAPL', data: [1, 2, 3], indicator: 'MA' }
    expect(unwrapEnvelope(payload)).toEqual(payload)
  })

  it('returns the envelope itself when data is absent', () => {
    const errBody = { code: 500, message: 'err' }
    expect(unwrapEnvelope(errBody)).toEqual(errBody)
  })

  it('returns raw arrays untouched', () => {
    expect(unwrapEnvelope([1, 2])).toEqual([1, 2])
  })
})
