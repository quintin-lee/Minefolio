import { describe, it, expect } from 'vitest'
import { mount } from '@vue/test-utils'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import TableSkeleton from '@/components/TableSkeleton.vue'
import EmptyState from '@/components/EmptyState.vue'

const readView = (name: string) =>
  readFileSync(resolve(process.cwd(), `src/views/${name}.vue`), 'utf8')

describe('TableSkeleton', () => {
  it('renders rows x columns shimmer cells with busy status', () => {
    const wrapper = mount(TableSkeleton, { props: { rows: 3, columns: 4 } })
    expect(wrapper.attributes('aria-busy')).toBe('true')
    expect(wrapper.findAll('.mf-table-skeleton__row')).toHaveLength(3)
    expect(wrapper.findAll('.mf-skeleton-block')).toHaveLength(12)
  })

  it.each(['Transactions', 'DailyExpenses', 'Plans', 'AuditLogs', 'AiTraces', 'Holdings'])(
    '%s shows skeleton instead of empty-state flash on first load',
    (view) => {
      const src = readView(view)
      expect(src).toMatch(/<TableSkeleton v-if="loading"/)
      expect(src).toMatch(/<(?:el-empty|EmptyState)\s+v-else/)
      expect(src).toMatch(/v-loading="loading && \w+\.length > 0"/)
    },
  )
})

describe('EmptyState', () => {
  it('renders title, description, compact modifier, and CTA slot', () => {
    const wrapper = mount(EmptyState, {
      props: {
        title: '暂无数据',
        description: '请先添加一条记录',
        icon: 'ph:wallet-duotone',
        compact: true,
      },
      slots: {
        default: '<button class="cta">新增</button>',
      },
    })
    expect(wrapper.find('.mf-empty--compact').exists()).toBe(true)
    expect(wrapper.find('.mf-empty__title').text()).toBe('暂无数据')
    expect(wrapper.find('.mf-empty__desc').text()).toBe('请先添加一条记录')
    expect(wrapper.find('.mf-empty__actions .cta').text()).toBe('新增')
  })
})
