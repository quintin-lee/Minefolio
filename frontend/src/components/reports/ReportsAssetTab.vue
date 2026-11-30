<template>
  <div v-if="!hasAssetData" class="mf-empty-state">
    <div class="mf-empty-circle"></div>
    <p>暂无资产数据，先添加资产账户</p>
  </div>
  <template v-else>
    <div class="tab-layout">
      <el-row :gutter="16" class="tab-row">
        <!-- 资产趋势 -->
        <el-col :xs="24" :md="16">
          <div class="report-card">
            <div class="card-header">
              <h3>净资产趋势</h3>
              <div style="display: flex; align-items: center; gap: 8px">
                <div class="radio-group-subtle">
                  <el-radio-group
                    :model-value="trendPeriod"
                    size="small"
                    @update:model-value="emit('update:trendPeriod', String($event ?? '30d'))"
                  >
                    <el-radio-button value="30d">近30天</el-radio-button>
                    <el-radio-button value="90d">近90天</el-radio-button>
                    <el-radio-button value="365d">近1年</el-radio-button>
                  </el-radio-group>
                </div>
                <el-button
                  size="small"
                  link
                  type="primary"
                  @click="
                    copilotStore.askWithContext(
                      `基于近 ${trendPeriod} 净值趋势给出下月资产配置与储蓄建议`,
                    )
                  "
                >
                  <Icon icon="ph:sparkle-duotone" style="margin-right: 4px" /> AI 解读
                </el-button>
              </div>
            </div>
            <div class="chart-container">
              <AssetTrendLine v-if="assetTrend?.labels?.length" :data="assetTrend" />
              <div v-else class="mf-empty-state mf-empty-sm">
                <div class="mf-empty-circle"></div>
                <p>暂无净资产趋势数据</p>
              </div>
            </div>
          </div>
        </el-col>

        <!-- 资产分布 -->
        <el-col :xs="24" :md="8">
          <div class="report-card">
            <div class="card-header">
              <h3>资产分布</h3>
            </div>

            <div class="asset-summary-list">
              <div class="summary-item">
                <span class="label">总资产</span>
                <span
                  class="value mf-amount-mask"
                  :class="positiveAmountClass(assetBreakdown?.total_assets, 'asset-text')"
                  >{{ formatCurrency(assetBreakdown?.total_assets ?? 0) }}</span
                >
              </div>
              <div class="summary-item">
                <span class="label">总负债</span>
                <span
                  class="value mf-amount-mask"
                  :class="
                    positiveAmountClass(
                      Math.abs(assetBreakdown?.total_liabilities ?? 0),
                      'liability-text',
                    )
                  "
                  >{{ formatCurrency(assetBreakdown?.total_liabilities ?? 0) }}</span
                >
              </div>
              <div class="summary-item total">
                <span class="label">净资产</span>
                <span
                  class="value mf-amount-mask"
                  :class="amountClass(assetBreakdown?.net_worth, 'asset-text', 'expense-text')"
                  >{{ formatCurrency(assetBreakdown?.net_worth ?? 0) }}</span
                >
              </div>
            </div>

            <el-divider border-style="dashed" style="margin: 12px 0" />

            <div class="chart-container">
              <AssetBreakdownPie v-if="assetPieData.length > 0" :data="assetPieData" />
              <div v-else class="mf-empty-state mf-empty-sm">
                <div class="mf-empty-circle"></div>
                <p>暂无资产分布明细</p>
              </div>
            </div>
          </div>
        </el-col>
      </el-row>
    </div>
  </template>
</template>

<script setup lang="ts">
import { Icon } from '@iconify/vue'
import AssetTrendLine from '@/components/AssetTrendLine.vue'
import AssetBreakdownPie from '@/components/AssetBreakdownPie.vue'
import { formatCurrency, amountClass, positiveAmountClass } from '@/utils/format'
import { useCopilotStore } from '@/stores/copilot'

const copilotStore = useCopilotStore()

defineProps<{
  hasAssetData: boolean
  trendPeriod: string
  assetTrend: any
  assetBreakdown: any
  assetPieData: { category_name: string; value: number; pct: number }[]
}>()

const emit = defineEmits<{
  'update:trendPeriod': [period: string]
}>()
</script>

<style scoped>
.radio-group-subtle :deep(.el-radio-button__inner) {
  border: none;
  background: transparent;
  box-shadow: none !important;
}

.radio-group-subtle :deep(.el-radio-button.is-active .el-radio-button__inner) {
  background-color: var(--mf-surface-muted);
  color: var(--mf-text-main);
  border-radius: var(--mf-radius-md);
}

.asset-summary-list {
  display: flex;
  flex-direction: column;
  gap: 12px;
  margin-bottom: 12px;
  flex-shrink: 0;
}

.summary-item {
  display: flex;
  justify-content: space-between;
  align-items: center;
}

.summary-item .label {
  color: var(--mf-text-muted);
  font-size: 13px;
}

.summary-item .value {
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  font-weight: 600;
  font-size: 15px;
}

.summary-item.total .label {
  font-weight: 600;
  color: var(--mf-text-main);
}

.summary-item.total .value {
  font-size: 16px;
  font-weight: 700;
}
</style>
