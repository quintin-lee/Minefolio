<template>
  <!-- Dashboard Metric Cards -->
  <div class="metrics-grid">
    <div class="metric-card">
      <div class="metric-icon-wrap primary">
        <Icon icon="ph:play-circle-duotone" class="metric-icon" />
      </div>
      <div class="metric-body">
        <div class="metric-label">运行中任务数</div>
        <div class="metric-value tabular-nums">{{ dashboard?.active_jobs ?? 0 }}</div>
      </div>
    </div>

    <div class="metric-card">
      <div class="metric-icon-wrap success">
        <Icon icon="ph:lightning-duotone" class="metric-icon" />
      </div>
      <div class="metric-body">
        <div class="metric-label">今日调度触发</div>
        <div class="metric-value tabular-nums">
          {{ dashboard?.today_runs ?? 0 }} <span class="unit-text">次</span>
        </div>
      </div>
    </div>

    <div class="metric-card">
      <div class="metric-icon-wrap warning">
        <Icon icon="ph:hourglass-duotone" class="metric-icon" />
      </div>
      <div class="metric-body">
        <div class="metric-label">下次计划触发</div>
        <div class="metric-value small" :title="dashboard?.next_run_job?.name || '暂无计划任务'">
          {{ dashboard?.next_run_job?.name ? `${dashboard.next_run_job.name}` : '暂无计划' }}
        </div>
        <div v-if="dashboard?.next_run_job?.next_run_at" class="metric-sub tabular-nums">
          {{ dashboard.next_run_job.next_run_at }}
        </div>
      </div>
    </div>

    <div class="metric-card clickable" @click="emit('openChannel')">
      <div class="metric-icon-wrap info">
        <Icon icon="ph:bell-ringing-duotone" class="metric-icon" />
      </div>
      <div class="metric-body">
        <div class="metric-label">个人微信通道</div>
        <div class="metric-value small">
          <template
            v-if="dashboard?.push_channel && dashboard.push_channel.channel_type !== 'none'"
          >
            <span class="channel-name">{{ dashboard.push_channel.channel_name || '已配置' }}</span>
            <el-tag size="small" :type="pushChannelTagType" class="channel-tag">
              {{ pushChannelTagLabel }}
            </el-tag>
          </template>
          <template v-else>
            <span class="channel-empty">未绑定 (点击配置)</span>
          </template>
        </div>
        <div class="metric-sub channel-type-sub">
          {{ formatChannelType(dashboard?.push_channel?.channel_type) }}
        </div>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { Icon } from '@iconify/vue'
import type { SchedulerDashboard } from '@/types'
import { formatChannelType } from '@/composables/useSchedulerPage'

defineProps<{
  dashboard: SchedulerDashboard | null
  pushChannelTagType: 'success' | 'warning' | 'danger'
  pushChannelTagLabel: string
}>()

const emit = defineEmits<{
  openChannel: []
}>()
</script>

<style scoped>
/* Metric Cards */
.metrics-grid {
  flex-shrink: 0;
  display: grid;
  grid-template-columns: repeat(4, 1fr);
  gap: 16px;
}

.metric-card {
  display: flex;
  align-items: center;
  gap: 16px;
  padding: 14px 18px;
  background: var(--mf-surface-card, var(--el-bg-color));
  border: 1px solid var(--mf-border, var(--el-border-color-lighter));
  border-radius: var(--mf-radius-md, 10px);
  box-shadow: var(--mf-shadow-sm, 0 1px 3px rgba(0, 0, 0, 0.04));
  transition:
    transform 0.2s cubic-bezier(0.4, 0, 0.2, 1),
    box-shadow 0.2s cubic-bezier(0.4, 0, 0.2, 1),
    border-color 0.2s ease;
}

.metric-card.clickable {
  cursor: pointer;
}

.metric-card.clickable:hover {
  transform: translateY(-2px);
  border-color: var(--mf-border-hover, var(--el-color-primary));
  box-shadow: var(--mf-shadow-glow, 0 4px 16px rgba(59, 130, 246, 0.2));
}

.metric-icon-wrap {
  display: flex;
  align-items: center;
  justify-content: center;
  width: 48px;
  height: 48px;
  border-radius: 12px;
  flex-shrink: 0;
}

.metric-icon-wrap.primary {
  background: var(--mf-primary-light, rgba(59, 130, 246, 0.12));
  color: var(--mf-primary, #3b82f6);
}

.metric-icon-wrap.success {
  background: var(--mf-success-light, rgba(16, 185, 129, 0.14));
  color: var(--mf-success, #10b981);
}

.metric-icon-wrap.warning {
  background: var(--mf-warning-light, rgba(245, 158, 11, 0.14));
  color: var(--mf-warning, #f59e0b);
}

.metric-icon-wrap.info {
  background: rgba(16, 185, 129, 0.14);
  color: #10b981;
}

.metric-icon {
  font-size: 26px;
}

.metric-body {
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

.metric-label {
  font-size: 12px;
  color: var(--el-text-color-secondary);
  margin-bottom: 4px;
}

.metric-value {
  font-size: 20px;
  font-weight: 700;
  color: var(--el-text-color-primary);
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.unit-text {
  font-size: 13px;
  font-weight: 400;
  color: var(--el-text-color-secondary);
}

.metric-value.small {
  font-size: 14px;
  display: flex;
  align-items: center;
  gap: 6px;
}

.metric-sub {
  font-size: 11px;
  color: var(--el-text-color-placeholder);
  margin-top: 2px;
}

.channel-name {
  font-weight: 600;
}

.channel-empty {
  color: var(--el-text-color-placeholder);
  font-size: 13px;
}

.tabular-nums {
  font-variant-numeric: tabular-nums;
}

@media (max-width: 1200px) {
  .metrics-grid {
    grid-template-columns: repeat(2, 1fr);
  }
}

@media (max-width: 640px) {
  .metrics-grid {
    grid-template-columns: 1fr;
  }
}
</style>
