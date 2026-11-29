import { describe, it, expect, vi, beforeEach } from 'vitest'
import { createPinia, setActivePinia } from 'pinia'
import { mount, flushPromises } from '@vue/test-utils'
import { createMemoryHistory, createRouter } from 'vue-router'
import ElementPlus from 'element-plus'

vi.mock('@/api/insights', () => ({
  insightsApi: {
    getInsights: vi.fn(),
    dismissInsight: vi.fn(),
    restoreInsights: vi.fn(),
    getPushPref: vi.fn(),
    updatePushPref: vi.fn(),
  },
}))

import ProactiveInsightsCard from '@/components/dashboard/ProactiveInsightsCard.vue'
import { insightsApi } from '@/api/insights'
import { useCopilotStore } from '@/stores/copilot'
import { emitDataUpdated } from '@/utils/data-events'

describe('ProactiveInsightsCard', () => {
  const createTestRouter = () =>
    createRouter({
      history: createMemoryHistory(),
      routes: [
        { path: '/dashboard', component: { template: '<div />' } },
        { path: '/assets/:id', component: { template: '<div />' } },
        { path: '/scheduler', component: { template: '<div />' } },
      ],
    })

  beforeEach(() => {
    vi.clearAllMocks()
    setActivePinia(createPinia())
    ;(insightsApi.getPushPref as any).mockResolvedValue({
      enabled: false,
      min_severity: 'warning',
      last_push_date: '',
    })
  })

  it('renders compact healthy strip when no insights exist and launches health workflow', async () => {
    ;(insightsApi.getInsights as any).mockResolvedValue({
      items: [],
      total_evaluated: 0,
      dismissed_count: 0,
      evaluated_at: '2026-11-29 20:00:00',
    })
    const router = createTestRouter()
    await router.push('/dashboard')
    await router.isReady()

    const copilot = useCopilotStore()
    const wfSpy = vi.spyOn(copilot, 'runContextualWorkflow').mockResolvedValue(undefined)

    const wrapper = mount(ProactiveInsightsCard, {
      global: { plugins: [ElementPlus, router] },
    })
    await flushPromises()

    expect(wrapper.find('.insights-healthy-strip').exists()).toBe(true)
    await wrapper.find('.healthy-check-btn').trigger('click')
    expect(wfSpy).toHaveBeenCalledWith('wf_health_score', undefined)
    wrapper.unmount()
  })

  it('renders top-3 cards, masks sensitive metrics, invokes copilot, and reloads on data-updated', async () => {
    ;(insightsApi.getInsights as any).mockResolvedValue({
      items: [
        {
          fingerprint: 'holding_conc:asset:42',
          rule_code: 'holding_concentration',
          severity: 'warning',
          category: 'portfolio',
          title: '单一持仓集中度偏高',
          summary: '占比 41.2%',
          metric_label: '占比',
          metric_value: '41.2%',
          is_amount_sensitive: false,
          action_link: 'minefolio://asset/42',
          copilot_action: {
            label: '让 Copilot 诊断仓位',
            mode: 'send',
            prompt: '分析集中度',
            page_context: { page_key: 'asset_detail', entity_type: 'asset', entity_id: 42 },
          },
        },
        {
          fingerprint: 'anomaly_exp:9',
          rule_code: 'anomaly_expense',
          severity: 'critical',
          category: 'spending',
          title: '异常大额消费',
          summary: '金额 ¥1200',
          metric_label: '单笔金额',
          metric_value: '¥1200.00',
          is_amount_sensitive: true,
          action_link: 'minefolio://daily-expenses?month=2026-11',
          copilot_action: {
            label: '核查该消费',
            mode: 'send',
            prompt: '核查',
          },
        },
      ],
      total_evaluated: 2,
      dismissed_count: 1,
      evaluated_at: '2026-11-29 20:00:00',
    })
    ;(insightsApi.dismissInsight as any).mockResolvedValue({
      fingerprint: 'holding_conc:asset:42',
      snooze_until: '2026-12-06',
    })

    const router = createTestRouter()
    await router.push('/dashboard')
    await router.isReady()

    const copilot = useCopilotStore()
    const askSpy = vi.spyOn(copilot, 'askWithContext').mockResolvedValue(undefined)

    const wrapper = mount(ProactiveInsightsCard, {
      global: { plugins: [ElementPlus, router] },
    })
    await flushPromises()

    const cards = wrapper.findAll('.insight-item-card')
    expect(cards.length).toBe(2)
    expect(cards[0]!.find('.metric-val').classes()).not.toContain('mf-amount-mask')
    expect(cards[1]!.find('.metric-val').classes()).toContain('mf-amount-mask')

    await cards[0]!.find('.copilot-cta-btn').trigger('click')
    expect(askSpy).toHaveBeenCalledWith('分析集中度', {
      overrideContext: { page_key: 'asset_detail', entity_type: 'asset', entity_id: 42 },
    })

    emitDataUpdated(['expenses'], 'copilot')
    await new Promise((r) => setTimeout(r, 200))
    await flushPromises()
    expect(insightsApi.getInsights).toHaveBeenCalledTimes(2)
    wrapper.unmount()
  })
})
