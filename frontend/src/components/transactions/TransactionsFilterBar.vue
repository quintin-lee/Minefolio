<template>
  <el-form :inline="true" :model="filters" class="premium-filters">
    <el-form-item label="资产账户">
      <el-select
        :model-value="filters.asset_id"
        placeholder="全部资产"
        clearable
        class="filter-select"
        @update:model-value="emit('update-filter', 'asset_id', $event || '')"
      >
        <el-option v-for="a in assets" :key="a.id" :label="assetLabel(a)" :value="String(a.id)" />
      </el-select>
    </el-form-item>
    <el-form-item label="交易分类">
      <el-cascader
        :model-value="filters.category_id"
        :options="categoryTree as unknown as CascaderOption[]"
        :props="{
          checkStrictly: true,
          value: 'id',
          label: 'name',
          emitPath: false,
          children: 'children',
        }"
        placeholder="全部分类"
        clearable
        class="filter-select"
        @update:model-value="emit('update-filter', 'category_id', $event ?? '')"
      />
    </el-form-item>
    <el-form-item label="交易类型">
      <el-select
        :model-value="filters.type"
        placeholder="全部类型"
        clearable
        class="filter-select"
        @update:model-value="emit('update-filter', 'type', $event || '')"
      >
        <el-option
          v-for="tt in transactionTypes"
          :key="tt.value"
          :label="tt.label"
          :value="tt.value"
        />
      </el-select>
    </el-form-item>
    <el-form-item label="日期范围">
      <el-date-picker
        :model-value="filters.dateRange"
        type="daterange"
        start-placeholder="开始日期"
        end-placeholder="结束日期"
        value-format="YYYY-MM-DD"
        class="filter-date"
        @update:model-value="emit('update-filter', 'dateRange', $event)"
      />
    </el-form-item>
    <el-form-item class="filter-actions">
      <el-button type="primary" class="search-btn" @click="emit('search')">查询</el-button>
      <el-button class="reset-btn" @click="emit('reset')">重置</el-button>
    </el-form-item>
  </el-form>
</template>

<script setup lang="ts">
import type { CascaderOption } from 'element-plus'
import { assetLabel } from '@/utils/format'
import type { CategoryCascaderNode } from '@/utils/category-tree'
import type { Asset, Transaction } from '@/types'

export interface TransactionFiltersState {
  asset_id: string
  category_id: string | number
  type: string
  dateRange: string[] | null
}

defineProps<{
  filters: TransactionFiltersState
  assets: Asset[]
  categoryTree: CategoryCascaderNode[]
  transactionTypes: { value: Transaction['transaction_type']; label: string }[]
}>()

const emit = defineEmits<{
  'update-filter': [field: keyof TransactionFiltersState, value: unknown]
  search: []
  reset: []
}>()
</script>
