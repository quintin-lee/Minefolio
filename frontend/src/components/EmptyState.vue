<template>
  <div class="mf-empty" :class="{ 'mf-empty--compact': compact }">
    <div class="mf-empty__medallion" aria-hidden="true">
      <Icon :icon="icon" class="mf-empty__icon" />
    </div>
    <div class="mf-empty__title">{{ title }}</div>
    <p v-if="description" class="mf-empty__desc">{{ description }}</p>
    <div v-if="$slots.default" class="mf-empty__actions">
      <slot />
    </div>
  </div>
</template>

<script setup lang="ts">
import { Icon } from '@iconify/vue'

withDefaults(
  defineProps<{
    title: string
    description?: string
    icon?: string
    compact?: boolean
  }>(),
  {
    icon: 'ph:tray-duotone',
    compact: false,
  },
)
</script>

<style scoped>
.mf-empty {
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  text-align: center;
  padding: 36px 20px;
}

.mf-empty--compact {
  padding: 20px 14px;
}

.mf-empty__medallion {
  width: 56px;
  height: 56px;
  border-radius: 50%;
  display: flex;
  align-items: center;
  justify-content: center;
  margin-bottom: 12px;
  background: radial-gradient(
    circle at 30% 25%,
    rgba(var(--mf-primary-rgb), 0.18),
    rgba(var(--mf-accent-rgb), 0.06)
  );
  border: 1px solid var(--mf-border);
  box-shadow: var(--mf-shadow-sm);
}

.mf-empty--compact .mf-empty__medallion {
  width: 44px;
  height: 44px;
  margin-bottom: 10px;
}

.mf-empty__icon {
  font-size: 26px;
  color: var(--mf-primary);
}

.mf-empty--compact .mf-empty__icon {
  font-size: 20px;
}

.mf-empty__title {
  font-size: 14px;
  font-weight: 600;
  color: var(--mf-text-main);
  line-height: 1.4;
}

.mf-empty__desc {
  margin: 6px 0 0;
  font-size: 12.5px;
  color: var(--mf-text-muted);
  max-width: 320px;
  line-height: 1.5;
}

.mf-empty__actions {
  margin-top: 14px;
  display: flex;
  gap: 8px;
  justify-content: center;
}
</style>
