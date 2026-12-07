<template>
  <div class="panel-container">
    <div class="panel-header">
      <h3>{{ t('settings.changePassword') }}</h3>
    </div>
    <el-form
      ref="formRef"
      :model="form"
      :rules="rules"
      label-width="120px"
      :label-position="labelPosition"
      class="premium-form"
      @keyup.enter="submit"
    >
      <el-form-item :label="t('settings.oldPassword')" prop="old_password">
        <el-input
          v-model="form.old_password"
          type="password"
          show-password
          :placeholder="t('settings.oldPassword')"
        />
      </el-form-item>
      <el-form-item :label="t('settings.newPassword')" prop="new_password">
        <el-input
          v-model="form.new_password"
          type="password"
          show-password
          :placeholder="t('settings.newPassword')"
        />
      </el-form-item>
      <el-form-item :label="t('settings.confirmPassword')" prop="confirmPassword">
        <el-input
          v-model="form.confirmPassword"
          type="password"
          show-password
          :placeholder="t('settings.confirmPassword')"
        />
      </el-form-item>
      <el-form-item>
        <el-button type="primary" class="action-btn" :loading="loading" @click="submit">
          {{ t('settings.savePassword') }}
        </el-button>
      </el-form-item>
    </el-form>
  </div>
</template>

<script setup lang="ts">
import { ref, reactive } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { useAuthStore } from '@/stores/auth'
import { extractErrorMessage } from '@/utils/error-i18n'
import { t } from '@/utils/locale'
import { useResponsiveFormLabel } from '@/composables/useResponsiveFormLabel'
import type { FormInstance, FormRules } from 'element-plus'

const { labelPosition } = useResponsiveFormLabel()

const router = useRouter()
const auth = useAuthStore()
const loading = ref(false)
const formRef = ref<FormInstance>()

const form = reactive({
  old_password: '',
  new_password: '',
  confirmPassword: '',
})

const validateConfirm = (_rule: unknown, value: string, callback: (err?: Error) => void) => {
  if (value !== form.new_password) {
    callback(new Error(t('settings.passwordMismatch')))
  } else {
    callback()
  }
}

const rules: FormRules = {
  old_password: [{ required: true, message: t('settings.oldPassword'), trigger: 'blur' }],
  new_password: [
    { required: true, message: t('settings.newPassword'), trigger: 'blur' },
    { min: 6, message: t('settings.passwordMin'), trigger: 'blur' },
  ],
  confirmPassword: [
    { required: true, message: t('settings.confirmPassword'), trigger: 'blur' },
    { validator: validateConfirm, trigger: 'blur' },
  ],
}

async function submit() {
  if (!formRef.value || loading.value) return
  await formRef.value.validate(async (valid: boolean) => {
    if (!valid || loading.value) return
    try {
      loading.value = true
      await auth.changePassword(form.old_password, form.new_password)
      ElMessage.success(t('settings.passwordSuccess'))
      form.old_password = ''
      form.new_password = ''
      form.confirmPassword = ''
      await router.replace('/login')
    } catch (err: unknown) {
      const hasResponse =
        err !== null &&
        typeof err === 'object' &&
        'response' in err &&
        Boolean((err as { response?: unknown }).response)
      if (!hasResponse) {
        ElMessage.error(extractErrorMessage(err, t('settings.passwordFailed')))
      }
    } finally {
      loading.value = false
    }
  })
}
</script>
