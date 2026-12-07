<template>
  <span
    v-if="!isOnline"
    class="net-status-pill is-offline"
    :title="t('viewsMobileCore.mobileComponents.syncBanner.offlineTitle')"
    >{{ t('viewsMobileCore.mobileComponents.syncBanner.offlineLabel') }}</span
  >
  <span
    v-else-if="pendingCount > 0 || conflictCount > 0"
    class="net-status-pill is-pending"
    :title="t('viewsMobileCore.mobileComponents.syncBanner.pendingTitle')"
    @click="$emit('click')"
  >
    <template v-if="pendingCount > 0">{{
      t('viewsMobileCore.mobileComponents.syncBanner.pendingLabel', { count: pendingCount })
    }}</template>
    <template v-else>{{
      t('viewsMobileCore.mobileComponents.syncBanner.conflictLabel', { count: conflictCount })
    }}</template>
  </span>
</template>

<script setup lang="ts">
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()

defineProps<{
  isOnline: boolean
  pendingCount: number
  conflictCount: number
  syncing: boolean
}>()
defineEmits<{ (e: 'click'): void }>()
</script>

<style scoped>
.net-status-pill {
  font-size: 11px;
  font-weight: 600;
  padding: 2px 8px;
  border-radius: 999px;
  line-height: 1.5;
  white-space: nowrap;
}
.net-status-pill.is-offline {
  background: rgba(var(--mf-danger-rgb), 0.14);
  color: var(--mf-danger);
  border: 1px solid rgba(var(--mf-danger-rgb), 0.35);
}
.net-status-pill.is-pending {
  background: rgba(var(--mf-warning-rgb), 0.14);
  color: var(--mf-warning);
  border: 1px solid rgba(var(--mf-warning-rgb), 0.35);
  cursor: pointer;
}
</style>
