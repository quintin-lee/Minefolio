<template>
  <!-- Filter Toolbar -->
  <div class="toolbar-card">
    <div class="search-filter-wrap">
      <el-input
        :model-value="searchQuery"
        placeholder="搜索任务名称、描述或 Cron 规则..."
        clearable
        class="search-input"
        @update:model-value="emit('update:searchQuery', String($event ?? ''))"
      >
        <template #prefix>
          <Icon icon="ph:magnifying-glass" class="search-icon" />
        </template>
      </el-input>

      <el-radio-group
        :model-value="selectedType"
        size="default"
        class="type-filter"
        @update:model-value="emit('update:selectedType', String($event ?? 'all'))"
      >
        <el-radio-button value="all">全部任务</el-radio-button>
        <el-radio-button value="system_builtin">系统内置</el-radio-button>
        <el-radio-button value="custom">自定义任务</el-radio-button>
        <el-radio-button value="ai_prompt">AI 研报</el-radio-button>
        <el-radio-button value="structured_report">结构报表</el-radio-button>
      </el-radio-group>
    </div>

    <div class="toggle-stats-wrap">
      <el-checkbox
        :model-value="enabledOnly"
        @update:model-value="emit('update:enabledOnly', Boolean($event))"
      >
        仅显示已启用任务
      </el-checkbox>

      <div class="stats-pills">
        <span class="pill-item">
          共 <b>{{ jobsTotal }}</b> 个任务
        </span>
        <span class="pill-divider">·</span>
        <span class="pill-item builtin">
          内置 <b>{{ builtinJobsCount }}</b>
        </span>
        <span class="pill-divider">·</span>
        <span class="pill-item custom">
          自定义 <b>{{ customJobsCount }}</b>
        </span>
        <span class="pill-divider">·</span>
        <span class="pill-item success">
          已启用 <b>{{ enabledJobsCount }}</b>
        </span>
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { Icon } from '@iconify/vue'

defineProps<{
  searchQuery: string
  selectedType: string
  enabledOnly: boolean
  jobsTotal: number
  builtinJobsCount: number
  customJobsCount: number
  enabledJobsCount: number
}>()

const emit = defineEmits<{
  'update:searchQuery': [val: string]
  'update:selectedType': [val: string]
  'update:enabledOnly': [val: boolean]
}>()
</script>

<style scoped>
/* Toolbar */
.toolbar-card {
  flex-shrink: 0;
  display: flex;
  justify-content: space-between;
  align-items: center;
  padding: 14px 18px;
  background: var(--mf-surface-card, var(--el-bg-color));
  border: 1px solid var(--mf-border, var(--el-border-color-lighter));
  border-radius: 8px;
  gap: 16px;
}

.search-filter-wrap {
  display: flex;
  align-items: center;
  gap: 12px;
  flex: 1;
}

.search-input {
  max-width: 320px;
}

.toggle-stats-wrap {
  display: flex;
  align-items: center;
  gap: 16px;
}

.stats-pills {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 13px;
  color: var(--el-text-color-secondary);
}

.stats-pills .pill-item.success b {
  color: var(--el-color-success);
}

.stats-pills .pill-item.builtin b {
  color: #0284c7;
}

.stats-pills .pill-item.custom b {
  color: #8b5cf6;
}

.pill-divider {
  color: var(--el-border-color);
}

@media (max-width: 1360px) {
  .toolbar-card {
    flex-direction: column;
    align-items: stretch;
    gap: 10px;
  }
  .type-filter {
    display: flex;
    flex-wrap: wrap;
    row-gap: 6px;
  }
  .type-filter :deep(.el-radio-button__inner) {
    padding: 7px 11px;
  }
}

@media (max-width: 900px) {
  .toolbar-card {
    flex-direction: column;
    align-items: stretch;
    gap: 14px;
  }
  .search-filter-wrap {
    flex-direction: column;
    align-items: stretch;
  }
  .search-input {
    max-width: 100%;
  }
  .toggle-stats-wrap {
    justify-content: space-between;
  }
}
</style>
