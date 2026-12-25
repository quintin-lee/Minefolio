<template>
  <div class="category-manage-mobile">
    <div class="page-header">
      <button
        type="button"
        class="back-btn"
        :aria-label="t('viewsMobileCore.categoryManage.backAriaLabel')"
        @click="router.back()"
      >
        <Icon icon="ph:arrow-left-bold" />
      </button>
      <h2>{{ t('viewsMobileCore.categoryManage.title') }}</h2>
    </div>

    <div class="segmented">
      <button :class="{ active: tab === 'categories' }" @click="tab = 'categories'">
        {{ t('viewsMobileCore.categoryManage.tabCategories') }}
      </button>
      <button :class="{ active: tab === 'tags' }" @click="tab = 'tags'">
        {{ t('viewsMobileCore.categoryManage.tabTags') }}
      </button>
    </div>

    <template v-if="tab === 'categories'">
      <el-button type="primary" plain class="add-btn" @click="openCategory()">{{
        t('viewsMobileCore.categoryManage.addCategoryBtn')
      }}</el-button>
      <EmptyState
        v-if="categories.length === 0"
        compact
        icon="ph:folders-duotone"
        :title="t('viewsMobileCore.categoryManage.emptyCategories')"
      />
      <div
        v-for="c in categories"
        :key="c.id"
        class="manage-row"
        :style="{ paddingLeft: `${c.parent_id ? 24 : 12}px` }"
      >
        <span class="row-main"
          >{{ c.name
          }}<small v-if="c.parent_id">
            · {{ t('viewsMobileCore.categoryManage.subCategorySuffix') }}</small
          ></span
        >
        <span class="row-actions">
          <el-button text type="primary" @click="openCategory(c)">{{
            t('viewsMobileCore.categoryManage.editBtn')
          }}</el-button>
          <el-button text type="danger" @click="removeCategory(c)">{{
            t('viewsMobileCore.categoryManage.deleteBtn')
          }}</el-button>
        </span>
      </div>
      <div v-if="catTotal > catPageSize" class="mobile-pager">
        <el-button :disabled="catPage <= 1" @click="changeCatPage(catPage - 1)">{{
          t('viewsMobileCore.categoryManage.prevPageBtn')
        }}</el-button>
        <span class="pager-info">{{
          t('viewsMobileCore.categoryManage.pagerInfo', {
            page: catPage,
            pages: Math.max(1, Math.ceil(catTotal / catPageSize)),
            total: catTotal,
          })
        }}</span>
        <el-button
          :disabled="catPage * catPageSize >= catTotal"
          @click="changeCatPage(catPage + 1)"
          >{{ t('viewsMobileCore.categoryManage.nextPageBtn') }}</el-button
        >
      </div>
    </template>

    <template v-else>
      <el-button type="primary" plain class="add-btn" @click="openTag()">{{
        t('viewsMobileCore.categoryManage.addTagBtn')
      }}</el-button>
      <EmptyState
        v-if="tags.length === 0"
        compact
        icon="ph:tag-duotone"
        :title="t('viewsMobileCore.categoryManage.emptyTags')"
      />
      <div v-for="tag in tags" :key="tag.id" class="manage-row">
        <span class="row-main"
          ><i class="dot" :style="{ background: tag.color || '#888' }" />{{ tag.name }}</span
        >
        <span class="row-actions">
          <el-button text type="primary" @click="openTag(tag)">{{
            t('viewsMobileCore.categoryManage.editBtn')
          }}</el-button>
          <el-button text type="danger" @click="removeTag(tag)">{{
            t('viewsMobileCore.categoryManage.deleteBtn')
          }}</el-button>
        </span>
      </div>
      <div v-if="tagTotal > tagPageSize" class="mobile-pager">
        <el-button :disabled="tagPage <= 1" @click="changeTagPage(tagPage - 1)">{{
          t('viewsMobileCore.categoryManage.prevPageBtn')
        }}</el-button>
        <span class="pager-info">{{
          t('viewsMobileCore.categoryManage.pagerInfo', {
            page: tagPage,
            pages: Math.max(1, Math.ceil(tagTotal / tagPageSize)),
            total: tagTotal,
          })
        }}</span>
        <el-button
          :disabled="tagPage * tagPageSize >= tagTotal"
          @click="changeTagPage(tagPage + 1)"
          >{{ t('viewsMobileCore.categoryManage.nextPageBtn') }}</el-button
        >
      </div>
    </template>

    <CategorySheet
      v-model="categorySheet"
      :record="editingCategory"
      :categories="allCategories.length ? allCategories : categories"
      @saved="onCategorySaved"
    />
    <TagSheet v-model="tagSheet" :record="editingTag" @saved="load" />
  </div>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { useRouter } from 'vue-router'
import { Icon } from '@iconify/vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { query, rowsFrom, run, persist } from '@/db/local'
import { categoriesApi } from '@/api/categories'
import { tagsApi } from '@/api/tags'
import { useCategoryStore } from '@/stores/category'
import { useLedgerStore } from '@/stores/ledger'
import { offlineApi } from '@/utils/offline-http'
import { extractErrorMessage } from '@/utils/error-i18n'
import EmptyState from '@/components/EmptyState.vue'
import CategorySheet from '@/components/mobile/CategorySheet.vue'
import TagSheet from '@/components/mobile/TagSheet.vue'
import { fetchAllPages } from '@/utils/pagination'
import { useI18n } from '@/composables/useI18n'
import type { Category, PageResult, Tag } from '@/types'

const { t } = useI18n()
const router = useRouter()
const categoryStore = useCategoryStore()
const ledgerStore = useLedgerStore()
const tab = ref<'categories' | 'tags'>('categories')
const categories = ref<Category[]>([])
const allCategories = ref<Category[]>([])
const tags = ref<Tag[]>([])
const catPage = ref(1)
const catPageSize = 20
const catTotal = ref(0)
const tagPage = ref(1)
const tagPageSize = 20
const tagTotal = ref(0)
const categorySheet = ref(false)
const tagSheet = ref(false)
const editingCategory = ref<Category | null>(null)
const editingTag = ref<Tag | null>(null)

function flattenCategories(list: Category[]): Category[] {
  const out: Category[] = []
  const seen = new Set<number>()
  const walk = (nodes: Category[]) => {
    for (const node of nodes) {
      const id = Number(node.id)
      if (!seen.has(id)) {
        seen.add(id)
        out.push(node)
      }
      if (Array.isArray(node.children) && node.children.length > 0) {
        walk(node.children)
      }
    }
  }
  walk(list)
  return out
}

async function loadCategories() {
  try {
    const res: PageResult<Category> | Category[] = await categoriesApi.list({
      page: catPage.value,
      page_size: catPageSize,
    })
    const rawList: Category[] = Array.isArray(res) ? res : Array.isArray(res?.list) ? res.list : []
    const total = Array.isArray(res)
      ? res.length
      : typeof res?.total === 'number'
        ? res.total
        : rawList.length
    categories.value = flattenCategories(rawList)
    catTotal.value = total
    if (total <= rawList.length && catPage.value === 1) {
      allCategories.value = categories.value
    } else if (allCategories.value.length === 0) {
      fetchAllPages((p, ps) => categoriesApi.list({ page: p, page_size: ps }))
        .then((all) => {
          allCategories.value = flattenCategories(all)
        })
        .catch(() => {})
    }
  } catch {
    try {
      const currentLedgerId = ledgerStore.currentLedgerId || 0
      const localCats = rowsFrom(
        query(
          'SELECT * FROM categories WHERE __deleted = 0 AND (ledger_id = ? OR ledger_id = 0 OR ledger_id IS NULL) ORDER BY sort_order ASC, id ASC',
          [currentLedgerId],
        ),
      ) as unknown as Category[]
      allCategories.value = localCats
      catTotal.value = localCats.length
      const start = (catPage.value - 1) * catPageSize
      categories.value = localCats.slice(start, start + catPageSize)
    } catch {
      categories.value = []
    }
  }
}

async function loadTags() {
  try {
    const res: PageResult<Tag> | Tag[] = await tagsApi.list({
      page: tagPage.value,
      page_size: tagPageSize,
    })
    const list: Tag[] = Array.isArray(res) ? res : Array.isArray(res?.list) ? res.list : []
    const total = Array.isArray(res)
      ? res.length
      : typeof res?.total === 'number'
        ? res.total
        : list.length
    tags.value = list
    tagTotal.value = total
  } catch {
    try {
      const localTags = rowsFrom(
        query('SELECT * FROM tags WHERE __deleted = 0 ORDER BY id ASC'),
      ) as unknown as Tag[]
      tagTotal.value = localTags.length
      const start = (tagPage.value - 1) * tagPageSize
      tags.value = localTags.slice(start, start + tagPageSize)
    } catch {
      tags.value = []
    }
  }
}

function changeCatPage(nextPage: number) {
  catPage.value = nextPage
  loadCategories()
}

function changeTagPage(nextPage: number) {
  tagPage.value = nextPage
  loadTags()
}

async function load() {
  await Promise.all([loadCategories(), loadTags()])
}

async function onCategorySaved() {
  categoryStore.invalidate()
  await load()
}

function openCategory(record: Category | null = null) {
  editingCategory.value = record
  categorySheet.value = true
}
function openTag(record: Tag | null = null) {
  editingTag.value = record
  tagSheet.value = true
}

async function removeCategory(c: Category) {
  try {
    await ElMessageBox.confirm(
      t('viewsMobileCore.categoryManage.deleteCategoryConfirm', { name: c.name }),
      t('viewsMobileCore.categoryManage.deleteConfirmTitle'),
      { type: 'warning' },
    )
    await offlineApi.delete(`/categories/${c.id}`)
    categoryStore.invalidate()
    await load()
  } catch (err: unknown) {
    if (err !== 'cancel' && err !== 'close')
      ElMessage.error(extractErrorMessage(err, t('viewsMobileCore.categoryManage.deleteFailed')))
  }
}

async function removeTag(tag: Tag) {
  try {
    await ElMessageBox.confirm(
      t('viewsMobileCore.categoryManage.deleteTagConfirm', { name: tag.name }),
      t('viewsMobileCore.categoryManage.deleteConfirmTitle'),
      { type: 'warning' },
    )
    await offlineApi.delete(`/tags/${tag.id}`)
    try {
      run('UPDATE expense_tags SET __deleted = 1 WHERE tag_id = ?', [tag.id])
      persist()
    } catch {
      // localDb 不可用或未初始化时忽略本地级联更新
    }
    await load()
  } catch (err: unknown) {
    if (err !== 'cancel' && err !== 'close')
      ElMessage.error(extractErrorMessage(err, t('viewsMobileCore.categoryManage.deleteFailed')))
  }
}

onMounted(load)
</script>

<style scoped>
.category-manage-mobile {
  padding: 12px;
}
.category-manage-mobile .page-header {
  display: flex;
  align-items: center;
  justify-content: flex-start;
  gap: 10px;
  margin-bottom: 12px;
}
.page-header h2 {
  font-family: var(--mf-font-serif);
  font-size: 20px;
  font-weight: 600;
  margin: 0;
}
.back-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 38px;
  height: 38px;
  border-radius: 10px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface);
  color: var(--mf-text-main);
  cursor: pointer;
  flex-shrink: 0;
}
.segmented {
  display: flex;
  gap: 8px;
  margin-bottom: 12px;
}
.segmented button {
  flex: 1;
  padding: 8px;
  border: 1px solid var(--mf-border);
  border-radius: 8px;
  background: transparent;
  color: var(--mf-text-regular);
}
.segmented button.active {
  color: var(--mf-primary);
  border-color: var(--mf-primary);
}
.add-btn {
  width: 100%;
  margin-bottom: 12px;
}
.manage-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 10px 12px;
  border-bottom: 1px solid var(--mf-border);
}
.row-main {
  display: flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
  font-size: 13px;
}
.row-main small {
  color: var(--mf-text-secondary);
}
.row-actions {
  display: flex;
  flex-shrink: 0;
}
.dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  display: inline-block;
}
.mobile-pager {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 12px;
  padding: 12px 0;
}
.pager-info {
  font-size: 12px;
  color: var(--mf-text-muted);
}
</style>
