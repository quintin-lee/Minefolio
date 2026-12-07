<template>
  <div class="panels-scroll-wrapper">
    <el-row :gutter="20">
      <el-col :xs="24">
        <div class="panel-container">
          <div class="panel-header">
            <h3>标签列表</h3>
            <span class="panel-header-meta">共 {{ tagTotal }} 个标签</span>
          </div>
          <div class="panel-body-scroll is-table-body">
            <el-table
              :data="tags"
              row-key="id"
              height="100%"
              class="premium-table"
              header-cell-class-name="premium-header"
            >
              <el-table-column label="标签" min-width="160">
                <template #default="{ row }">
                  <span class="tag-name-cell">
                    <i class="tag-color-dot" :style="{ background: row.color || '#cbd5e1' }" />
                    <el-tag
                      :color="row.color || '#64748b'"
                      effect="dark"
                      size="small"
                      class="tag-preview"
                      >{{ row.name }}</el-tag
                    >
                  </span>
                </template>
              </el-table-column>
              <el-table-column prop="color" label="颜色值" width="120">
                <template #default="{ row }">
                  <span class="text-muted">{{ row.color || '-' }}</span>
                </template>
              </el-table-column>
              <el-table-column
                prop="created_at"
                label="创建时间"
                min-width="180"
                show-overflow-tooltip
              >
                <template #default="{ row }">
                  <span class="text-muted">{{ row.created_at || '-' }}</span>
                </template>
              </el-table-column>
              <el-table-column label="操作" width="120" align="center" fixed="right">
                <template #default="{ row }">
                  <div class="action-buttons">
                    <el-button link type="primary" @click="openTagDialog(row as Tag)"
                      >编辑</el-button
                    >
                    <el-button link type="danger" @click="deleteTag(row as Tag)">删除</el-button>
                  </div>
                </template>
              </el-table-column>
              <template #empty>
                <EmptyState
                  compact
                  icon="ph:tag-duotone"
                  title="暂无标签数据"
                  description="创建标签用于精细化标记日常开销或投资交易"
                />
              </template>
            </el-table>
          </div>
          <div v-if="tagTotal > 0" class="table-pagination">
            <el-pagination
              v-model:current-page="tagPage"
              v-model:page-size="tagPageSize"
              :total="tagTotal"
              :page-sizes="[20, 50, 100]"
              layout="total, sizes, prev, pager, next"
              background
              size="small"
              @current-change="loadTags"
              @size-change="handleTagPageSizeChange"
            />
          </div>
        </div>
      </el-col>
    </el-row>
  </div>

  <el-dialog
    v-model="tagDialogVisible"
    :title="tagEditingId ? '编辑标签' : '新增标签'"
    width="440px"
    class="premium-dialog"
    :show-close="false"
    destroy-on-close
  >
    <el-form
      ref="tagFormRef"
      :model="tagForm"
      :rules="tagRules"
      label-width="80px"
      class="premium-form"
    >
      <el-form-item label="标签名称" prop="name">
        <el-input v-model="tagForm.name" placeholder="输入标签名称" maxlength="128" />
      </el-form-item>
      <el-form-item label="标签颜色">
        <div class="tag-color-field">
          <el-color-picker v-model="tagForm.color" />
          <span class="tag-color-value text-muted">{{ tagForm.color || '默认灰色' }}</span>
        </div>
      </el-form-item>
    </el-form>
    <template #footer>
      <div class="dialog-footer">
        <el-button class="cancel-btn" @click="tagDialogVisible = false">取消</el-button>
        <el-button type="primary" class="save-btn" :loading="tagSaving" @click="submitTag"
          >保存标签</el-button
        >
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { onActivated, onMounted, reactive, ref } from 'vue'
import { ElMessage, ElMessageBox, type FormInstance } from 'element-plus'
import EmptyState from '@/components/EmptyState.vue'
import { tagsApi } from '@/api/tags'
import { extractErrorMessage } from '@/utils/error-i18n'
import type { PageResult, Tag } from '@/types'

const tags = ref<Tag[]>([])
const tagTotal = ref(0)
const tagPage = ref(1)
const tagPageSize = ref(20)
const tagDialogVisible = ref(false)
const tagEditingId = ref<number | null>(null)
const tagSaving = ref(false)
const tagFormRef = ref<FormInstance>()
const tagForm = reactive({ name: '', color: '#c8a46b' })
const tagRules = {
  name: [{ required: true, message: '请填写标签名称', trigger: 'blur' }],
}

async function loadTags() {
  try {
    const res = (await tagsApi.list({
      page: tagPage.value,
      page_size: tagPageSize.value,
    })) as PageResult<Tag> | Tag[]
    const list: Tag[] = Array.isArray(res) ? res : Array.isArray(res?.list) ? res.list : []
    const total = Array.isArray(res)
      ? res.length
      : typeof res?.total === 'number'
        ? res.total
        : list.length
    tags.value = list
    tagTotal.value = total
    const maxPage = Math.max(1, Math.ceil(total / tagPageSize.value))
    if (tagPage.value > maxPage) {
      tagPage.value = maxPage
      await loadTags()
    }
  } catch (err) {
    console.error('[Categories] loadTags failed:', err)
    ElMessage.error('加载标签失败')
  }
}

function handleTagPageSizeChange() {
  tagPage.value = 1
  loadTags()
}

function openTagDialog(tag?: Tag | null) {
  tagEditingId.value = tag?.id ?? null
  tagForm.name = tag?.name ?? ''
  tagForm.color = /^#[0-9a-fA-F]{6}$/.test(tag?.color || '') ? (tag!.color as string) : '#c8a46b'
  tagDialogVisible.value = true
}

async function submitTag() {
  if (tagSaving.value) return
  if (!tagFormRef.value) return
  await tagFormRef.value.validate(async (valid: boolean) => {
    if (!valid || tagSaving.value) return
    tagSaving.value = true
    try {
      const name = tagForm.name.trim()
      const color = /^#[0-9a-fA-F]{6}$/.test(tagForm.color || '') ? tagForm.color : '#666666'
      const data = { name, color }
      if (tagEditingId.value) await tagsApi.update(tagEditingId.value, data)
      else await tagsApi.create(data)
      ElMessage.success('保存成功')
      tagDialogVisible.value = false
      await loadTags()
    } catch (err: unknown) {
      ElMessage.error(extractErrorMessage(err, '保存标签失败'))
    } finally {
      tagSaving.value = false
    }
  })
}

async function deleteTag(tag: Tag) {
  try {
    await ElMessageBox.confirm(`删除标签「${tag.name}」？关联收支记录会同时解除该标签。`, '提示', {
      type: 'warning',
    })
  } catch {
    return
  }
  try {
    await tagsApi.delete(tag.id)
    ElMessage.success('删除成功')
    await loadTags()
  } catch (err: unknown) {
    ElMessage.error(extractErrorMessage(err, '删除标签失败'))
  }
}

onMounted(() => {
  loadTags()
})

onActivated(() => {
  loadTags()
})

defineExpose({
  openTagDialog,
  loadTags,
})
</script>

<style scoped>
.panels-scroll-wrapper {
  flex: 1;
  min-height: 0;
  overflow: hidden;
  display: flex;
  flex-direction: column;
}
.panels-scroll-wrapper > .el-row {
  flex: 1;
  min-height: 0;
  align-items: stretch;
}
.panels-scroll-wrapper .el-col {
  height: 100%;
  display: flex;
  flex-direction: column;
  min-height: 0;
}

.panel-container {
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 20px 24px;
  border: 1px solid var(--mf-border);
  box-shadow: var(--mf-shadow-sm);
  height: 100%;
  display: flex;
  flex-direction: column;
  overflow: hidden;
}

.panel-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 16px;
  padding-bottom: 12px;
  border-bottom: 1px solid var(--mf-border);
}
.panel-header h3 {
  margin: 0;
  font-size: 16px;
  font-weight: 600;
  color: var(--mf-text-main);
}
.panel-header-meta {
  font-size: 12px;
  color: var(--mf-text-muted);
}

.panel-body-scroll {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  overflow-x: hidden;
}
.panel-body-scroll.is-table-body {
  overflow: hidden;
  display: flex;
  flex-direction: column;
}

.tag-name-cell {
  display: inline-flex;
  align-items: center;
  gap: 8px;
}
.tag-color-dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  flex-shrink: 0;
}
.tag-preview {
  border: none;
  font-weight: 500;
}
.tag-color-field {
  display: flex;
  align-items: center;
  gap: 10px;
}
.tag-color-value {
  font-size: 12px;
  font-family: monospace;
}

.table-pagination {
  flex-shrink: 0;
  display: flex;
  justify-content: flex-end;
  padding-top: 12px;
  margin-top: 8px;
  border-top: 1px solid var(--mf-border);
}

.text-muted {
  color: var(--mf-text-muted);
}
.action-buttons {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 6px;
}

.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 12px;
}
</style>
