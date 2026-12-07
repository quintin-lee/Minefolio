<template>
  <div class="skills-page">
    <!-- Header Banner -->
    <PageHeader :subtitle="t('viewsAi.skills.subtitle')">
      <template #actions>
        <el-button plain @click="$router.push('/mcp')">
          <Icon icon="ph:plugs-connected-duotone" class="btn-icon" />
          {{ t('viewsAi.skills.mcpBtn') }}
        </el-button>

        <el-button plain :loading="resetting" @click="handleResetDefaults">
          <Icon icon="ph:arrow-counter-clockwise-duotone" class="btn-icon" />
          {{ t('viewsAi.skills.resetBtn') }}
        </el-button>

        <el-button plain @click="openImport">
          <Icon icon="ph:file-arrow-up-duotone" class="btn-icon" />
          {{ t('viewsAi.skills.importBtn') }}
        </el-button>

        <el-button type="primary" @click="openCreate">
          <Icon icon="ph:plus-bold" class="btn-icon" />
          {{ t('viewsAi.skills.createBtn') }}
        </el-button>
      </template>
    </PageHeader>

    <!-- Filter & Stats Toolbar -->
    <div class="toolbar-card">
      <div class="search-filter-wrap">
        <el-input
          v-model="searchQuery"
          :placeholder="t('viewsAi.skills.searchPlaceholder')"
          clearable
          class="search-input"
        >
          <template #prefix>
            <Icon icon="ph:magnifying-glass" class="search-icon" />
          </template>
        </el-input>

        <el-radio-group v-model="selectedCategory" size="default" class="category-filter">
          <el-radio-button value="all">{{ t('viewsAi.skills.catAll') }}</el-radio-button>
          <el-radio-button value="finance">{{ t('viewsAi.skills.catFinance') }}</el-radio-button>
          <el-radio-button value="investment">{{
            t('viewsAi.skills.catInvestment')
          }}</el-radio-button>
          <el-radio-button value="expense">{{ t('viewsAi.skills.catExpense') }}</el-radio-button>
          <el-radio-button value="tax">{{ t('viewsAi.skills.catTax') }}</el-radio-button>
          <el-radio-button value="risk">{{ t('viewsAi.skills.catRisk') }}</el-radio-button>
        </el-radio-group>
      </div>

      <div class="toggle-stats-wrap">
        <el-checkbox v-model="enabledOnly">
          {{ t('viewsAi.skills.enabledOnlyCheckbox') }}
        </el-checkbox>

        <div class="stats-pills">
          <span class="pill-item">
            {{ t('viewsAi.skills.totalPrefix') }} <b>{{ total }}</b>
            {{ t('viewsAi.skills.totalSuffix') }}
          </span>
          <span class="pill-divider">·</span>
          <span class="pill-item success">
            {{ t('viewsAi.skills.enabledPrefix') }} <b>{{ enabledCount }}</b>
          </span>
          <span class="pill-divider">·</span>
          <span class="pill-item warning">
            {{ t('viewsAi.skills.localScriptsPrefix') }} <b>{{ l3Count }}</b>
          </span>
        </div>
      </div>
    </div>

    <!-- Skills Gallery -->
    <div v-loading="loading && filteredSkills.length > 0" class="skills-grid-container">
      <div class="grid-scroll-area">
        <CardGridSkeleton v-if="loading && filteredSkills.length === 0" variant="grid" :count="6" />
        <div v-else-if="filteredSkills.length > 0" class="skills-grid">
          <SkillCard
            v-for="skill in filteredSkills"
            :key="skill.id"
            :skill="skill"
            @edit="handleEdit"
            @delete="handleDelete"
            @toggle="handleToggle"
            @test="handleTest"
            @export="handleExport"
          />
        </div>

        <EmptyState
          v-else-if="!loading"
          icon="ph:sparkle-duotone"
          :title="t('viewsAi.skills.emptyTitle')"
          :description="t('viewsAi.skills.emptyDesc')"
        >
          <el-button type="primary" plain @click="openCreate">{{
            t('viewsAi.skills.createFirstBtn')
          }}</el-button>
          <el-button plain @click="handleResetDefaults">{{
            t('viewsAi.skills.restoreDefaultsBtn')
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
          @current-change="loadSkills"
          @size-change="handleSizeChange"
        />
      </div>
    </div>

    <!-- Dialogs -->
    <SkillDialog ref="dialogRef" @saved="loadSkills" />
    <SkillImportDialog ref="importDialogRef" @imported="loadSkills" />
  </div>
</template>

<script setup lang="ts">
import { ref, computed, watch, onMounted, onUnmounted } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { Icon } from '@iconify/vue'
import type { AiSkill } from '@/types'
import { listSkills, deleteSkill, exportSkillMarkdown, resetDefaultSkills } from '@/api/skills'
import PageHeader from '@/components/PageHeader.vue'
import EmptyState from '@/components/EmptyState.vue'
import CardGridSkeleton from '@/components/CardGridSkeleton.vue'
import SkillCard from '@/components/skills/SkillCard.vue'
import SkillDialog from '@/components/skills/SkillDialog.vue'
import SkillImportDialog from '@/components/skills/SkillImportDialog.vue'
import { useI18n } from '@/composables/useI18n'

const { t } = useI18n()

const loading = ref(false)
const resetting = ref(false)
const deletingId = ref<number | null>(null)
const skills = ref<AiSkill[]>([])
const page = ref(1)
const pageSize = ref(20)
const total = ref(0)
let loadSkillsReqSeq = 0
let isUnmounted = false

onUnmounted(() => {
  isUnmounted = true
  loadSkillsReqSeq++
})

const searchQuery = ref('')
const selectedCategory = ref('all')
const enabledOnly = ref(false)

const dialogRef = ref<InstanceType<typeof SkillDialog>>()
const importDialogRef = ref<InstanceType<typeof SkillImportDialog>>()

const enabledCount = computed(() => {
  return skills.value.filter((s) => Number(s.enabled) === 1).length
})

const l3Count = computed(() => {
  return skills.value.filter((s) => !!(s.exec_path && s.exec_path.trim().length > 0)).length
})

const filteredSkills = computed(() => {
  return skills.value.filter((s) => {
    if (enabledOnly.value && Number(s.enabled) !== 1) {
      return false
    }
    if (selectedCategory.value !== 'all' && s.category !== selectedCategory.value) {
      return false
    }
    if (searchQuery.value.trim()) {
      const q = searchQuery.value.trim().toLowerCase()
      const matchName = s.name.toLowerCase().includes(q)
      const matchDesc = (s.description || '').toLowerCase().includes(q)
      const matchTags = (s.tags || '').toLowerCase().includes(q)
      if (!matchName && !matchDesc && !matchTags) {
        return false
      }
    }
    return true
  })
})

async function loadSkills() {
  const reqId = ++loadSkillsReqSeq
  try {
    loading.value = true
    const res = await listSkills({
      category: selectedCategory.value !== 'all' ? selectedCategory.value : undefined,
      enabled_only: enabledOnly.value ? 1 : undefined,
      page: page.value,
      page_size: pageSize.value,
    })
    if (isUnmounted || reqId !== loadSkillsReqSeq) return
    skills.value = (res.list || []).map((s) => ({
      ...s,
      id: Number(s.id),
      enabled: Number(s.enabled) === 1 ? 1 : 0,
    }))
    total.value = res.total ?? skills.value.length
  } catch (err: unknown) {
    if (isUnmounted || reqId !== loadSkillsReqSeq) return
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(e?.response?.data?.message || e?.message || t('viewsAi.skills.loadFailed'))
  } finally {
    if (!isUnmounted && reqId === loadSkillsReqSeq) {
      loading.value = false
    }
  }
}

function handleSizeChange() {
  page.value = 1
  loadSkills()
}

watch([selectedCategory, enabledOnly], () => {
  page.value = 1
  loadSkills()
})

function openCreate() {
  dialogRef.value?.openCreate()
}

function openImport() {
  importDialogRef.value?.open()
}

function handleEdit(skill: AiSkill) {
  dialogRef.value?.openEdit(skill)
}

function handleTest(skill: AiSkill) {
  dialogRef.value?.openEdit(skill, 'test')
}

function handleToggle(skill: AiSkill, enabled: boolean) {
  const target = skills.value.find((s) => s.id === skill.id)
  if (target) {
    target.enabled = enabled ? 1 : 0
  }
}

async function handleDelete(skill: AiSkill) {
  if (deletingId.value === skill.id) return
  try {
    await ElMessageBox.confirm(
      t('viewsAi.skills.deleteConfirmMessage', { name: skill.name }),
      t('viewsAi.skills.deleteConfirmTitle'),
      {
        confirmButtonText: t('viewsAi.skills.deleteConfirmBtn'),
        cancelButtonText: t('viewsAi.skills.cancelBtn'),
        type: 'warning',
      },
    )
  } catch {
    return
  }
  deletingId.value = skill.id
  try {
    await deleteSkill(skill.id)
    ElMessage.success(t('viewsAi.skills.deleteSuccess'))
    await loadSkills()
  } catch (err: unknown) {
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(e?.response?.data?.message || e?.message || t('viewsAi.skills.deleteFailed'))
  } finally {
    deletingId.value = null
  }
}

async function handleExport(skill: AiSkill) {
  try {
    const content = await exportSkillMarkdown(skill.id)
    if (!content) {
      ElMessage.warning(t('viewsAi.skills.exportEmptyWarning'))
      return
    }

    const blob = new Blob([content], { type: 'text/markdown;charset=utf-8' })
    const url = URL.createObjectURL(blob)
    const a = document.createElement('a')
    a.href = url
    a.download = `${skill.name}.SKILL.md`
    document.body.appendChild(a)
    a.click()
    document.body.removeChild(a)
    URL.revokeObjectURL(url)
    ElMessage.success(t('viewsAi.skills.exportSuccess', { name: skill.name }))
  } catch (err: unknown) {
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(e?.response?.data?.message || e?.message || t('viewsAi.skills.exportFailed'))
  }
}

async function handleResetDefaults() {
  try {
    await ElMessageBox.confirm(
      t('viewsAi.skills.resetConfirmMessage'),
      t('viewsAi.skills.resetConfirmTitle'),
      {
        confirmButtonText: t('viewsAi.skills.resetConfirmBtn'),
        cancelButtonText: t('viewsAi.skills.cancelBtn'),
        type: 'info',
      },
    )
  } catch {
    return
  }
  resetting.value = true
  try {
    await resetDefaultSkills()
    if (isUnmounted) return
    ElMessage.success(t('viewsAi.skills.resetSuccess'))
    await loadSkills()
  } catch (err: unknown) {
    if (isUnmounted) return
    const e = err as { response?: { data?: { message?: string } }; message?: string }
    ElMessage.error(e?.response?.data?.message || e?.message || t('viewsAi.skills.resetFailed'))
  } finally {
    if (!isUnmounted) {
      resetting.value = false
    }
  }
}

onMounted(() => {
  loadSkills()
})
</script>

<style scoped>
.skills-page {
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

.category-filter {
  flex-wrap: wrap;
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

.pill-divider {
  color: var(--el-text-color-placeholder);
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

.skills-grid-container {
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

.skills-grid {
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
  .skills-page {
    height: auto;
    min-height: 100%;
    overflow: visible;
    padding: 0 0 16px 0;
  }
  .skills-grid-container {
    flex: none;
    overflow: visible;
  }
  .grid-scroll-area {
    overflow: visible;
    padding-right: 0;
  }
}
</style>
