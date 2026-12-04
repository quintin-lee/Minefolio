import { describe, expect, it } from 'vitest'
import { computeFxYAxisBounds } from '@/utils/fx'

describe('FX chart axis bounds', () => {
  it('keeps constant and narrow series inside tight bounds', () => {
    const constant = computeFxYAxisBounds([6.65, 6.65, 6.65])
    expect(constant).not.toBeNull()
    expect(constant!.min).toBeGreaterThan(6.5)
    expect(constant!.max).toBeLessThan(6.8)

    const narrow = computeFxYAxisBounds([7.21, 7.25, 7.23])
    expect(narrow).not.toBeNull()
    expect(narrow!.min).toBeGreaterThan(7.1)
    expect(narrow!.max).toBeLessThan(7.35)
  })

  it('has no bounds for an empty series', () => {
    expect(computeFxYAxisBounds([])).toBeNull()
  })
})
