<template>
  <div v-if="activeTab === 'raw'" class="pane raw-json-pane">
    <div class="pane-header">
      <div class="pane-title">
        <Icon icon="ph:file-code-bold" class="pane-icon" />
        <span>完整 Trace JSON 报文</span>
      </div>
      <button class="pane-action-btn primary" @click="emit('copy', formattedJson, '原始 JSON')">
        <Icon icon="ph:copy" />
        <span>复制完整 JSON</span>
      </button>
    </div>
    <div class="pane-body json-scroll">
      <pre class="json-code mono-text">{{ formattedJson }}</pre>
    </div>
  </div>

  <div v-else-if="activeTab === 'params'" class="pane params-pane">
    <div class="pane-header">
      <div class="pane-title">
        <Icon icon="ph:table-bold" class="pane-icon" />
        <span>元数据与调用参数明细</span>
      </div>
    </div>
    <div class="pane-body params-scroll">
      <table class="params-table">
        <tbody>
          <tr>
            <td class="param-key">Trace ID</td>
            <td class="param-val mono-text">{{ detail.id }}</td>
          </tr>
          <tr>
            <td class="param-key">用户 ID (User ID)</td>
            <td class="param-val mono-text">{{ detail.user_id }}</td>
          </tr>
          <tr>
            <td class="param-key">会话 ID (Session ID)</td>
            <td class="param-val mono-text">{{ detail.session_id || '0 (临时调用)' }}</td>
          </tr>
          <tr>
            <td class="param-key">供应商 (Provider)</td>
            <td class="param-val">{{ detail.provider || '—' }}</td>
          </tr>
          <tr>
            <td class="param-key">模型名称 (Model)</td>
            <td class="param-val mono-text">{{ detail.model || '—' }}</td>
          </tr>
          <tr>
            <td class="param-key">状态 (Status)</td>
            <td class="param-val">{{ detail.status }}</td>
          </tr>
          <tr>
            <td class="param-key">调用时间 (Created At)</td>
            <td class="param-val mono-text">{{ formatDateTime(detail.created_at) }}</td>
          </tr>
          <tr>
            <td class="param-key">总耗时 (Latency)</td>
            <td class="param-val mono-text">{{ detail.latency_ms }} ms</td>
          </tr>
          <tr>
            <td class="param-key">首字耗时 (First Token TTFT)</td>
            <td class="param-val mono-text">{{ detail.first_token_ms }} ms</td>
          </tr>
          <tr>
            <td class="param-key">生成速率 (Tokens/sec)</td>
            <td class="param-val mono-text">
              {{ Number(detail.tokens_per_sec || 0).toFixed(2) }} tok/s
            </td>
          </tr>
          <tr>
            <td class="param-key">Prompt Tokens</td>
            <td class="param-val mono-text">{{ detail.prompt_tokens }}</td>
          </tr>
          <tr>
            <td class="param-key">Completion Tokens</td>
            <td class="param-val mono-text">{{ detail.completion_tokens }}</td>
          </tr>
          <tr>
            <td class="param-key">Total Tokens</td>
            <td class="param-val mono-text">{{ detail.total_tokens }}</td>
          </tr>
          <tr>
            <td class="param-key">预估成本 (Estimated Cost)</td>
            <td class="param-val mono-text">{{ formattedCost(detail.cost_usd) }} USD</td>
          </tr>
          <tr>
            <td class="param-key">采样温度 (Temperature)</td>
            <td class="param-val mono-text">{{ detail.temperature ?? '—' }}</td>
          </tr>
          <tr>
            <td class="param-key">Top P</td>
            <td class="param-val mono-text">{{ detail.top_p ?? '—' }}</td>
          </tr>
          <tr>
            <td class="param-key">Max Tokens</td>
            <td class="param-val mono-text">{{ detail.max_tokens ?? '—' }}</td>
          </tr>
          <tr v-if="detail.metadata">
            <td class="param-key">扩展元数据 (Metadata)</td>
            <td class="param-val mono-text">{{ detail.metadata }}</td>
          </tr>
        </tbody>
      </table>
    </div>
  </div>
</template>

<script setup lang="ts">
import { Icon } from '@iconify/vue'
import type { AiTraceDetail } from '@/api/ai-trace'

defineProps<{
  activeTab: string
  detail: AiTraceDetail
  formattedJson: string
  formatDateTime: (s?: string) => string
  formattedCost: (val?: number) => string
}>()

const emit = defineEmits<{
  copy: [text: string, label: string]
}>()
</script>

<style scoped>
.pane {
  display: flex;
  flex-direction: column;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 10px;
  overflow: hidden;
  height: 100%;
  min-height: 0;
}

.pane-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 10px 14px;
  background: var(--mf-surface-muted);
  border-bottom: 1px solid var(--mf-border);
  flex-shrink: 0;
  gap: 8px;
}

.pane-title {
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 13px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.pane-icon {
  font-size: 15px;
}

.pane-action-btn {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 4px 8px;
  background: var(--mf-surface);
  border: 1px solid var(--mf-border);
  border-radius: 6px;
  font-size: 11px;
  color: var(--mf-text-main);
  cursor: pointer;
  transition: all 0.15s ease;
}
.pane-action-btn:hover {
  border-color: var(--mf-primary);
  color: var(--mf-primary);
}
.pane-action-btn.primary {
  background: var(--mf-primary-light, rgba(59, 130, 246, 0.1));
  border-color: var(--mf-primary);
  color: var(--mf-primary);
}

.pane-body {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  padding: 14px;
}

.mono-text {
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
}

.raw-json-pane,
.params-pane {
  height: 100%;
}
.json-scroll {
  background: var(--mf-background);
}
.json-code {
  margin: 0;
  font-size: 12px;
  line-height: 1.5;
  color: var(--mf-text-main);
}

.params-scroll {
  background: var(--mf-background);
}
.params-table {
  width: 100%;
  border-collapse: collapse;
}
.params-table td {
  padding: 10px 14px;
  border-bottom: 1px solid var(--mf-border);
  font-size: 13px;
}
.param-key {
  width: 220px;
  color: var(--mf-text-muted);
  font-weight: 500;
}
.param-val {
  color: var(--mf-text-main);
}
</style>
