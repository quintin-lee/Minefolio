<template>
  <el-dialog
    :model-value="visible"
    :title="`「${planName || ''}」定投执行明细`"
    width="620px"
    class="premium-dialog"
    @update:model-value="emit('update:visible', $event)"
  >
    <el-table :data="executions" height="350">
      <el-table-column prop="period_date" label="执行日期" width="120" />
      <el-table-column label="状态" width="100">
        <template #default="{ row }">
          <el-tag v-if="row.status === 'confirmed'" size="small" type="success">已买入</el-tag>
          <el-tag v-else-if="row.status === 'skipped'" size="small" type="info">已跳过</el-tag>
          <el-tag v-else size="small" type="warning">待确认</el-tag>
        </template>
      </el-table-column>
      <el-table-column label="买入金额" min-width="110" align="right">
        <template #default="{ row }">
          <span class="mf-amount-mask"
            >¥{{ formatNumber(row.actual_amount || row.planned_amount) }}</span
          >
        </template>
      </el-table-column>
      <el-table-column label="成交净值" min-width="100" align="right">
        <template #default="{ row }">
          <span class="mf-amount-mask">{{
            row.executed_price ? Number(row.executed_price).toFixed(4) : '-'
          }}</span>
        </template>
      </el-table-column>
      <el-table-column label="买入份额" min-width="100" align="right">
        <template #default="{ row }">
          <span class="mf-amount-mask">{{
            row.executed_quantity ? Number(row.executed_quantity).toFixed(2) : '-'
          }}</span>
        </template>
      </el-table-column>
    </el-table>
  </el-dialog>
</template>

<script setup lang="ts">
import type { DcaExecution } from '@/types'

defineProps<{
  visible: boolean
  planName?: string
  executions: DcaExecution[]
  formatNumber: (num: number) => string
}>()

const emit = defineEmits<{
  'update:visible': [v: boolean]
}>()
</script>
