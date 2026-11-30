<template>
  <!-- 绑定码展示区域 -->
  <transition name="el-fade-in">
    <div v-if="bindToken" class="bind-token-card">
      <div class="token-header">
        <div class="token-title">
          <Icon icon="ph:shield-check-bold" width="20" class="token-shield-icon" />
          <span>{{ t('settings.bindTokenTitle') }}</span>
        </div>
        <el-tag :type="remainingSeconds > 60 ? 'warning' : 'danger'" effect="light" round>
          <Icon icon="ph:timer-bold" width="14" style="margin-right: 4px; vertical-align: -2px" />
          {{ formattedRemainingTime }}
        </el-tag>
      </div>

      <p class="token-hint">{{ t('settings.bindTokenHint') }}</p>

      <div class="token-code-row">
        <code class="bind-command mono">/bind {{ bindToken }}</code>
        <el-button type="primary" size="small" @click="emit('copy')">
          <Icon icon="ph:copy" width="14" style="margin-right: 4px" />
          {{ t('settings.copyCommand') }}
        </el-button>
      </div>

      <div class="token-extra-tip">
        <Icon icon="ph:info" width="14" />
        <span>
          {{ t('settings.bindDirectHint') }}
          <code class="inline-code mono">/bind &lt;用户名&gt; &lt;密码&gt;</code>
        </span>
      </div>
    </div>
  </transition>
</template>

<script setup lang="ts">
import { Icon } from '@iconify/vue'
import { t } from '@/utils/locale'

defineProps<{
  bindToken: string | null
  remainingSeconds: number
  formattedRemainingTime: string
}>()

const emit = defineEmits<{
  copy: []
}>()
</script>

<style scoped>
.bind-token-card {
  background: var(--el-color-primary-light-9);
  border: 1px solid var(--el-color-primary-light-7);
  border-radius: 12px;
  padding: 16px 20px;
  margin-bottom: 24px;
}

.token-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 8px;
}

.token-title {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 14px;
  font-weight: 600;
  color: var(--el-color-primary-dark-2);
}

.token-shield-icon {
  color: var(--el-color-primary);
}

.token-hint {
  margin: 0 0 12px 0;
  font-size: 13px;
  color: var(--mf-text-main);
}

.token-code-row {
  display: flex;
  align-items: center;
  gap: 12px;
  background: var(--mf-card-bg, #ffffff);
  border: 1px solid var(--mf-border, #e5e7eb);
  border-radius: 8px;
  padding: 8px 12px;
  margin-bottom: 10px;
}

.bind-command {
  flex: 1;
  font-size: 13px;
  color: var(--el-color-primary);
  word-break: break-all;
}

.token-extra-tip {
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 12px;
  color: var(--mf-text-muted);
}

.inline-code {
  background: rgba(0, 0, 0, 0.05);
  padding: 2px 6px;
  border-radius: 4px;
  color: var(--mf-text-main);
}

.mono {
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
}
</style>
