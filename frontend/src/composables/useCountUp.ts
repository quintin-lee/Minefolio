/**
 * @file Count-up animation for financial figures.
 *
 * - `useCountUp(source)`      -> animated number that eases toward `source()`
 * - `useAnimatedText(source)` -> same, but for pre-formatted strings such as "¥1,234.50",
 *                                "+$12.30" or "12 笔" (prefix/suffix and precision preserved)
 *
 * Animation is skipped (value is applied instantly) when the user prefers reduced motion,
 * or when `requestAnimationFrame` / `matchMedia` are unavailable (SSR, jsdom tests).
 */
import { onBeforeUnmount, ref, watch, type Ref } from 'vue'

export interface CountUpOptions {
  /** Animation length in ms (default 700). */
  duration?: number
  /** Animate from 0 on first mount (default true). */
  fromZero?: boolean
}

const easeOutCubic = (t: number) => 1 - Math.pow(1 - t, 3)

export function canAnimateNumbers(): boolean {
  if (typeof window === 'undefined') return false
  if (typeof window.requestAnimationFrame !== 'function') return false
  if (typeof window.matchMedia !== 'function') return false
  return !window.matchMedia('(prefers-reduced-motion: reduce)').matches
}

export function useCountUp(source: () => number, options: CountUpOptions = {}): Ref<number> {
  const { duration = 700, fromZero = true } = options
  const initial = Number(source()) || 0
  const animate = canAnimateNumbers()
  const display = ref(animate && fromZero ? 0 : initial)
  let frame = 0

  function run(to: number) {
    if (frame) cancelAnimationFrame(frame)
    const from = display.value
    if (!animate || from === to || !Number.isFinite(to)) {
      display.value = to
      return
    }
    const start = performance.now()
    const step = (now: number) => {
      const t = Math.min(1, (now - start) / duration)
      display.value = t >= 1 ? to : from + (to - from) * easeOutCubic(t)
      frame = t >= 1 ? 0 : requestAnimationFrame(step)
    }
    frame = requestAnimationFrame(step)
  }

  watch(() => Number(source()) || 0, run, { immediate: true })
  onBeforeUnmount(() => {
    if (frame) cancelAnimationFrame(frame)
  })
  return display
}

interface ParsedFigure {
  prefix: string
  value: number
  suffix: string
  decimals: number
  grouped: boolean
}

const FIGURE_RE = /^(.*?)(\d[\d,]*(?:\.\d+)?)(.*)$/s

/** Split a formatted figure into prefix / numeric value / suffix; null when not numeric. */
export function parseFigure(text: string): ParsedFigure | null {
  const m = FIGURE_RE.exec(text)
  if (!m) return null
  const [, prefix = '', num = '', suffix = ''] = m
  const value = Number(num.replace(/,/g, ''))
  if (!Number.isFinite(value)) return null
  const dot = num.indexOf('.')
  return {
    prefix,
    value,
    suffix,
    decimals: dot < 0 ? 0 : num.length - dot - 1,
    grouped: num.includes(','),
  }
}

export function formatFigure(p: ParsedFigure, value: number): string {
  const body = value.toLocaleString('en-US', {
    minimumFractionDigits: p.decimals,
    maximumFractionDigits: p.decimals,
    useGrouping: p.grouped,
  })
  return `${p.prefix}${body}${p.suffix}`
}

export function useAnimatedText(
  source: () => string | number,
  options: CountUpOptions = {},
): Ref<string> {
  const parsed = () => parseFigure(String(source() ?? ''))
  const num = useCountUp(() => parsed()?.value ?? 0, options)
  const text = ref('')
  watch(
    [num, () => String(source() ?? '')],
    ([n, raw]) => {
      const p = parseFigure(raw)
      // Non-numeric text (e.g. masked "****") or settled value: show the source verbatim.
      text.value = !p || n === p.value ? raw : formatFigure(p, n)
    },
    { immediate: true },
  )
  return text
}
