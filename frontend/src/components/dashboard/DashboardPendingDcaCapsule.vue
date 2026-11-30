<template>
  <div v-if="count > 0" class="floating-alert-capsule">
    <div class="capsule-left">
      <span class="pulse-dot-amber"></span>
      <span>
        您有 <strong>{{ count }}</strong> 项定投计划待执行
      </span>
    </div>
    <el-button type="primary" link size="small" class="capsule-btn" @click="emit('handle')">
      立即处理 <el-icon><ArrowRight /></el-icon>
    </el-button>
  </div>
</template>

<script setup lang="ts">
import { ArrowRight } from '@element-plus/icons-vue'

defineProps<{
  count: number
}>()

const emit = defineEmits<{
  handle: []
}>()
</script>

<style scoped>
/* 灵动微胶囊待办 */
.floating-alert-capsule {
  display: flex;
  justify-content: space-between;
  align-items: center;
  background: linear-gradient(135deg, rgba(245, 158, 11, 0.12), rgba(245, 158, 11, 0.05));
  border: 1px solid var(--mf-warning-border);
  border-radius: var(--mf-radius-pill);
  padding: 6px 16px;
  margin-bottom: 4px;
  box-shadow: var(--mf-shadow-sm);
}

.floating-alert-capsule strong {
  color: var(--mf-warning);
}

.capsule-left {
  display: flex;
  align-items: center;
  gap: 10px;
  font-size: 13px;
  color: var(--mf-text-regular);
}

.pulse-dot-amber {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  background: var(--mf-warning);
  box-shadow: 0 0 8px var(--mf-warning);
  animation: pulse-glow 2s infinite ease-in-out;
}

.capsule-btn {
  font-weight: 600;
}
</style>
