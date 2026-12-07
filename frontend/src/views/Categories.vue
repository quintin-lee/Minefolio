<template>
  <div class="categories-page">
    <PageHeader>
      <template #extra>
        <el-radio-group v-model="section" @change="onSectionChange">
          <el-radio-button value="categories">{{
            t('viewsCore.categoriesPage.tabCategories')
          }}</el-radio-button>
          <el-radio-button value="tags">{{
            t('viewsCore.categoriesPage.tabTags')
          }}</el-radio-button>
        </el-radio-group>
      </template>
      <template #actions>
        <el-button
          type="primary"
          class="action-btn"
          @click="section === 'tags' ? tagSectionRef?.openTagDialog(null) : openDialog(null)"
        >
          <el-icon><Plus /></el-icon>
          {{
            section === 'tags' ? t('viewsCore.categoriesPage.addTag') : t('categories.addCategory')
          }}
        </el-button>
      </template>
    </PageHeader>

    <template v-if="section === 'categories'">
      <div class="tab-filter-container">
        <el-radio-group v-model="activeTab" class="category-tabs">
          <el-radio-button value="all">{{
            t('viewsCore.categoriesPage.allCategories')
          }}</el-radio-button>
          <el-radio-button value="asset">{{
            t('viewsCore.categoriesPage.assetCat')
          }}</el-radio-button>
          <el-radio-button value="expense">{{
            t('viewsCore.categoriesPage.expenseCat')
          }}</el-radio-button>
          <el-radio-button value="income">{{
            t('viewsCore.categoriesPage.incomeCat')
          }}</el-radio-button>
          <el-radio-button value="transaction">{{
            t('viewsCore.categoriesPage.txCat')
          }}</el-radio-button>
        </el-radio-group>
      </div>

      <div class="panels-scroll-wrapper">
        <el-row :gutter="20">
          <el-col :xs="24" :md="8" :lg="7">
            <div class="panel-container tree-panel-container">
              <div class="panel-header panel-header-with-search">
                <h3>{{ t('viewsCore.categoriesPage.treeTitle') }}</h3>
                <el-input
                  v-model="keyword"
                  :placeholder="t('viewsCore.categoriesPage.searchPlaceholder')"
                  prefix-icon="Search"
                  clearable
                  class="search-input"
                  size="small"
                />
              </div>
              <div class="panel-body-scroll">
                <div
                  v-if="debouncedKeyword.trim() && filteredFlatCategories.length === 0"
                  class="tree-empty"
                >
                  {{ t('viewsCore.categoriesPage.treeEmpty') }}
                </div>
                <el-tree
                  v-show="!(debouncedKeyword.trim() && filteredFlatCategories.length === 0)"
                  ref="treeRef"
                  :data="tabTreeData"
                  :props="{ label: 'name', children: 'children' }"
                  :filter-node-method="filterTreeNode"
                  node-key="id"
                  class="premium-tree"
                  :expand-on-click-node="false"
                  @node-click="onNodeClick"
                >
                  <template #default="{ node, data }">
                    <div class="tree-node-wrapper">
                      <div class="tree-node-content">
                        <span class="node-icon">{{
                          (data as Category).icon || defaultCategoryIcon(data as Category)
                        }}</span>
                        <span class="node-label">{{ node.label }}</span>
                        <span :class="['mini-type-pill', `pill-${data.type || 'asset'}`]">
                          {{ categoryTypeLabel(data.type) }}
                        </span>
                      </div>
                      <div class="tree-actions">
                        <el-button
                          link
                          size="small"
                          type="primary"
                          @click.stop="openDialog(data)"
                          >{{ t('common.edit') }}</el-button
                        >
                        <el-button
                          link
                          size="small"
                          type="danger"
                          @click.stop="handleDelete(data)"
                          >{{ t('common.delete') }}</el-button
                        >
                      </div>
                    </div>
                  </template>
                </el-tree>
              </div>
            </div>
          </el-col>
          <el-col :xs="24" :md="16" :lg="17">
            <div class="panel-container">
              <div class="panel-header">
                <h3>{{ t('viewsCore.categoriesPage.listTitle') }}</h3>
                <span class="panel-header-meta">{{
                  t('viewsCore.categoriesPage.pageMeta', {
                    count: filteredFlatCategories.length,
                    total: totalRoots,
                  })
                }}</span>
              </div>
              <div class="panel-body-scroll is-table-body">
                <el-table
                  :data="filteredFlatCategories"
                  row-key="id"
                  height="100%"
                  :tree-props="{
                    children: '__no_tree_children__',
                    hasChildren: '__no_tree_has_children__',
                  }"
                  class="premium-table"
                  header-cell-class-name="premium-header"
                  :row-class-name="rowClassName"
                  @row-click="onRowClick"
                >
                  <el-table-column
                    prop="name"
                    :label="t('common.name')"
                    min-width="116"
                    show-overflow-tooltip
                  >
                    <template #default="{ row }">
                      <span class="cat-name-cell">
                        <span class="cat-icon">{{
                          (row as Category).icon || defaultCategoryIcon(row as Category)
                        }}</span>
                        {{ row.name }}
                      </span>
                    </template>
                  </el-table-column>
                  <el-table-column
                    prop="type"
                    :label="t('viewsCore.categoriesPage.typeGroup')"
                    width="86"
                  >
                    <template #default="{ row }">
                      <span :class="['type-pill', `pill-${row.type || 'asset'}`]">
                        {{ categoryTypeLabel(row.type) }}
                      </span>
                    </template>
                  </el-table-column>
                  <el-table-column
                    :label="t('categories.parentCategory')"
                    min-width="92"
                    show-overflow-tooltip
                  >
                    <template #default="{ row }">
                      <span class="text-muted">{{ getParentName(row.parent_id) }}</span>
                    </template>
                  </el-table-column>
                  <el-table-column
                    prop="asset_type"
                    :label="t('viewsCore.categoriesPage.assetSubtype')"
                    width="102"
                    show-overflow-tooltip
                  >
                    <template #default="{ row }">
                      <div v-if="row.type === 'asset'" class="type-cell">
                        <span :class="['status-dot', row.asset_type]"></span>
                        {{ assetTypeLabel(row.asset_type) }}
                      </div>
                      <span v-else class="text-muted">-</span>
                    </template>
                  </el-table-column>
                  <el-table-column
                    prop="currency"
                    :label="t('common.currency')"
                    width="68"
                    align="center"
                  >
                    <template #default="{ row }">
                      <span class="currency-pill">{{ row.currency }}</span>
                    </template>
                  </el-table-column>
                  <el-table-column
                    :label="t('common.action')"
                    width="106"
                    align="center"
                    fixed="right"
                  >
                    <template #default="{ row }">
                      <div class="action-buttons">
                        <el-button link type="primary" @click="openDialog(asCategory(row))">{{
                          t('common.edit')
                        }}</el-button>
                        <el-button link type="danger" @click="handleDelete(asCategory(row))">{{
                          t('common.delete')
                        }}</el-button>
                      </div>
                    </template>
                  </el-table-column>
                  <template #empty>
                    <EmptyState
                      compact
                      icon="ph:folders-duotone"
                      :title="t('viewsCore.categoriesPage.emptyTitle')"
                      :description="t('viewsCore.categoriesPage.emptyDesc')"
                    />
                  </template>
                </el-table>
              </div>
              <div v-if="totalRoots > 0" class="table-pagination">
                <el-pagination
                  v-model:current-page="currentPage"
                  v-model:page-size="pageSize"
                  :total="totalRoots"
                  :page-sizes="[20, 50, 100]"
                  layout="total, sizes, prev, pager, next"
                  background
                  size="small"
                  @current-change="loadPageCategories"
                  @size-change="handlePageSizeChange"
                />
              </div>
            </div>
          </el-col>
        </el-row>
      </div>
    </template>

    <TagManagerSection v-else ref="tagSectionRef" />

    <CategoryEditDialog
      v-model:visible="dialogVisible"
      :editing-id="editingId"
      :saving="saving"
      :form="form"
      :rules="rules"
      :icon-options="iconOptions"
      :asset-types="assetTypes"
      :parent-options="parentOptions"
      @update-field="updateFormField"
      @form-type-change="onFormTypeChange"
      @parent-change="onParentChange"
      @submit="submitCategoryForm"
    />
  </div>
</template>

<script setup lang="ts">
import { nextTick, ref } from 'vue'
import type { ElTree } from 'element-plus'
import PageHeader from '@/components/PageHeader.vue'
import EmptyState from '@/components/EmptyState.vue'
import TagManagerSection from '@/components/categories/TagManagerSection.vue'
import CategoryEditDialog from '@/components/categories/CategoryEditDialog.vue'
import { assetTypeLabel, categoryTypeLabel, defaultCategoryIcon } from '@/utils/category-icons'
import { useCategoriesPage } from '@/composables/useCategoriesPage'
import type { Category } from '@/types'
import { useI18n } from '@/composables/useI18n'

defineOptions({ name: 'Categories' })

const { t } = useI18n()
const asCategory = (row: unknown): Category => row as Category

const treeRef = ref<InstanceType<typeof ElTree> | null>(null)
const tagSectionRef = ref<InstanceType<typeof TagManagerSection> | null>(null)

const {
  section,
  activeTab,
  keyword,
  debouncedKeyword,
  currentPage,
  pageSize,
  totalRoots,
  dialogVisible,
  editingId,
  saving,
  form,
  rules,
  assetTypes,
  iconOptions,
  tabTreeData,
  filteredFlatCategories,
  parentOptions,
  filterTreeNode,
  loadPageCategories,
  handlePageSizeChange,
  onNodeClick,
  rowClassName,
  onRowClick,
  getParentName,
  onFormTypeChange,
  updateFormField,
  openDialog,
  onParentChange,
  submitCategoryForm,
  handleDelete,
} = useCategoriesPage({ treeRef })

function onSectionChange() {
  if (section.value === 'tags') {
    nextTick(() => tagSectionRef.value?.loadTags())
  }
}
</script>

<style scoped>
.categories-page {
  padding-bottom: 0;
  background-color: var(--mf-background);
  height: 100%;
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

.categories-page > .page-header {
  flex-shrink: 0;
  margin-bottom: 16px;
}

.categories-page > .tab-filter-container {
  flex-shrink: 0;
}

.panels-scroll-wrapper {
  flex: 1;
  min-height: 0;
  overflow: hidden;
  margin: 0 -12px;
  padding: 0 12px;
}

.panels-scroll-wrapper > .el-row,
.panels-scroll-wrapper .el-col {
  height: 100%;
}

.panel-container {
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 16px;
  box-shadow: var(--mf-shadow-sm);
  border: 1px solid var(--mf-border);
  box-sizing: border-box;
  height: 100%;
  min-height: 0;
  display: flex;
  flex-direction: column;
}

.tree-panel-container {
  min-height: 0;
}

@media (max-width: 992px) {
  .categories-page {
    height: auto;
    min-height: 100%;
    overflow: visible;
  }
  .panels-scroll-wrapper {
    flex: none;
    overflow: visible;
  }
  .panels-scroll-wrapper > .el-row,
  .panels-scroll-wrapper .el-col {
    height: auto;
  }
  .panel-container {
    height: auto;
  }
  .tree-panel-container {
    margin-bottom: 20px;
  }
  .tree-panel-container .panel-body-scroll {
    max-height: 280px;
    overflow-y: auto;
  }
  .panel-body-scroll.is-table-body {
    overflow: visible;
  }
  .panel-body-scroll :deep(.el-table) {
    height: auto;
  }
}

.action-btn {
  border-radius: var(--mf-radius-md);
  font-weight: 500;
  padding: 10px 20px;
  box-shadow: 0 4px 6px -1px rgba(var(--mf-primary-rgb), 0.2);
  transition: all 0.2s ease;
}

.action-btn:hover {
  transform: translateY(-1px);
  box-shadow: 0 6px 8px -1px rgba(var(--mf-primary-rgb), 0.3);
}

.tab-filter-container {
  margin-bottom: 20px;
}

.category-tabs {
  display: inline-flex;
  flex-wrap: wrap;
  gap: 8px;
}

.category-tabs :deep(.el-radio-button__inner) {
  border-radius: var(--mf-radius-md) !important;
  border: 1px solid var(--mf-border);
  box-shadow: none !important;
  padding: 8px 18px;
  font-weight: 500;
}

.category-tabs :deep(.el-radio-button.is-active .el-radio-button__inner) {
  background: linear-gradient(135deg, var(--mf-primary), var(--mf-accent)) !important;
  border-color: var(--mf-primary) !important;
  color: var(--mf-on-primary) !important;
  font-weight: 600;
}

.type-pill,
.mini-type-pill,
.currency-pill {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  border-radius: 6px;
  font-weight: 600;
  white-space: nowrap;
  border: 1px solid transparent;
}

.type-pill {
  font-size: 12px;
  line-height: 18px;
  padding: 2px 8px;
}

.mini-type-pill {
  border-radius: 4px;
  font-size: 10px;
  padding: 0 5px;
  height: 18px;
  line-height: 16px;
  margin-left: 4px;
}

.pill-asset {
  color: var(--el-color-info);
  background-color: var(--el-color-info-light-9);
  border-color: var(--el-color-info-light-8);
}

.pill-expense {
  color: var(--el-color-success);
  background-color: var(--el-color-success-light-9);
  border-color: var(--el-color-success-light-8);
}

.pill-income {
  color: var(--el-color-danger);
  background-color: var(--el-color-danger-light-9);
  border-color: var(--el-color-danger-light-8);
}

.pill-transaction {
  color: var(--el-color-warning);
  background-color: var(--el-color-warning-light-9);
  border-color: var(--el-color-warning-light-8);
}

.currency-pill {
  font-size: 12px;
  line-height: 18px;
  padding: 2px 8px;
  letter-spacing: 0.5px;
  color: var(--mf-text-muted);
  background-color: transparent;
  border-color: var(--mf-border);
}

.table-pagination {
  flex-shrink: 0;
  display: flex;
  justify-content: flex-end;
  padding-top: 14px;
  margin-top: 8px;
  border-top: 1px solid var(--mf-border);
}

.panel-header {
  margin-bottom: 20px;
  flex-shrink: 0;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
}

.panel-header h3 {
  margin: 0;
  font-size: 16px;
  font-weight: 600;
  color: var(--mf-text-main);
  white-space: nowrap;
}

.panel-header-meta {
  font-size: 12px;
  color: var(--mf-text-muted);
  white-space: nowrap;
}

.panel-header-with-search {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
}

.search-input {
  flex: 1 1 auto;
  width: 180px;
  min-width: 90px;
  max-width: 180px;
}

.tree-empty {
  padding: 40px 0;
  text-align: center;
  color: var(--mf-text-placeholder);
  font-size: 13px;
}

.panel-body-scroll {
  flex: 1;
  overflow-y: auto;
  overflow-x: hidden;
  min-height: 0;
}

.panel-body-scroll.is-table-body {
  overflow: hidden;
  display: flex;
  flex-direction: column;
}

.premium-tree {
  background: transparent;
  --el-tree-node-hover-bg-color: var(--mf-surface-muted);
}

[data-theme='light'] .premium-tree {
  color: var(--mf-text-main);
}
[data-theme='light'] .premium-tree .el-tree-node__content:hover {
  background: var(--mf-surface-muted);
}
[data-theme='light'] .premium-tree .tree-node-content,
[data-theme='light'] .premium-tree .tree-actions {
  color: var(--mf-text-main);
}
[data-theme='light'] .premium-tree .el-input__wrapper,
[data-theme='light'] .premium-tree .el-input__inner {
  color: var(--mf-text-main);
  background: var(--mf-surface-card);
}

.panel-body-scroll :deep(.el-tree) {
  padding-bottom: 8px;
}

:deep(.premium-tree .el-tree-node__content) {
  height: 40px;
  border-radius: var(--mf-radius-md);
  margin-bottom: 4px;
  transition: background-color 0.15s ease;
}

.tree-node-wrapper {
  display: flex;
  align-items: center;
  justify-content: space-between;
  width: 100%;
  min-width: 0;
  padding-right: 8px;
}

.tree-node-content {
  display: flex;
  align-items: center;
  gap: 8px;
  min-width: 0;
  flex: 1;
  overflow: hidden;
}

.node-icon {
  color: var(--mf-text-muted);
  font-size: 14px;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 22px;
  flex-shrink: 0;
}

.node-icon.folder {
  font-size: 14px;
}

.node-label {
  font-weight: 500;
  color: var(--mf-text-main);
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.cat-name-cell {
  display: flex;
  align-items: center;
  gap: 6px;
}

.cat-icon {
  font-size: 15px;
  flex-shrink: 0;
}

.tree-actions {
  opacity: 0;
  transition: opacity 0.2s ease;
  display: flex;
  gap: 4px;
}

:deep(.premium-tree .el-tree-node__content:hover) .tree-actions,
:deep(.premium-tree .el-tree-node__content:focus-within) .tree-actions {
  opacity: 1;
}

.premium-table {
  --el-table-border-color: transparent;
  --el-table-header-bg-color: var(--mf-primary-light);
}

.panel-body-scroll :deep(.el-table) {
  height: 100%;
}

.panel-body-scroll.is-table-body :deep(.el-table) {
  flex: 1;
  min-height: 0;
}

.panel-body-scroll :deep(.el-table__body-wrapper) {
  overflow-y: auto !important;
}

:deep(.premium-header th) {
  background-color: var(--mf-primary-light) !important;
  color: var(--mf-text-muted) !important;
  font-weight: 600;
  text-transform: uppercase;
  font-size: 12px;
  letter-spacing: 0.5px;
  padding: 12px 0;
  border-bottom: 1px solid var(--mf-border) !important;
}

:deep(.premium-row) {
  transition: background-color 0.15s ease;
}

:deep(.premium-row td) {
  border-bottom: 1px solid var(--mf-border);
  padding: 16px 0;
  color: var(--mf-text-main);
}

:deep(.premium-row:hover > td) {
  background-color: var(--mf-primary-light) !important;
}

:deep(.el-table__row.row-selected td) {
  background-color: var(--mf-primary-light) !important;
}

.text-muted {
  color: var(--mf-text-muted);
}

.type-cell {
  display: flex;
  align-items: center;
  gap: 8px;
}

.status-dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  background-color: var(--mf-primary-light);
}

.status-dot.cash {
  background-color: var(--mf-success);
}
.status-dot.stock {
  background-color: var(--mf-primary);
}
.status-dot.fund {
  background-color: var(--mf-accent);
}
.status-dot.crypto {
  background-color: var(--mf-warning);
}
.status-dot.loan {
  background-color: var(--mf-danger);
}
.status-dot.credit_card {
  background-color: var(--mf-danger);
}

[data-theme='dark'] .status-dot.cash,
[data-theme='dark'] .status-dot.stock,
[data-theme='dark'] .status-dot.fund,
[data-theme='dark'] .status-dot.crypto,
[data-theme='dark'] .status-dot.loan,
[data-theme='dark'] .status-dot.credit_card {
  box-shadow: none;
}

.action-buttons {
  display: flex;
  gap: 8px;
  justify-content: center;
  white-space: nowrap;
}
</style>
