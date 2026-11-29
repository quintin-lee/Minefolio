import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest'
import { defineComponent } from 'vue'
import { mount } from '@vue/test-utils'
import { emitDataUpdated, DATA_UPDATED_EVENT, mapActionTypeToDomains } from '@/utils/data-events'
import { useDataRefresh } from '@/composables/useDataRefresh'

describe('data-events & useDataRefresh', () => {
  beforeEach(() => {
    vi.useFakeTimers()
  })

  afterEach(() => {
    vi.useRealTimers()
  })

  it('maps AI action types to expected data domains', () => {
    expect(mapActionTypeToDomains('daily_expense')).toEqual(['expenses', 'assets', 'reports'])
    expect(mapActionTypeToDomains('transfer')).toEqual(['transactions', 'assets', 'reports'])
    expect(mapActionTypeToDomains('transaction')).toEqual(['transactions', 'assets', 'reports'])
    expect(mapActionTypeToDomains('savings_goal')).toEqual(['plans'])
    expect(mapActionTypeToDomains('create_category')).toEqual(['categories'])
    expect(mapActionTypeToDomains('create_tag')).toEqual(['tags'])
  })

  it('debounces matching domain refreshes and ignores unrelated domains', async () => {
    const spy = vi.fn()
    const Comp = defineComponent({
      setup() {
        useDataRefresh(['expenses', 'reports'], spy, 150)
        return () => null
      },
    })
    const wrapper = mount(Comp)

    emitDataUpdated(['plans'], 'copilot')
    vi.advanceTimersByTime(200)
    expect(spy).not.toHaveBeenCalled()

    emitDataUpdated(['expenses'], 'copilot')
    emitDataUpdated(['reports', 'assets'], 'copilot')
    vi.advanceTimersByTime(149)
    expect(spy).not.toHaveBeenCalled()
    vi.advanceTimersByTime(1)
    expect(spy).toHaveBeenCalledTimes(1)

    // Legacy event without detail still triggers refresh
    window.dispatchEvent(new CustomEvent(DATA_UPDATED_EVENT))
    vi.advanceTimersByTime(150)
    expect(spy).toHaveBeenCalledTimes(2)

    wrapper.unmount()
    emitDataUpdated(['expenses'], 'copilot')
    vi.advanceTimersByTime(200)
    expect(spy).toHaveBeenCalledTimes(2)
  })
})
