<template>
  <SmartBillImportDialog
    :visible="visible"
    target="daily_expenses"
    @update:visible="emit('update:visible', $event)"
    @imported="emit('imported')"
  />
</template>

<script setup lang="ts">
import SmartBillImportDialog from '@/components/import/SmartBillImportDialog.vue'

defineProps<{
  visible: boolean
}>()

const emit = defineEmits<{
  'update:visible': [v: boolean]
  imported: []
}>()
</script>
