import { describe, it, expect, vi, afterEach } from 'vitest'
import { defineComponent, h, nextTick, ref } from 'vue'
import { mount } from '@vue/test-utils'
import {
  canAnimateNumbers,
  formatFigure,
  parseFigure,
  useAnimatedText,
  useCountUp,
} from '@/composables/useCountUp'

describe('parseFigure / formatFigure', () => {
  it.each([
    ['¥1,234.50', '¥', 1234.5, '', 2, true],
    ['+$12.30', '+$', 12.3, '', 2, false],
    ['-¥5', '-¥', 5, '', 0, false],
    ['12 笔', '', 12, ' 笔', 0, false],
  ])('%s', (text, prefix, value, suffix, decimals, grouped) => {
    const p = parseFigure(text)
    expect(p).toEqual({ prefix, value, suffix, decimals, grouped })
    expect(formatFigure(p!, value)).toBe(text)
  })

  it('returns null for non-numeric text such as masked amounts', () => {
    expect(parseFigure('****')).toBeNull()
  })
})

describe('useCountUp', () => {
  afterEach(() => {
    vi.unstubAllGlobals()
    vi.useRealTimers()
  })

  it('applies values instantly when animation is unavailable (jsdom: no matchMedia)', async () => {
    expect(canAnimateNumbers()).toBe(false)
    const src = ref(100)
    let out!: ReturnType<typeof useCountUp>
    mount(
      defineComponent({
        setup() {
          out = useCountUp(() => src.value)
          return () => h('span')
        },
      }),
    )
    expect(out.value).toBe(100)
    src.value = 250
    await nextTick()
    expect(out.value).toBe(250)
  })

  it('eases from 0 to the target when motion is allowed', async () => {
    let now = 0
    const queue: FrameRequestCallback[] = []
    vi.stubGlobal('matchMedia', () => ({ matches: false }))
    vi.stubGlobal('requestAnimationFrame', (cb: FrameRequestCallback) => queue.push(cb))
    vi.stubGlobal('cancelAnimationFrame', () => {})
    vi.spyOn(performance, 'now').mockImplementation(() => now)
    const flush = (t: number) => {
      now = t
      queue.splice(0).forEach((cb) => cb(t))
    }

    let out!: ReturnType<typeof useAnimatedText>
    mount(
      defineComponent({
        setup() {
          out = useAnimatedText(() => '¥1,000.00', { duration: 100 })
          return () => h('span')
        },
      }),
    )
    expect(out.value).toBe('¥0.00')
    flush(50)
    await nextTick()
    expect(out.value).not.toBe('¥0.00')
    expect(out.value).not.toBe('¥1,000.00')
    flush(100)
    await nextTick()
    expect(out.value).toBe('¥1,000.00')
  })
})
