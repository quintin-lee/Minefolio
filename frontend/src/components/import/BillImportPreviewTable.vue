<template>
  <div v-loading="loading" class="preview-wrap">
    <div v-if="preview" class="preview-stats">
      <el-tag type="info" effect="plain">共 {{ preview.total }} 条</el-tag>
      <el-tag type="success" effect="light">就绪 {{ preview.ready_count }}</el-tag>
      <el-tag type="warning" effect="light">重复跳过 {{ preview.duplicate_count }}</el-tag>
      <el-tag v-if="preview.invalid_count > 0" type="danger" effect="light">
        异常 {{ preview.invalid_count }}
      </el-tag>
      <el-tag v-if="preview.matched_rules_count > 0" type="primary" effect="plain">
        规则命中 {{ preview.matched_rules_count }}
      </el-tag>
    </div>

    <div class="preview-defaults">
      <div class="default-item">
        <span class="default-label">默认资产兜底</span>
        <el-select
          :model-value="defaultAssetId"
          placeholder="未匹配到资产时使用"
          clearable
          filterable
          size="small"
          style="width: 190px"
          @update:model-value="emit('update:defaultAssetId', $event || undefined)"
        >
          <el-option v-for="a in assets" :key="a.id" :label="formatAssetLabel(a)" :value="a.id" />
        </el-select>
      </div>
      <div v-if="target === 'daily_expenses'" class="default-item">
        <span class="default-label">默认分类兜底</span>
        <el-select
          :model-value="defaultCategoryId"
          placeholder="未匹配规则时使用"
          clearable
          filterable
          size="small"
          style="width: 180px"
          @update:model-value="emit('update:defaultCategoryId', $event || undefined)"
        >
          <el-option v-for="c in categories" :key="c.id" :label="c.name" :value="c.id" />
        </el-select>
      </div>
      <div class="default-item">
        <el-switch
          :model-value="skipDuplicates"
          active-text="跳过重复交易"
          size="small"
          @update:model-value="emit('update:skipDuplicates', Boolean($event))"
        />
      </div>
      <el-button size="small" plain @click="emit('refresh-preview')">重新校验</el-button>
    </div>

    <el-table :data="tableRows" max-height="320" size="small" border style="width: 100%">
      <el-table-column label="状态" width="98">
        <template #default="{ row }">
          <el-tag :type="statusTagType(row.preview?.status)" size="small">
            {{ statusLabel(row.preview) }}
          </el-tag>
        </template>
      </el-table-column>
      <el-table-column prop="raw.date" label="日期" width="136" show-overflow-tooltip />
      <el-table-column label="类型" width="78">
        <template #default="{ row }">
          <span>{{ row.preview?.resolved_type || row.raw.type }}</span>
        </template>
      </el-table-column>
      <el-table-column label="金额" width="110" align="right">
        <template #default="{ row }">
          <span class="mono-num">{{ row.raw.amount }} {{ row.raw.currency || 'CNY' }}</span>
        </template>
      </el-table-column>
      <el-table-column label="资产" min-width="150">
        <template #default="{ row }">
          <el-select
            :model-value="effectiveAssetId(row)"
            placeholder="选择资产"
            size="small"
            filterable
            clearable
            style="width: 100%"
            @update:model-value="onOverride(row.raw.row_index, 'asset_id', $event)"
          >
            <el-option v-for="a in assets" :key="a.id" :label="formatAssetLabel(a)" :value="a.id" />
          </el-select>
        </template>
      </el-table-column>
      <el-table-column v-if="target === 'daily_expenses'" label="分类" min-width="140">
        <template #default="{ row }">
          <el-select
            :model-value="effectiveCategoryId(row)"
            placeholder="选择分类"
            size="small"
            filterable
            clearable
            style="width: 100%"
            @update:model-value="onOverride(row.raw.row_index, 'category_id', $event)"
          >
            <el-option v-for="c in categories" :key="c.id" :label="c.name" :value="c.id" />
          </el-select>
        </template>
      </el-table-column>
      <el-table-column label="摘要 / 错误" min-width="180" show-overflow-tooltip>
        <template #default="{ row }">
          <span v-if="row.preview?.error" class="row-err">{{ row.preview.error }}</span>
          <span v-else>{{ row.raw.symbol || row.raw.note || row.raw.counterparty || '—' }}</span>
        </template>
      </el-table-column>
    </el-table>
  </div>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import type {
  BillImportPreviewResult,
  BillImportPreviewRow,
  BillImportTarget,
} from '@/api/billImport'
import type { Asset, Category } from '@/types'
import type { ParsedBillRow } from '@/utils/importers'

export interface RowOverride {
  asset_id?: number
  category_id?: number
}

const props = defineProps<{
  target: BillImportTarget
  parsedRows: ParsedBillRow[]
  preview: BillImportPreviewResult | null
  loading: boolean
  assets: Asset[]
  categories: Category[]
  defaultAssetId?: number
  defaultCategoryId?: number
  skipDuplicates: boolean
  rowOverrides: Record<number, RowOverride>
}>()

const emit = defineEmits<{
  'update:defaultAssetId': [val: number | undefined]
  'update:defaultCategoryId': [val: number | undefined]
  'update:skipDuplicates': [val: boolean]
  'override-row': [rowIndex: number, patch: RowOverride]
  'refresh-preview': []
}>()

const previewByIndex = computed(() => {
  const map = new Map<number, BillImportPreviewRow>()
  for (const r of props.preview?.rows ?? []) {
    map.set(r.row_index, r)
  }
  return map
})

const tableRows = computed(() =>
  props.parsedRows.map((raw) => ({
    raw,
    preview: previewByIndex.value.get(raw.row_index),
  })),
)

function formatAssetLabel(a: Asset): string {
  return a.account_name ? `${a.account_name} · ${a.name}` : a.name
}

function effectiveAssetId(rawRow: unknown): number | undefined {
  const row = rawRow as { raw: ParsedBillRow; preview?: BillImportPreviewRow }
  const ov = props.rowOverrides[row.raw.row_index]?.asset_id
  if (ov && ov > 0) return ov
  const resolved = row.preview?.resolved_asset_id
  return resolved && resolved > 0 ? resolved : undefined
}

function effectiveCategoryId(rawRow: unknown): number | undefined {
  const row = rawRow as { raw: ParsedBillRow; preview?: BillImportPreviewRow }
  const ov = props.rowOverrides[row.raw.row_index]?.category_id
  if (ov && ov > 0) return ov
  const resolved = row.preview?.resolved_category_id
  return resolved && resolved > 0 ? resolved : undefined
}

function onOverride(rowIndex: number, key: keyof RowOverride, val: unknown) {
  const num = Number(val)
  emit('override-row', rowIndex, {
    ...props.rowOverrides[rowIndex],
    [key]: Number.isFinite(num) && num > 0 ? num : undefined,
  })
}

function statusTagType(status?: BillImportPreviewRow['status']) {
  if (status === 'ready') return 'success'
  if (status === 'duplicate') return 'warning'
  if (status === 'invalid') return 'danger'
  return 'info'
}

function statusLabel(p?: BillImportPreviewRow): string {
  if (!p) return '待校验'
  if (p.status === 'ready') return '就绪'
  if (p.status === 'duplicate') return p.duplicate_reason === 'batch' ? '批次重复' : '库内重复'
  return '异常'
}
</script>

<style scoped>
.preview-wrap {
  display: flex;
  flex-direction: column;
  gap: 12px;
}

.preview-stats {
  display: flex;
  flex-wrap: wrap;
  gap: 8px;
}

.preview-defaults {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 12px;
}

.default-item {
  display: flex;
  align-items: center;
  gap: 6px;
}

.default-label {
  font-size: 12px;
  color: var(--mf-text-muted);
}

.mono-num {
  font-variant-numeric: tabular-nums;
}

.row-err {
  color: var(--el-color-danger);
}
</style>
