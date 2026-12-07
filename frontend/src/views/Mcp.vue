<template>
  <div class="mcp-page">
    <!-- Header Banner -->
    <PageHeader :subtitle="t('viewsAi.mcp.subtitle')">
      <template #actions>
        <el-button plain @click="$router.push('/skills')">
          <Icon icon="ph:magic-wand-duotone" class="btn-icon" />
          {{ t('viewsAi.mcp.skillsBtn') }}
        </el-button>

        <el-button plain :loading="pingingAll" @click="handlePingAll">
          <Icon icon="ph:broadcast-duotone" class="btn-icon" />
          {{ t('viewsAi.mcp.pingAllBtn') }}
        </el-button>

        <el-button type="primary" @click="openCreate">
          <Icon icon="ph:plus-bold" class="btn-icon" />
          {{ t('viewsAi.mcp.createBtn') }}
        </el-button>
      </template>
    </PageHeader>

    <!-- Filter & Stats Toolbar -->
    <div class="toolbar-card">
      <div class="search-filter-wrap">
        <el-input
          v-model="searchQuery"
          :placeholder="t('viewsAi.mcp.searchPlaceholder')"
          clearable
          class="search-input"
        >
          <template #prefix>
            <Icon icon="ph:magnifying-glass" class="search-icon" />
          </template>
        </el-input>

        <el-radio-group v-model="selectedTransport" size="default" class="transport-filter">
          <el-radio-button value="all">{{ t('viewsAi.mcp.transportAll') }}</el-radio-button>
          <el-radio-button value="stdio">{{ t('viewsAi.mcp.transportStdio') }}</el-radio-button>
          <el-radio-button value="http">{{ t('viewsAi.mcp.transportHttp') }}</el-radio-button>
        </el-radio-group>
      </div>

      <div class="toggle-stats-wrap">
        <el-checkbox v-model="enabledOnly">
          {{ t('viewsAi.mcp.enabledOnlyCheckbox') }}
        </el-checkbox>

        <div class="stats-pills">
          <span class="pill-item">
            {{ t('viewsAi.mcp.totalPrefix') }} <b>{{ total }}</b>
            {{ t('viewsAi.mcp.totalSuffix') }}
          </span>
          <span class="pill-divider">·</span>
          <span class="pill-item success">
            {{ t('viewsAi.mcp.enabledPrefix') }} <b>{{ enabledCount }}</b>
          </span>
          <span class="pill-divider">·</span>
          <span class="pill-item warning">
            {{ t('viewsAi.mcp.toolsPrefix') }} <b>{{ totalToolsCount }}</b>
            {{ t('viewsAi.mcp.toolsSuffix') }}
          </span>
        </div>
      </div>
    </div>

    <!-- MCP Services Gallery -->
    <div v-loading="loading && filteredServers.length > 0" class="mcp-grid-container">
      <div class="grid-scroll-area">
        <CardGridSkeleton
          v-if="loading && filteredServers.length === 0"
          variant="grid"
          :count="6"
        />
        <div v-else-if="filteredServers.length > 0" class="mcp-grid">
          <McpCard
            v-for="server in filteredServers"
            :key="server.id"
            :server="server"
            :tools="serverToolsMap[server.id]"
            :testing="testingIds.has(server.id)"
            :refreshing="refreshingIds.has(server.id)"
            @edit="handleEdit"
            @delete="handleDelete"
            @toggle="handleToggle"
            @test="handleTest"
            @refresh="handleRefresh"
            @view-tools="handleViewTools"
          />
        </div>

        <EmptyState
          v-else-if="!loading"
          icon="ph:plugs-connected-duotone"
          :title="t('viewsAi.mcp.emptyTitle')"
          :description="t('viewsAi.mcp.emptyDesc')"
        >
          <el-button type="primary" plain @click="openCreate">{{
            t('viewsAi.mcp.createFirstBtn')
          }}</el-button>
        </EmptyState>
      </div>

      <div v-if="total > 0" class="pagination-bar">
        <el-pagination
          v-model:current-page="page"
          v-model:page-size="pageSize"
          :total="total"
          :page-sizes="[10, 20, 50]"
          layout="total, sizes, prev, pager, next"
          background
          size="small"
          @current-change="loadServers"
          @size-change="handleSizeChange"
        />
      </div>
    </div>

    <!-- Dialogs & Drawer -->
    <McpDialog ref="dialogRef" @saved="loadServers" />
    <McpToolsDrawer ref="toolsDrawerRef" />
  </div>
</template>

<script setup lang="ts">
import { ref, reactive, computed, onMounted, onUnmounted } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { Icon } from '@iconify/vue'
import type { McpServer, McpServerTool } from '@/types'
import {
  listMcpServers,
  getMcpServerTools,
  deleteMcpServer,
  testMcpServer,
  refreshMcpServer,
} from '@/api/ai-mcp'
import PageHeader from '@/components/PageHeader.vue'
import EmptyState from '@/components/EmptyState.vue'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'
import McpCard from '@/components/mcp/McpCard.vue'
import McpDialog from '@/components/mcp/McpDialog.vue'
import McpToolsDrawer from '@/components/mcp/McpToolsDrawer.vue'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()

const loading = ref(false)
const pingingAll = ref(false)
const deletingId = ref<number | null>(null)
const servers = ref<McpServer[]>([])
const page = ref(1)
const pageSize = ref(20)
const total = ref(0)
let loadServersReqSeq = 0
let isUnmounted = false
const pageAbortCtrl = new AbortController()
let loadServersAbortCtrl: AbortController | null = null

onUnmounted(() => {
  isUnmounted = true
  loadServersReqSeq++
  loadServersAbortCtrl?.abort()
  loadServersAbortCtrl = null
  pageAbortCtrl.abort()
})
const serverToolsMap = reactive<Record<number, McpServerTool[]>>({})
const testingIds = reactive(new Set<number>())
const refreshingIds = reactive(new Set<number>())

const searchQuery = ref('')
const selectedTransport = ref('all')
const enabledOnly = ref(false)

const dialogRef = ref<InstanceType<typeof McpDialog>>()
const toolsDrawerRef = ref<InstanceType<typeof McpToolsDrawer>>()

const enabledCount = computed(() => {
  return servers.value.filter((s) => Number(s.enabled) === 1).length
})

const totalToolsCount = computed(() => {
  return servers.value.reduce((sum, s) => sum + (s.tool_count || 0), 0)
})

const filteredServers = computed(() => {
  return servers.value.filter((s) => {
    if (enabledOnly.value && Number(s.enabled) !== 1) {
      return false
    }
    if (selectedTransport.value !== 'all' && s.transport !== selectedTransport.value) {
      return false
    }
    if (searchQuery.value.trim()) {
      const q = searchQuery.value.trim().toLowerCase()
      const matchName = s.name.toLowerCase().includes(q)
      const matchTarget = (s.command || s.url || '').toLowerCase().includes(q)
      const tools = serverToolsMap[s.id] || []
      const matchTools = tools.some(
        (tool) =>
          tool.tool_name.toLowerCase().includes(q) ||
          (tool.description || '').toLowerCase().includes(q),
      )
      if (!matchName && !matchTarget && !matchTools) {
        return false
      }
    }
    return true
  })
})

async function loadServers() {
  const reqId = ++loadServersReqSeq
  loadServersAbortCtrl?.abort()
  loadServersAbortCtrl = new AbortController()
  const signal = loadServersAbortCtrl.signal
  try {
    loading.value = true
    const res = await listMcpServers({ page: page.value, page_size: pageSize.value }, { signal })
    if (isUnmounted || reqId !== loadServersReqSeq) return
    servers.value = (res.list || []).map((s) => ({
      ...s,
      id: Number(s.id),
      enabled: Number(s.enabled) === 1 ? 1 : 0,
    }))
    total.value = res.total ?? servers.value.length
    // Load tools previews in background
    for (const s of servers.value) {
      getMcpServerTools(s.id, { signal })
        .then((tools) => {
          if (!isUnmounted && reqId === loadServersReqSeq) {
            serverToolsMap[s.id] = tools
          }
        })
        .catch(() => {
          // Silent catch for background tools pre-fetch
        })
    }
  } catch (err: unknown) {
    if (isUnmounted || reqId !== loadServersReqSeq || signal.aborted) return
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(e?.response?.data?.message || e?.message || t('viewsAi.mcp.loadFailed'))
  } finally {
    if (!isUnmounted && reqId === loadServersReqSeq) {
      loading.value = false
    }
  }
}

function handleSizeChange() {
  page.value = 1
  loadServers()
}

function openCreate() {
  dialogRef.value?.openCreate()
}

function handleEdit(server: McpServer) {
  dialogRef.value?.openEdit(server)
}

function handleViewTools(server: McpServer) {
  toolsDrawerRef.value?.open(server)
}

function handleToggle(server: McpServer, enabled: boolean) {
  const target = servers.value.find((s) => s.id === server.id)
  if (target) {
    target.enabled = enabled ? 1 : 0
  }
}

async function handleTest(server: McpServer) {
  if (testingIds.has(server.id)) return
  testingIds.add(server.id)
  try {
    const res = await testMcpServer(server.id, { signal: pageAbortCtrl.signal })
    if (isUnmounted || pageAbortCtrl.signal.aborted) return
    if (res.success || res.status === 'ok') {
      const count = res.tool_count ?? res.tools?.length ?? 0
      ElMessage.success(t('viewsAi.mcp.pingSuccess', { count }))
      await loadServers()
    } else {
      ElMessage.warning(res.message || t('viewsAi.mcp.pingWarning'))
    }
  } catch (err: unknown) {
    if (isUnmounted || pageAbortCtrl.signal.aborted) return
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(e?.response?.data?.message || e?.message || t('viewsAi.mcp.pingFailed'))
  } finally {
    if (!isUnmounted) {
      testingIds.delete(server.id)
    }
  }
}

async function handleRefresh(server: McpServer) {
  if (refreshingIds.has(server.id)) return
  refreshingIds.add(server.id)
  try {
    const res = await refreshMcpServer(server.id, { signal: pageAbortCtrl.signal })
    if (isUnmounted || pageAbortCtrl.signal.aborted) return
    ElMessage.success(t('viewsAi.mcp.refreshSuccess', { count: res.tool_count || 0 }))
    await loadServers()
  } catch (err: unknown) {
    if (isUnmounted || pageAbortCtrl.signal.aborted) return
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(e?.response?.data?.message || e?.message || t('viewsAi.mcp.refreshFailed'))
  } finally {
    if (!isUnmounted) {
      refreshingIds.delete(server.id)
    }
  }
}

async function handlePingAll() {
  if (pingingAll.value) return
  if (servers.value.length === 0) {
    ElMessage.info(t('viewsAi.mcp.noServersConfigured'))
    return
  }
  pingingAll.value = true
  let successCount = 0
  try {
    for (const s of servers.value) {
      if (isUnmounted || pageAbortCtrl.signal.aborted) return
      try {
        const res = await testMcpServer(s.id, { signal: pageAbortCtrl.signal })
        if (res.success || res.status === 'ok') successCount++
      } catch {
        // continue pinging
      }
    }
    if (isUnmounted || pageAbortCtrl.signal.aborted) return
    ElMessage.success(
      t('viewsAi.mcp.pingAllSummary', { success: successCount, total: servers.value.length }),
    )
    await loadServers()
  } finally {
    if (!isUnmounted) {
      pingingAll.value = false
    }
  }
}

async function handleDelete(server: McpServer) {
  if (deletingId.value === server.id) return
  try {
    await ElMessageBox.confirm(
      t('viewsAi.mcp.deleteConfirmMessage', { name: server.name }),
      t('viewsAi.mcp.deleteConfirmTitle'),
      {
        confirmButtonText: t('viewsAi.mcp.deleteConfirmBtn'),
        cancelButtonText: t('viewsAi.mcp.cancelBtn'),
        type: 'warning',
      },
    )
  } catch {
    return
  }
  deletingId.value = server.id
  try {
    await deleteMcpServer(server.id)
    ElMessage.success(t('viewsAi.mcp.deleteSuccess'))
    await loadServers()
  } catch (err: unknown) {
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(e?.response?.data?.message || e?.message || t('viewsAi.mcp.deleteFailed'))
  } finally {
    deletingId.value = null
  }
}

onMounted(() => {
  loadServers()
})
</script>

<style scoped>
.mcp-page {
  height: 100%;
  min-height: 0;
  overflow: hidden;
  display: flex;
  flex-direction: column;
  gap: 16px;
  padding: 0;
}

.btn-icon {
  margin-right: 4px;
  font-size: 15px;
}

.toolbar-card {
  flex-shrink: 0;
  background: var(--el-bg-color);
  border: 1px solid var(--el-border-color-lighter);
  border-radius: 12px;
  padding: 14px 18px;
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 14px;
}

.search-filter-wrap {
  display: flex;
  align-items: center;
  gap: 12px;
  flex-wrap: wrap;
  flex: 1;
}

.search-input {
  width: 260px;
}

.search-icon {
  font-size: 16px;
  color: var(--el-text-color-placeholder);
}

.transport-filter :deep(.el-radio-button__inner) {
  font-size: 13px;
}

.toggle-stats-wrap {
  display: flex;
  align-items: center;
  gap: 18px;
  flex-wrap: wrap;
}

.stats-pills {
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 13px;
  color: var(--el-text-color-regular);
}

.pill-item b {
  font-family: var(--font-mono, monospace);
  color: var(--el-text-color-primary);
}

.pill-item.success b {
  color: var(--mf-success);
}

.pill-item.warning b {
  color: var(--mf-warning);
}

.pill-divider {
  color: var(--el-text-color-placeholder);
}

.mcp-grid-container {
  flex: 1;
  min-height: 0;
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

.grid-scroll-area {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  padding-right: 4px;
}

.mcp-grid {
  display: grid;
  grid-template-columns: repeat(auto-fill, minmax(min(320px, 100%), 1fr));
  gap: 16px;
}

.pagination-bar {
  flex-shrink: 0;
  display: flex;
  justify-content: flex-end;
  margin-top: 16px;
}

.empty-state {
  padding: 60px 0;
  background: var(--el-bg-color);
  border: 1px dashed var(--el-border-color);
  border-radius: 12px;
}

@media (max-width: 768px) {
  .mcp-page {
    height: auto;
    min-height: 100%;
    overflow: visible;
    padding: 0 0 16px 0;
  }
  .mcp-grid-container {
    flex: none;
    overflow: visible;
  }
  .grid-scroll-area {
    overflow: visible;
    padding-right: 0;
  }
}
</style>
