import { describe, it, expect, vi, beforeEach } from 'vitest'
import { mount, flushPromises } from '@vue/test-utils'
import { createPinia, setActivePinia } from 'pinia'
import LoginMobile from '@/views-mobile/LoginMobile.vue'
import { setServerUrl, resetServerUrl } from '@/utils/http'
import { save2FaTempSession } from '@/utils/two-factor'

const authApiMocks = vi.hoisted(() => ({
  getOAuthProviders: vi.fn().mockResolvedValue({ providers: [] }),
  login: vi.fn(),
  register: vi.fn(),
}))

const biometricMocks = vi.hoisted(() => ({
  isBiometricLoginEnabled: vi.fn(() => false),
  checkBiometricSupport: vi.fn(async () => ({ isAvailable: true, biometryType: 3, reason: '' })),
  getBiometricUsername: vi.fn(() => 'alice'),
}))

const elMessageMocks = vi.hoisted(() => ({
  success: vi.fn(),
  warning: vi.fn(),
  error: vi.fn(),
  info: vi.fn(),
}))

// Mock router
vi.mock('vue-router', () => ({
  useRouter: () => ({
    push: vi.fn(),
    replace: vi.fn(),
  }),
}))

// Mock authApi
vi.mock('@/api/auth', () => ({
  authApi: authApiMocks,
}))

vi.mock('@/utils/biometric-auth', () => biometricMocks)

vi.mock('element-plus', async (importOriginal) => {
  const actual = await importOriginal<typeof import('element-plus')>()
  return {
    ...actual,
    ElMessage: elMessageMocks,
  }
})

describe('LoginMobile.vue', () => {
  beforeEach(() => {
    localStorage.clear()
    sessionStorage.clear()
    resetServerUrl()
    setActivePinia(createPinia())
    vi.clearAllMocks()
    authApiMocks.getOAuthProviders.mockResolvedValue({ providers: [] })
    biometricMocks.isBiometricLoginEnabled.mockReturnValue(false)
    biometricMocks.checkBiometricSupport.mockResolvedValue({
      isAvailable: true,
      biometryType: 3,
      reason: '',
    })
    biometricMocks.getBiometricUsername.mockReturnValue('alice')
  })

  it('renders brand header, server bar and login form', () => {
    const wrapper = mount(LoginMobile, {
      global: {
        stubs: {
          AppLogo: { template: '<div class="app-logo-stub" />' },
          ServerConfigDialog: { template: '<div class="server-config-dialog-stub" />' },
          'el-form': { template: '<form class="el-form"><slot /></form>' },
          'el-form-item': { template: '<div class="el-form-item"><slot /></div>' },
          'el-input': {
            props: ['modelValue'],
            template: '<input :value="modelValue" />',
          },
          'el-button': { template: '<button><slot /></button>' },
          'el-icon': { template: '<i><slot /></i>' },
          'el-tag': { template: '<span><slot /></span>' },
        },
      },
    })

    expect(wrapper.find('.brand-header').exists()).toBe(true)
    const serverBar = wrapper.find('.server-bar')
    expect(serverBar.exists()).toBe(true)
    expect(serverBar.text()).toContain('服务端：')
  })

  it('displays custom server address when configured', async () => {
    setServerUrl('http://192.168.1.99:8080')

    const wrapper = mount(LoginMobile, {
      global: {
        stubs: {
          AppLogo: { template: '<div class="app-logo-stub" />' },
          ServerConfigDialog: { template: '<div class="server-config-dialog-stub" />' },
          'el-form': { template: '<form class="el-form"><slot /></form>' },
          'el-form-item': { template: '<div class="el-form-item"><slot /></div>' },
          'el-input': { template: '<input />' },
          'el-button': { template: '<button><slot /></button>' },
          'el-icon': { template: '<i><slot /></i>' },
          'el-tag': { template: '<span><slot /></span>' },
        },
      },
    })

    const serverBar = wrapper.find('.server-bar')
    expect(serverBar.text()).toContain('http://192.168.1.99:8080')
  })

  it('switches to 2FA challenge when login requires 2fa', async () => {
    const { useAuthStore } = await import('@/stores/auth')
    const auth = useAuthStore()
    vi.spyOn(auth, 'login').mockResolvedValueOnce({
      require_2fa: true,
      temp_token: 'temp_token_123',
    })

    const wrapper = mount(LoginMobile, {
      global: {
        stubs: {
          AppLogo: { template: '<div class="app-logo-stub" />' },
          ServerConfigDialog: { template: '<div class="server-config-dialog-stub" />' },
          'el-form': { template: '<form class="el-form"><slot /></form>' },
          'el-form-item': { template: '<div class="el-form-item"><slot /></div>' },
          'el-input': {
            props: ['modelValue', 'size'],
            emits: ['update:modelValue'],
            template:
              '<input :value="modelValue" @input="$emit(\'update:modelValue\', $event.target.value)" />',
          },
          'el-button': {
            emits: ['click'],
            template: '<button @click="$emit(\'click\')"><slot /></button>',
          },
          'el-icon': { template: '<i><slot /></i>' },
          'el-tag': { template: '<span><slot /></span>' },
        },
      },
    })

    const inputs = wrapper.findAll('input')
    await inputs[0].setValue('admin')
    await inputs[1].setValue('password123')

    const submitBtn = wrapper.findAll('button').find((b) => b.text().includes('登录系统'))
    await submitBtn?.trigger('click')
    await flushPromises()

    expect(wrapper.find('.two-factor-mobile-box').exists()).toBe(true)
    expect(wrapper.text()).toContain('两步验证')
  })

  it('cleans whitespace and converts backup code case when submitting 2FA', async () => {
    const { useAuthStore } = await import('@/stores/auth')
    const auth = useAuthStore()
    const verifySpy = vi
      .spyOn(auth, 'verify2FaLogin')
      .mockResolvedValueOnce({ token: 'jwt_ok' } as any)

    sessionStorage.setItem('minefolio_2fa_temp_token', 'temp_token_456')

    const wrapper = mount(LoginMobile, {
      global: {
        stubs: {
          AppLogo: { template: '<div class="app-logo-stub" />' },
          ServerConfigDialog: { template: '<div class="server-config-dialog-stub" />' },
          'el-form': { template: '<form class="el-form"><slot /></form>' },
          'el-form-item': { template: '<div class="el-form-item"><slot /></div>' },
          'el-input': {
            props: ['modelValue', 'size'],
            emits: ['update:modelValue'],
            template:
              '<input :value="modelValue" @input="$emit(\'update:modelValue\', $event.target.value)" />',
          },
          'el-button': {
            emits: ['click'],
            template: '<button @click="$emit(\'click\')"><slot /></button>',
          },
          'el-icon': { template: '<i><slot /></i>' },
          'el-tag': { template: '<span><slot /></span>' },
        },
      },
    })
    await flushPromises()

    expect(wrapper.find('.two-factor-mobile-box').exists()).toBe(true)

    // 输入带空格与大写字母的动态码/备用码
    const codeInput = wrapper.find('input')
    await codeInput.setValue('  A1B2 - C3D4  ')

    const verifyBtn = wrapper.findAll('button').find((b) => b.text().includes('验证并登录'))
    await verifyBtn?.trigger('click')
    await flushPromises()

    expect(verifySpy).toHaveBeenCalledWith('temp_token_456', 'a1b2-c3d4')
    expect(sessionStorage.getItem('minefolio_2fa_temp_token')).toBeNull()
  })

  it('clears sessionStorage and returns to password form when clicking back', async () => {
    sessionStorage.setItem('minefolio_2fa_temp_token', 'temp_token_789')

    const wrapper = mount(LoginMobile, {
      global: {
        stubs: {
          AppLogo: { template: '<div class="app-logo-stub" />' },
          ServerConfigDialog: { template: '<div class="server-config-dialog-stub" />' },
          'el-form': { template: '<form class="el-form"><slot /></form>' },
          'el-form-item': { template: '<div class="el-form-item"><slot /></div>' },
          'el-input': {
            props: ['modelValue', 'size'],
            emits: ['update:modelValue'],
            template:
              '<input :value="modelValue" @input="$emit(\'update:modelValue\', $event.target.value)" />',
          },
          'el-button': {
            emits: ['click'],
            template: '<button @click="$emit(\'click\')"><slot /></button>',
          },
          'el-icon': { template: '<i><slot /></i>' },
          'el-tag': { template: '<span><slot /></span>' },
        },
      },
    })
    await flushPromises()

    expect(wrapper.find('.two-factor-mobile-box').exists()).toBe(true)

    const backBtn = wrapper.findAll('button').find((b) => b.text().includes('返回密码登录'))
    await backBtn?.trigger('click')
    await flushPromises()

    expect(wrapper.find('.two-factor-mobile-box').exists()).toBe(false)
    expect(sessionStorage.getItem('minefolio_2fa_temp_token')).toBeNull()
  })

  it('normalizes full-width digits and zero-width spaces when submitting 2FA', async () => {
    const { useAuthStore } = await import('@/stores/auth')
    const auth = useAuthStore()
    const verifySpy = vi
      .spyOn(auth, 'verify2FaLogin')
      .mockResolvedValueOnce({ token: 'jwt_fullwidth_ok' } as any)

    sessionStorage.setItem('minefolio_2fa_temp_token', 'temp_token_fullwidth')

    const wrapper = mount(LoginMobile, {
      global: {
        stubs: {
          AppLogo: { template: '<div class="app-logo-stub" />' },
          ServerConfigDialog: { template: '<div class="server-config-dialog-stub" />' },
          'el-form': { template: '<form class="el-form"><slot /></form>' },
          'el-form-item': { template: '<div class="el-form-item"><slot /></div>' },
          'el-input': {
            props: ['modelValue', 'size'],
            emits: ['update:modelValue'],
            template:
              '<input :value="modelValue" @input="$emit(\'update:modelValue\', $event.target.value)" />',
          },
          'el-button': {
            emits: ['click'],
            template: '<button @click="$emit(\'click\')"><slot /></button>',
          },
          'el-icon': { template: '<i><slot /></i>' },
          'el-tag': { template: '<span><slot /></span>' },
        },
      },
    })
    await flushPromises()

    expect(wrapper.find('.two-factor-mobile-box').exists()).toBe(true)

    // 输入全角数字 + 零宽空格 + 格式空格
    const codeInput = wrapper.find('input')
    await codeInput.setValue('　１２３\u200B４５６　')

    const verifyBtn = wrapper.findAll('button').find((b) => b.text().includes('验证并登录'))
    await verifyBtn?.trigger('click')
    await flushPromises()

    expect(verifySpy).toHaveBeenCalledWith('temp_token_fullwidth', '123456')
  })

  it('recovers 2FA session from localStorage even when sessionStorage was cleared', async () => {
    save2FaTempSession('temp_token_persistent_recover')
    sessionStorage.clear() // 模拟切出应用后 WebView 进程被干掉导致 sessionStorage 丢失

    const wrapper = mount(LoginMobile, {
      global: {
        stubs: {
          AppLogo: { template: '<div class="app-logo-stub" />' },
          ServerConfigDialog: { template: '<div class="server-config-dialog-stub" />' },
          'el-form': { template: '<form class="el-form"><slot /></form>' },
          'el-form-item': { template: '<div class="el-form-item"><slot /></div>' },
          'el-input': {
            props: ['modelValue', 'size'],
            emits: ['update:modelValue'],
            template:
              '<input :value="modelValue" @input="$emit(\'update:modelValue\', $event.target.value)" />',
          },
          'el-button': {
            emits: ['click'],
            template: '<button @click="$emit(\'click\')"><slot /></button>',
          },
          'el-icon': { template: '<i><slot /></i>' },
          'el-tag': { template: '<span><slot /></span>' },
        },
      },
    })
    await flushPromises()

    expect(wrapper.find('.two-factor-mobile-box').exists()).toBe(true)
  })

  it('supports paste button to populate and normalize 2FA code from clipboard', async () => {
    sessionStorage.setItem('minefolio_2fa_temp_token', 'temp_token_paste')

    // 模拟剪贴板含有全角数字和空格
    const originalClipboard = navigator.clipboard
    Object.assign(navigator, {
      clipboard: {
        readText: vi.fn().mockResolvedValue(' ６５４ ３２１ '),
      },
    })

    const wrapper = mount(LoginMobile, {
      global: {
        stubs: {
          AppLogo: { template: '<div class="app-logo-stub" />' },
          ServerConfigDialog: { template: '<div class="server-config-dialog-stub" />' },
          'el-form': { template: '<form class="el-form"><slot /></form>' },
          'el-form-item': { template: '<div class="el-form-item"><slot /></div>' },
          'el-input': {
            props: ['modelValue', 'size'],
            emits: ['update:modelValue'],
            template:
              '<input :value="modelValue" @input="$emit(\'update:modelValue\', $event.target.value)" />',
          },
          'el-button': {
            emits: ['click'],
            template: '<button @click="$emit(\'click\')"><slot /></button>',
          },
          'el-icon': { template: '<i><slot /></i>' },
          'el-tag': { template: '<span><slot /></span>' },
        },
      },
    })
    await flushPromises()

    const pasteBtn = wrapper.findAll('button').find((b) => b.text().includes('粘贴'))
    expect(pasteBtn).toBeDefined()
    await pasteBtn?.trigger('click')
    await flushPromises()

    const input = wrapper.find('input')
    expect((input.element as HTMLInputElement).value).toBe('654321')

    if (originalClipboard) {
      Object.assign(navigator, { clipboard: originalClipboard })
    }
  })

  it('shows biometric card immediately without waiting for getOAuthProviders', async () => {
    let resolveOAuth!: (val: { providers: [] }) => void
    authApiMocks.getOAuthProviders.mockReturnValueOnce(
      new Promise((resolve) => {
        resolveOAuth = resolve
      }),
    )
    biometricMocks.isBiometricLoginEnabled.mockReturnValue(true)

    const { useAuthStore } = await import('@/stores/auth')
    const auth = useAuthStore()
    const bioLoginSpy = vi
      .spyOn(auth, 'loginWithBiometric')
      .mockRejectedValueOnce({ code: 'userCancel' })

    const wrapper = mount(LoginMobile, {
      global: {
        stubs: {
          AppLogo: { template: '<div class="app-logo-stub" />' },
          ServerConfigDialog: { template: '<div class="server-config-dialog-stub" />' },
          'el-form': { template: '<form class="el-form"><slot /></form>' },
          'el-form-item': { template: '<div class="el-form-item"><slot /></div>' },
          'el-input': { template: '<input />' },
          'el-button': {
            emits: ['click'],
            template: '<button @click="$emit(\'click\')"><slot /></button>',
          },
          'el-icon': { template: '<i><slot /></i>' },
          'el-tag': { template: '<span><slot /></span>' },
        },
      },
    })
    await flushPromises()

    expect(wrapper.find('.biometric-mobile-card').exists()).toBe(true)
    expect(bioLoginSpy).toHaveBeenCalledTimes(1)

    resolveOAuth({ providers: [] })
    await flushPromises()
  })

  it('hides biometric card and warns expired message when credential is missing', async () => {
    biometricMocks.isBiometricLoginEnabled.mockReturnValue(true)

    const { useAuthStore } = await import('@/stores/auth')
    const auth = useAuthStore()
    vi.spyOn(auth, 'loginWithBiometric').mockRejectedValueOnce(
      new Error('BIOMETRIC_CREDENTIAL_MISSING'),
    )

    const wrapper = mount(LoginMobile, {
      global: {
        stubs: {
          AppLogo: { template: '<div class="app-logo-stub" />' },
          ServerConfigDialog: { template: '<div class="server-config-dialog-stub" />' },
          'el-form': { template: '<form class="el-form"><slot /></form>' },
          'el-form-item': { template: '<div class="el-form-item"><slot /></div>' },
          'el-input': { template: '<input />' },
          'el-button': {
            emits: ['click'],
            template: '<button @click="$emit(\'click\')"><slot /></button>',
          },
          'el-icon': { template: '<i><slot /></i>' },
          'el-tag': { template: '<span><slot /></span>' },
        },
      },
    })
    await flushPromises()

    expect(wrapper.find('.biometric-mobile-card').exists()).toBe(false)
    expect(elMessageMocks.warning).toHaveBeenCalledWith('指纹凭证已失效，请重新输入密码登录')
  })
})
