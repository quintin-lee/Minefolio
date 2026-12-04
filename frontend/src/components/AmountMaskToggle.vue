<template>
  <el-tooltip :content="tooltip" placement="bottom" :show-after="300">
    <button class="amount-toggle-btn" :aria-label="tooltip" @click="toggle">
      <Icon :icon="currentIcon" class="amount-icon" />
    </button>
  </el-tooltip>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { Icon } from '@iconify/vue'
import { useDisplaySettingsStore } from '@/stores/display-settings'
import { t } from '@/utils/locale'

const store = useDisplaySettingsStore()

const currentIcon = computed(() => {
  return store.showAmount ? 'ph:eye' : 'ph:eye-closed'
})

const tooltip = computed(() => {
  return store.showAmount ? t('settings.amountMaskHintOff') : t('settings.amountMaskHintOn')
})

function toggle() {
  store.toggle()
}
</script>

<style scoped>
.amount-toggle-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 34px;
  height: 34px;
  border-radius: var(--mf-radius-md);
  background: transparent;
  border: 1px solid transparent;
  color: var(--mf-text-muted);
  cursor: pointer;
  transition: var(--mf-transition);
  padding: 0;
  outline: none;
}

.amount-toggle-btn:hover {
  background: var(--mf-surface-hover);
  border-color: var(--mf-border);
  color: var(--mf-primary);
}

.amount-icon {
  font-size: 17px;
  transition: transform 0.2s ease;
}

.amount-toggle-btn:hover .amount-icon {
  transform: scale(1.06);
}
</style>
