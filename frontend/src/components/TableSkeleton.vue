<template>
  <div class="mf-table-skeleton" role="status" aria-busy="true" :aria-label="label">
    <div v-for="r in rows" :key="r" class="mf-table-skeleton__row">
      <span
        v-for="c in columns"
        :key="c"
        class="mf-skeleton-block mf-table-skeleton__cell"
        :style="{ flex: c === 1 ? 1.4 : 1, width: cellWidth(r, c) }"
      />
    </div>
  </div>
</template>

<script setup lang="ts">
/**
 * Shimmer placeholder for table bodies during the first load, used inside an
 * el-table `#empty` slot so the "no data" illustration never flashes before data arrives.
 */
withDefaults(defineProps<{ rows?: number; columns?: number; label?: string }>(), {
  rows: 6,
  columns: 5,
  label: '加载中',
})

// Deterministic jitter so rows don't look like a uniform grid.
const WIDTHS = ['92%', '74%', '86%', '62%', '80%', '68%']
function cellWidth(r: number, c: number): string {
  return WIDTHS[(r * 3 + c) % WIDTHS.length] ?? '80%'
}
</script>

<style scoped>
.mf-table-skeleton {
  width: 100%;
  padding: var(--mf-spacing-sm) var(--mf-spacing-md);
  text-align: left;
}

.mf-table-skeleton__row {
  display: flex;
  gap: var(--mf-spacing-lg);
  align-items: center;
  height: 44px;
  border-bottom: 1px solid var(--mf-border-subtle);
}

.mf-table-skeleton__row:last-child {
  border-bottom: none;
}

.mf-table-skeleton__cell {
  height: 12px;
  max-width: 100%;
}
</style>
