import { describe, it, expect } from 'vitest'
import { mount } from '@vue/test-utils'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'

const readView = (name: string) =>
  readFileSync(resolve(process.cwd(), `src/views/${name}.vue`), 'utf8')

describe('CardGridSkeleton', () => {
  it.each([
    ['grid', 6, '.mf-cg-skeleton--grid'],
    ['list', 3, '.mf-cg-skeleton--list'],
    ['metrics', 8, '.mf-cg-skeleton--metrics'],
  ] as const)(
    'renders %s variant with expected card count and busy status',
    (variant, count, cls) => {
      const wrapper = mount(CardGridSkeleton, { props: { variant, count } })
      expect(wrapper.attributes('aria-busy')).toBe('true')
      expect(wrapper.find(cls).exists()).toBe(true)
      expect(wrapper.findAll('.mf-cg-skeleton__card')).toHaveLength(count)
    },
  )

  it.each(['Mcp', 'Skills', 'NewsPulse', 'Scheduler'])(
    '%s uses EmptyState with CTA instead of el-empty #extra slot',
    (view) => {
      const src = readView(view)
      expect(src).not.toMatch(/<el-empty[\s\S]*?#extra/)
      expect(src).toMatch(/<EmptyState[\s\S]*?<el-button/)
    },
  )
})
