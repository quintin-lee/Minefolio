<template>
  <div
    class="mf-cg-skeleton"
    :class="`mf-cg-skeleton--${variant}`"
    role="status"
    aria-busy="true"
    :aria-label="label"
  >
    <div v-for="n in count" :key="n" class="mf-skeleton-card mf-cg-skeleton__card">
      <template v-if="variant === 'grid'">
        <div class="mf-cg-skeleton__head">
          <span class="mf-skeleton-block mf-cg-skeleton__avatar" />
          <div class="mf-cg-skeleton__titles">
            <span class="mf-skeleton-block" style="width: 58%; height: 14px" />
            <span class="mf-skeleton-block" style="width: 36%; height: 11px" />
          </div>
        </div>
        <span class="mf-skeleton-block" style="width: 92%; height: 11px" />
        <span class="mf-skeleton-block" style="width: 74%; height: 11px" />
        <div class="mf-cg-skeleton__foot">
          <span class="mf-skeleton-block" style="width: 32%; height: 18px" />
          <span class="mf-skeleton-block" style="width: 24%; height: 18px" />
        </div>
      </template>
      <template v-else-if="variant === 'list'">
        <div class="mf-cg-skeleton__row">
          <span class="mf-skeleton-block" style="width: 64px; height: 18px" />
          <span class="mf-skeleton-block" style="width: 96px; height: 12px" />
        </div>
        <span class="mf-skeleton-block" style="width: 56%; height: 15px" />
        <span class="mf-skeleton-block" style="width: 94%; height: 11px" />
        <span class="mf-skeleton-block" style="width: 78%; height: 11px" />
      </template>
      <template v-else>
        <span class="mf-skeleton-block" style="width: 44%; height: 11px" />
        <span class="mf-skeleton-block" style="width: 76%; height: 22px" />
      </template>
    </div>
  </div>
</template>

<script setup lang="ts">
/** Shimmer placeholder for card grids, timeline/notification lists, and metric grids. */
withDefaults(
  defineProps<{
    variant?: 'grid' | 'list' | 'metrics'
    count?: number
    label?: string
  }>(),
  { variant: 'grid', count: 6, label: '加载中' },
)
</script>

<style scoped>
.mf-cg-skeleton {
  display: grid;
  width: 100%;
}
.mf-cg-skeleton--grid {
  grid-template-columns: repeat(auto-fill, minmax(280px, 1fr));
  gap: 16px;
}
.mf-cg-skeleton--list {
  grid-template-columns: minmax(0, 1fr);
  gap: 12px;
}
.mf-cg-skeleton--metrics {
  grid-template-columns: repeat(4, minmax(0, 1fr));
  gap: 12px;
}
.mf-cg-skeleton__card {
  display: flex;
  flex-direction: column;
  gap: 10px;
  padding: 16px 18px;
}
.mf-cg-skeleton__head {
  display: flex;
  align-items: center;
  gap: 12px;
}
.mf-cg-skeleton__avatar {
  width: 36px;
  height: 36px;
  border-radius: 50%;
  flex-shrink: 0;
}
.mf-cg-skeleton__titles {
  flex: 1;
  display: flex;
  flex-direction: column;
  gap: 6px;
}
.mf-cg-skeleton__row,
.mf-cg-skeleton__foot {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 10px;
}
.mf-cg-skeleton__foot {
  margin-top: 4px;
}
@media (max-width: 900px) {
  .mf-cg-skeleton--metrics {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }
}
</style>
