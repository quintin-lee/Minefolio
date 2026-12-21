<!-- frontend/src/components/SummaryCard.vue -->
<template>
  <div class="summary-card" :class="[typeClass, extraClass]">
    <div class="card-glow-mesh" :class="glowClass" />
    <div class="card-header">
      <div class="summary-label">{{ label }}</div>
      <div v-if="badge && !loading" class="trend-badge" :class="badgeClass">
        <span v-if="badgeArrow" class="badge-arrow">{{ badgeArrow }}</span>
        <span>{{ badge }}</span>
      </div>
    </div>
    <div v-if="loading" class="summary-value-skeleton mf-skeleton-block" aria-busy="true" />
    <div
      v-else
      class="summary-value tabular-nums"
      :class="[valueClass, { 'mf-amount-mask': maskable }]"
      :data-amount-redacted="isMasked ? 'vue' : undefined"
      :aria-label="isMasked ? t('settings.amountHiddenAria') : undefined"
    >
      {{ displayValue }}
    </div>
    <div v-if="subtext && !loading" class="summary-subtext">{{ subtext }}</div>
  </div>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { getActivePinia } from 'pinia'
import { useI18n } from '@/composables/useI18n'
import { maskAmountText, useDisplaySettingsStore } from '@/stores/display-settings'

const { t } = useI18n()

const props = withDefaults(
  defineProps<{
    label: string
    value: string | number
    type?: 'neutral' | 'income' | 'expense' | 'asset' | 'liability' | 'highlight' | 'gain' | 'loss'
    badge?: string
    badgeType?: 'success' | 'danger' | 'warning' | 'primary' | 'neutral' | 'gain' | 'loss'
    subtext?: string
    extraClass?: string
    maskable?: boolean
    loading?: boolean
  }>(),
  {
    maskable: true,
    loading: false,
  },
)

const isMasked = computed(
  () => props.maskable && Boolean(getActivePinia()) && !useDisplaySettingsStore().showAmount,
)

const displayValue = computed(() => {
  const raw = String(props.value ?? '')
  return props.maskable ? maskAmountText(raw) : raw
})

const typeClass = computed(() => {
  const map: Record<string, string> = {
    income: 'is-income',
    expense: 'is-expense',
    asset: 'is-asset',
    liability: 'is-liability',
    highlight: 'highlight-card',
    gain: 'is-gain',
    loss: 'is-loss',
  }
  return map[props.type ?? 'neutral'] ?? ''
})

const glowClass = computed(() => {
  if (props.type === 'income') return 'glow-income'
  if (props.type === 'expense') return 'glow-expense'
  if (props.type === 'asset') return 'glow-asset'
  if (props.type === 'liability') return 'glow-liability'
  if (props.type === 'highlight') return 'glow-highlight'
  if (props.type === 'gain') return 'glow-gain'
  if (props.type === 'loss') return 'glow-loss'
  return 'glow-neutral'
})

const valueClass = computed(() => {
  const map: Record<string, string> = {
    neutral: 'neutral-value',
    income: 'income-text',
    expense: 'expense-text',
    asset: 'asset-text',
    liability: 'liability-text',
    highlight: 'highlight-text',
    gain: 'gain-text',
    loss: 'loss-text',
  }
  return map[props.type ?? 'neutral'] ?? 'neutral-value'
})

const badgeClass = computed(() => {
  const t =
    props.badgeType ??
    (props.badge?.startsWith('+') ? 'gain' : props.badge?.startsWith('-') ? 'loss' : 'neutral')
  return `badge-${t}`
})

const badgeArrow = computed(() => {
  if (!props.badge) return ''
  if (props.badge.startsWith('+')) return '▲'
  if (props.badge.startsWith('-')) return '▼'
  return ''
})
</script>

<style scoped>
.summary-card {
  position: relative;
  overflow: hidden;
  background: var(--mf-surface-card);
  border-radius: var(--mf-radius-lg);
  padding: 20px 24px;
  box-shadow: var(--mf-shadow-sm);
  border: 1px solid var(--mf-border);
  transition:
    transform 0.22s cubic-bezier(0.4, 0, 0.2, 1),
    box-shadow 0.22s cubic-bezier(0.4, 0, 0.2, 1),
    border-color 0.22s ease;
}

.summary-card:hover {
  transform: translateY(-2px);
  border-color: var(--mf-border-hover);
  box-shadow: var(--mf-shadow-md);
}

.card-glow-mesh {
  position: absolute;
  top: -24px;
  right: -24px;
  width: 90px;
  height: 90px;
  border-radius: 50%;
  filter: blur(36px);
  pointer-events: none;
  opacity: 0.1;
  transition: opacity 0.25s ease;
}

.summary-card:hover .card-glow-mesh {
  opacity: 0.18;
}

[data-theme='light'] .card-glow-mesh,
html.light .card-glow-mesh {
  opacity: 0.06;
}

[data-theme='light'] .summary-card:hover .card-glow-mesh,
html.light .summary-card:hover .card-glow-mesh {
  opacity: 0.12;
}

.glow-neutral {
  background: var(--mf-text-muted);
  opacity: 0.15;
}
.glow-income {
  background: var(--mf-income);
}
.glow-expense {
  background: var(--mf-expense);
}
.glow-asset {
  background: var(--mf-asset);
}
.glow-liability {
  background: var(--mf-liability);
}
.glow-highlight {
  background: var(--mf-accent);
}
.glow-gain {
  background: var(--mf-gain);
}
.glow-loss {
  background: var(--mf-loss);
}

.card-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin-bottom: 8px;
}

.summary-label {
  font-size: 12.5px;
  color: var(--mf-text-muted);
  font-weight: 500;
  letter-spacing: 0.02em;
}

.trend-badge {
  display: inline-flex;
  align-items: center;
  gap: 3px;
  font-size: 11px;
  font-weight: 600;
  padding: 2px 7px;
  border-radius: var(--mf-radius-pill);
  font-family: var(--mf-font-mono);
  line-height: 1.2;
}

.badge-arrow {
  font-size: 9px;
  line-height: 1;
}

.badge-success {
  background: var(--mf-success-light);
  color: var(--mf-success);
  border: 1px solid var(--mf-success-border);
}

.badge-danger {
  background: var(--mf-danger-light);
  color: var(--mf-danger);
  border: 1px solid var(--mf-danger-border);
}

.badge-gain {
  background: var(--mf-gain-light);
  color: var(--mf-gain);
  border: 1px solid var(--mf-gain-border);
}

.badge-loss {
  background: var(--mf-loss-light);
  color: var(--mf-loss);
  border: 1px solid var(--mf-loss-border);
}

.badge-warning {
  background: var(--mf-warning-light);
  color: var(--mf-warning);
  border: 1px solid var(--mf-warning-border);
}

.badge-primary {
  background: var(--mf-primary-light);
  color: var(--mf-primary);
  border: 1px solid var(--mf-primary-border);
}

.badge-neutral {
  background: var(--mf-surface-muted);
  color: var(--mf-text-muted);
  border: 1px solid var(--mf-border);
}

.summary-value {
  font-size: 26px;
  font-weight: 700;
  letter-spacing: -0.5px;
  font-family: var(--mf-font-mono);
  color: var(--mf-text-main);
  line-height: 1.2;
}

.summary-value-skeleton {
  height: 31px;
  width: 68%;
  max-width: 180px;
  border-radius: 6px;
}

.summary-subtext {
  font-size: 12px;
  color: var(--mf-text-placeholder);
  margin-top: 6px;
}

.neutral-value {
  color: var(--mf-amount-zero);
}

.income-text {
  color: var(--mf-income);
}

.expense-text {
  color: var(--mf-expense);
}

.asset-text {
  color: var(--mf-asset);
}

.liability-text {
  color: var(--mf-liability);
}

.gain-text {
  color: var(--mf-gain);
}

.loss-text {
  color: var(--mf-loss);
}

.highlight-text {
  color: var(--mf-primary);
}

.highlight-card {
  border-color: var(--mf-primary-border);
  background: linear-gradient(
    135deg,
    rgba(var(--mf-primary-rgb), 0.08) 0%,
    var(--mf-surface-card) 100%
  );
}

.highlight-card::before {
  content: '';
  position: absolute;
  top: 0;
  left: 0;
  right: 0;
  height: 2px;
  background: linear-gradient(90deg, var(--mf-primary), var(--mf-accent));
  border-radius: var(--mf-radius-lg) var(--mf-radius-lg) 0 0;
}

.profit-card {
  background: var(--mf-gain-light) !important;
  border-color: var(--mf-gain-border) !important;
}

.loss-card {
  background: var(--mf-loss-light) !important;
  border-color: var(--mf-loss-border) !important;
}

@media (max-width: 1024px) {
  .summary-card {
    padding: 14px 16px;
  }

  .summary-value {
    font-size: clamp(18px, 2.4vw, 22px);
    overflow-wrap: anywhere;
  }
}

@media (prefers-reduced-motion: reduce) {
  .summary-card:hover {
    transform: none;
  }
}
</style>
