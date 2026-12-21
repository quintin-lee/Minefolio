<template>
  <EmptyState
    v-if="!hasFxData"
    icon="ph:currency-circle-dollar-duotone"
    title="暂无外币资产"
    description="添加非 CNY 币种（如 USD / HKD / EUR）的资产后查看汇兑损益"
  />
  <template v-else-if="fxPnlData">
    <div class="tab-layout">
      <!-- 汇兑指标卡片 -->
      <div class="metric-cards fx-metrics">
        <div class="metric-card">
          <div class="metric-label">境外资产现值 (折算 CNY)</div>
          <div class="metric-value mf-amount-mask">
            {{ formatCurrency(fxPnlData.total_foreign_market_base) }}
          </div>
        </div>
        <div class="metric-card">
          <div class="metric-label">境外资产原成本 (折算 CNY)</div>
          <div class="metric-value mf-amount-mask">
            {{ formatCurrency(fxPnlData.total_foreign_cost_base) }}
          </div>
        </div>
        <div class="metric-card">
          <div class="metric-label">资产自身价格盈亏</div>
          <div
            class="metric-value mf-amount-mask"
            :class="amountClass(fxPnlData.total_asset_pnl_base, 'gain-text', 'loss-text')"
          >
            {{ fxPnlData.total_asset_pnl_base > 0 ? '+' : ''
            }}{{ formatCurrency(fxPnlData.total_asset_pnl_base) }}
          </div>
        </div>
        <div class="metric-card highlight">
          <div class="metric-label">纯汇率波动损益 (FX PnL)</div>
          <div
            class="metric-value mf-amount-mask"
            :class="amountClass(fxPnlData.total_fx_pnl_base, 'gain-text', 'loss-text')"
          >
            {{ fxPnlData.total_fx_pnl_base > 0 ? '+' : ''
            }}{{ formatCurrency(fxPnlData.total_fx_pnl_base) }}
          </div>
        </div>
        <div class="metric-card">
          <div class="metric-label">综合总盈亏 (CNY)</div>
          <div
            class="metric-value mf-amount-mask"
            :class="amountClass(fxPnlData.total_combined_pnl_base, 'gain-text', 'loss-text')"
          >
            {{ fxPnlData.total_combined_pnl_base > 0 ? '+' : ''
            }}{{ formatCurrency(fxPnlData.total_combined_pnl_base) }}
          </div>
        </div>
      </div>

      <!-- 外汇明细表格 -->
      <div class="report-card fx-table-card">
        <div class="card-header">
          <h3>外币资产汇兑收益与价格回报拆解</h3>
        </div>
        <el-table :data="fxPnlData.assets" stripe size="small" class="premium-table">
          <el-table-column
            prop="asset_name"
            label="资产名称"
            min-width="140"
            show-overflow-tooltip
          />
          <el-table-column prop="currency" label="币种" width="80" align="center" />
          <el-table-column prop="cost_basis_orig" label="原币成本" width="110" align="right">
            <template #default="{ row }">
              <span class="mf-amount-mask">{{ Number(row.cost_basis_orig).toLocaleString() }}</span>
            </template>
          </el-table-column>
          <el-table-column prop="current_value_orig" label="原币现值" width="110" align="right">
            <template #default="{ row }">
              <span class="mf-amount-mask">{{
                Number(row.current_value_orig).toLocaleString()
              }}</span>
            </template>
          </el-table-column>
          <el-table-column prop="cost_fx_rate" label="买入汇率" width="100" align="right">
            <template #default="{ row }">{{ Number(row.cost_fx_rate).toFixed(4) }}</template>
          </el-table-column>
          <el-table-column prop="current_fx_rate" label="当前汇率" width="100" align="right">
            <template #default="{ row }">{{ Number(row.current_fx_rate).toFixed(4) }}</template>
          </el-table-column>
          <el-table-column prop="asset_pnl_base" label="资产标的盈亏 (¥)" width="130" align="right">
            <template #default="{ row }">
              <span
                :class="[
                  'mf-amount-mask',
                  amountClass(row.asset_pnl_base, 'gain-text', 'loss-text'),
                ]"
              >
                {{ row.asset_pnl_base > 0 ? '+' : '' }}{{ Number(row.asset_pnl_base).toFixed(2) }}
              </span>
            </template>
          </el-table-column>
          <el-table-column prop="fx_pnl_base" label="汇率波动损益 (¥)" width="130" align="right">
            <template #default="{ row }">
              <span
                :class="['mf-amount-mask', amountClass(row.fx_pnl_base, 'gain-text', 'loss-text')]"
              >
                {{ row.fx_pnl_base > 0 ? '+' : '' }}{{ Number(row.fx_pnl_base).toFixed(2) }}
              </span>
            </template>
          </el-table-column>
          <el-table-column
            prop="combined_pnl_base"
            label="综合总回报 (¥)"
            width="130"
            align="right"
          >
            <template #default="{ row }">
              <span
                :class="[
                  'mf-amount-mask',
                  amountClass(row.combined_pnl_base, 'gain-text', 'loss-text'),
                ]"
              >
                {{ row.combined_pnl_base > 0 ? '+' : ''
                }}{{ Number(row.combined_pnl_base).toFixed(2) }}
              </span>
            </template>
          </el-table-column>
        </el-table>
      </div>
    </div>
  </template>
</template>

<script setup lang="ts">
import { formatCurrency, amountClass } from '@/utils/format'
import EmptyState from '@/components/EmptyState.vue'
import type { FxPnlReport } from '@/types'

defineProps<{
  hasFxData: boolean
  fxPnlData: FxPnlReport | null
}>()
</script>

<style scoped>
.fx-metrics {
  margin-bottom: 16px;
}

.fx-table-card {
  flex: 1;
  min-height: 0;
}
</style>
