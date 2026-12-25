/**
 * @file 用户认证与安全状态管理 Store
 * @description 管理用户登录鉴权 Token、当前登录用户信息、系统初始化状态、RSA 密码传输加密及 2FA 两步验证流程
 */

import { defineStore } from 'pinia'
import { computed, ref } from 'vue'
import { authApi, type User } from '@/api/auth'
import { systemApi } from '@/api/system'
import { encryptPassword, clearCryptoKeyCache } from '@/utils/crypto'
import { clearSwrCache } from '@/utils/swr-cache'
import { clearChatMarkdownCaches } from '@/utils/chat-md-cache'

interface AuthLoginPayload {
  token?: string
  expires_in?: number
  require_2fa?: boolean
  temp_token?: string
  user?: { id?: number }
}

function tagCryptoError(err: unknown): unknown {
  // 区分 WebCrypto 缺失 (ensureSubtleCrypto 抛错) 与网络/RSA 接口错误：
  // 后者必须保留原错误 (含 fetch 无 response 属性) 让上层 isNetworkError 正确判定，
  // 不能一律打 crypto_failed 标签，否则会把"无法连接服务端"误诊为"WebCrypto 不支持"
  if (err && typeof err === 'object') {
    const msg = (err as { message?: unknown }).message
    if (typeof msg === 'string' && /WebCrypto|Crypto|subtle/i.test(msg)) {
      return Object.assign(err, { crypto_failed: true })
    }
  }
  return err
}

function unwrapAuthPayload<T>(raw: unknown): T {
  return raw && typeof raw === 'object' && 'data' in raw ? (raw as { data: T }).data : (raw as T)
}

// RSA-OAEP 密码加密统一由 utils/crypto.ts 提供 (公钥拉取 + 加密实现已去重)

/**
 * 用户认证与权限 Pinia Store
 */
export const useAuthStore = defineStore('auth', () => {
  /** 会话代际计数器：防止异步 logout() 的动态 import 延迟完成时误清后续新登录会话的状态 */
  let authSessionEpoch = 0
  /** 当前用户 JWT 鉴权令牌 */
  const token = ref<string>(localStorage.getItem('token') || '')
  /** 当前登录用户信息 */
  const user = ref<User | null>(null)
  /** 移动端是否已开启指纹/面容登录 */
  const biometricEnabled = ref<boolean>(
    typeof __IS_MOBILE__ !== 'undefined' &&
      __IS_MOBILE__ &&
      typeof localStorage !== 'undefined' &&
      localStorage.getItem('minefolio_biometric_enabled') === '1',
  )
  /** 当前登录用户是否为系统管理员 */
  const isAdmin = computed(() => user.value?.role === 'admin' || user.value?.is_admin === true)
  /** 系统是否完成首次初始化安装 (null 表示尚未检测) */
  const isInitialized = ref<boolean | null>(null)

  /**
   * 检查系统初始化状态 (未初始化时引导进入 /setup 页面)
   * @returns 系统是否已初始化
   */
  async function checkSystemStatus(options?: { timeout?: number }) {
    try {
      const res = options?.timeout
        ? await systemApi.status({ timeout: options.timeout })
        : await systemApi.status()
      isInitialized.value = res.initialized
      return res.initialized
    } catch {
      isInitialized.value = true
      return true
    }
  }

  /**
   * 系统安装首次初始化并创建管理员用户
   * 数据库连接由部署侧环境变量 MINEFOLIO_DB_DRIVER / MINEFOLIO_DB_DSN 提供，此处不下发。
   * @param username 管理员用户名
   * @param password 明文密码（内部完成 RSA 加密；加密或网络失败时抛出的错误带 crypto_failed 标识）
   */
  async function setup(username: string, password: string) {
    let password_enc: string
    try {
      password_enc = await encryptPassword(password)
    } catch (e: unknown) {
      throw tagCryptoError(e)
    }
    const res = (await systemApi.setup({ username, password_enc })) as {
      token: string
      expires_in: number
    }
    authSessionEpoch++
    token.value = res.token
    localStorage.setItem('token', res.token)
    isInitialized.value = true
    await fetchUser()
  }

  /**
   * 注册新用户并自动登录保存 Token
   * @param username 用户名
   * @param password 明文密码（内部完成 RSA 加密；加密或网络失败时抛出的错误带 crypto_failed 标识）
   */
  async function register(username: string, password: string) {
    let password_enc: string
    try {
      password_enc = await encryptPassword(password)
    } catch (e: unknown) {
      throw tagCryptoError(e)
    }
    const raw = (await authApi.register(username, password_enc)) as unknown
    const res = (
      raw && typeof raw === 'object' && 'data' in raw
        ? (raw as { data: { token: string } }).data
        : raw
    ) as { token: string }
    if (res && res.token) {
      authSessionEpoch++
      token.value = res.token
      localStorage.setItem('token', res.token)
    }
    await fetchUser()
    await reinitLocalDb()
  }

  /**
   * 重新初始化移动端离线本地库（幂等，已有实例时直接返回）。
   *
   * 登出后 resetLocalDb() 会把本地库置空并清理 localStorage，重新登录后
   * 移动端离线功能依赖本方法恢复；仅移动端入口（main-mobile）会调用，
   * 桌面端构建不会初始化本地库。
   */
  async function reinitLocalDb() {
    if (!__IS_MOBILE__) return
    try {
      const { initLocalDb } = await import('@/db/local')
      await initLocalDb()
    } catch {
      // 离线库初始化失败不影响在线登录主流程（降级为纯在线模式）
    }
  }

  /**
   * 用户登录 (2FA 用户返回 require_2fa + temp_token 后交由 verify2FaLogin 完成验证)
   * @param username 用户名
   * @param password 明文密码（内部完成 RSA 加密；加密或网络失败时抛出的错误带 crypto_failed 标识）
   * @returns 登录结果 (包含 require_2fa 或 token)
   */
  async function login(username: string, password: string) {
    let password_enc: string
    try {
      password_enc = await encryptPassword(password)
    } catch (e: unknown) {
      throw tagCryptoError(e)
    }
    const raw = (await authApi.login(username, password_enc)) as unknown
    const res = unwrapAuthPayload<AuthLoginPayload>(raw)
    if (res?.require_2fa) {
      token.value = ''
      localStorage.removeItem('token')
      return { require_2fa: true, temp_token: res.temp_token as string }
    }
    if (res && res.token) {
      authSessionEpoch++
      token.value = res.token
      localStorage.setItem('token', res.token)
      await fetchUser()
      // 登出后本地库已被 reset，重新登录必须恢复离线功能，否则移动端
      // 离线降级与同步队列推送全部失效直至重启 App（幂等，桌面端不受影响）
      await reinitLocalDb()
    }
    return res
  }

  /**
   * 2FA 二次验证登录并换取正式 Token
   * @param temp_token 临时鉴权 Token
   * @param code 6 位动态验证码或备用码
   * @returns 登录结果
   */
  async function verify2FaLogin(temp_token: string, code: string) {
    const raw = (await authApi.verify2FaLogin(temp_token, code)) as unknown
    const res = unwrapAuthPayload<AuthLoginPayload>(raw)
    if (res && res.token) {
      authSessionEpoch++
      token.value = res.token
      localStorage.setItem('token', res.token)
      let ownerAdopted = false
      try {
        await fetchUser()
        ownerAdopted = true
      } catch (err) {
        console.warn('[auth] fetchUser failed after 2fa verify, continuing login:', err)
        const fallbackUid = Number(res.user?.id || 0)
        if (__IS_MOBILE__ && fallbackUid > 0) {
          try {
            const { useSyncStore } = await import('./sync')
            useSyncStore().adoptOwner(fallbackUid)
            ownerAdopted = true
          } catch {
            // 同步模块不可用时不强行挂载离线库
          }
        }
      }
      // 仅在明确确认归属账号后恢复离线库，避免在拉取用户失败时误挂载前一位用户的数据
      if (ownerAdopted || !__IS_MOBILE__) {
        await reinitLocalDb()
      }
    }
    return res
  }

  /**
   * 获取当前登录用户的最新个人资料
   */
  async function fetchUser() {
    const res = await authApi.me()
    user.value = res
    if (__IS_MOBILE__) {
      try {
        // 本地离线库跟随账号归属：同账号登录保留未同步队列，切换账号时才清空
        const { useSyncStore } = await import('./sync')
        useSyncStore().adoptOwner(res.id)
      } catch {
        // 同步模块不可用不影响在线登录
      }
      if (biometricEnabled.value) {
        try {
          const bio = await import('@/utils/biometric-auth')
          const boundUser = bio.getBiometricUsername()
          if (boundUser && res.username && boundUser !== res.username) {
            await bio.clearBiometricCredential()
            biometricEnabled.value = false
          }
        } catch {
          // 清理旧账号生物识别标记失败不影响在线登录
        }
      }
    }
  }

  /**
   * 修改当前用户密码
   * @param oldPassword 当前原密码
   * @param newPassword 新设密码
   */
  async function changePassword(oldPassword: string, newPassword: string) {
    // 保留原实现 (调用方自行 try/catch)，不在此处重包 crypto_failed
    const old_enc = await encryptPassword(oldPassword)
    const new_enc = await encryptPassword(newPassword)
    await authApi.changePassword(old_enc, new_enc)
    // 服务端修改密码后会递增 token_version 吊销旧 JWT，跳过服务端登出避免多余 401
    await logout({ skipServer: true })
  }

  /**
   * 手动设置/更新 JWT Token
   * @param newToken 新的 Token 字符串
   */
  function setToken(newToken: string) {
    if (newToken) authSessionEpoch++
    token.value = newToken
    if (newToken) localStorage.setItem('token', newToken)
    else localStorage.removeItem('token')
  }

  /**
   * 手动设置/更新用户信息
   * @param newUser 用户信息对象
   */
  function setUser(newUser: User | null) {
    user.value = newUser
  }

  /**
   * 移动端：开启指纹/面容免密登录并向服务端注册 30 天设备 Refresh Token
   */
  async function enableBiometricLogin(reason: string, cancelTitle?: string) {
    const bio = await import('@/utils/biometric-auth')
    await bio.verifyBiometricPrompt(reason, cancelTitle)
    const deviceId = bio.getOrCreateDeviceId()
    const deviceName = bio.getMobileDeviceName()
    const raw = (await authApi.mobileBiometricRegister(deviceId, deviceName)) as unknown
    const res = unwrapAuthPayload<{ refresh_token: string; refresh_expires_in: number }>(raw)
    if (!res?.refresh_token) {
      throw new Error('Failed to obtain biometric refresh token')
    }
    await bio.saveBiometricCredential(res.refresh_token, user.value?.username || '')
    biometricEnabled.value = true
  }

  /**
   * 移动端：关闭指纹/面容登录并吊销服务端当前设备凭证
   */
  async function disableBiometricLogin(skipServer = false) {
    const bio = await import('@/utils/biometric-auth')
    const deviceId = bio.getOrCreateDeviceId()
    if (!skipServer && token.value) {
      try {
        await authApi.mobileBiometricRevoke(deviceId)
      } catch {
        // 服务端吊销失败不阻塞本地清理
      }
    }
    await bio.clearBiometricCredential()
    biometricEnabled.value = false
  }

  /**
   * 移动端：通过指纹/面容验证解锁本地 Refresh Token 并换取新的 24h JWT
   */
  async function loginWithBiometric(reason: string, cancelTitle?: string) {
    const bio = await import('@/utils/biometric-auth')
    const deviceId = bio.getOrCreateDeviceId()
    try {
      const refreshToken = await bio.authenticateAndGetRefreshToken(reason, cancelTitle)
      const raw = (await authApi.mobileRefresh(deviceId, refreshToken)) as unknown
      const res = unwrapAuthPayload<{
        token: string
        expires_in: number
        refresh_token: string
        refresh_expires_in: number
      }>(raw)
      if (!res?.token || !res?.refresh_token) {
        throw new Error('Invalid refresh response')
      }
      authSessionEpoch++
      token.value = res.token
      localStorage.setItem('token', res.token)
      await bio.updateStoredRefreshToken(res.refresh_token)
      await fetchUser()
      await reinitLocalDb()
      return res
    } catch (err: unknown) {
      const status = (err as { response?: { status?: number; data?: { code?: number } } })?.response
      const isMissing = err instanceof Error && err.message === 'BIOMETRIC_CREDENTIAL_MISSING'
      if (isMissing || status?.status === 401 || status?.data?.code === 1001) {
        await bio.clearBiometricCredential()
        biometricEnabled.value = false
      }
      throw err
    }
  }

  /**
   * 退出登录 (清除本地 Token、用户信息并重置状态)
   *
   * Token/用户态的清理是同步的；聊天等按账号缓存的内存状态随后通过动态 import 清理，
   * 避免把 AI 聊天模块静态打入首屏包，同时防止上一账号的会话/消息/草稿泄露给下一位用户。
   */
  async function logout(options?: { skipServer?: boolean; preserveBiometric?: boolean }) {
    const logoutEpoch = ++authSessionEpoch
    const prevToken =
      token.value ||
      (typeof localStorage !== 'undefined' ? localStorage.getItem('token') || '' : '')
    token.value = ''
    user.value = null
    if (typeof localStorage !== 'undefined') {
      localStorage.removeItem('token')
      localStorage.removeItem('minefolio_active_ledger_id')
      localStorage.removeItem('minefolio_pinned_sessions')
      localStorage.removeItem('minefolio_pinned_workflows')
      localStorage.removeItem('minefolio_ai_privacy_mode')
      localStorage.removeItem('minefolio_chat_enable_thinking')
      localStorage.removeItem('minefolio_2fa_temp_session')
      // 清理按用户保存的聊天草稿 (minefolio:chat:draft:*)
      const draftKeys: string[] = []
      for (let i = 0; i < localStorage.length; i++) {
        const key = localStorage.key(i)
        if (key && key.startsWith('minefolio:chat:draft:')) draftKeys.push(key)
      }
      draftKeys.forEach((key) => localStorage.removeItem(key))
      clearSwrCache()
    }
    if (typeof sessionStorage !== 'undefined') {
      try {
        sessionStorage.removeItem('minefolio_2fa_temp_token')
      } catch {
        /* storage unavailable */
      }
    }
    clearCryptoKeyCache()
    clearChatMarkdownCaches()
    if (typeof __IS_MOBILE__ !== 'undefined' && __IS_MOBILE__) {
      void import('./sync')
        .then(({ useSyncStore }) => {
          if (logoutEpoch === authSessionEpoch) {
            useSyncStore().abortInFlight?.()
          }
        })
        .catch(() => {})
    }
    let hadBiometric = false
    if (__IS_MOBILE__ && !options?.preserveBiometric && logoutEpoch === authSessionEpoch) {
      try {
        const bio = await import('@/utils/biometric-auth')
        hadBiometric = Boolean(biometricEnabled.value || bio.isBiometricLoginEnabled())
        if (logoutEpoch === authSessionEpoch) {
          await bio.clearBiometricCredential()
          biometricEnabled.value = false
        }
      } catch {
        // 忽略清理失败
      }
    }
    try {
      // 动态 import 各 store：避免把聊天/账本/分类/同步模块静态打入首屏包
      const [
        { useChatStore },
        { useLedgerStore },
        { useCategoryStore },
        { useMarketStore },
        { useNotificationStore },
        { useCopilotStore },
        { resetFinancialEntities },
      ] = await Promise.all([
        import('./chat'),
        import('./ledger'),
        import('./category'),
        import('./market'),
        import('./notification'),
        import('./copilot'),
        import('@/composables/useFinancialEntities'),
      ])
      if (logoutEpoch === authSessionEpoch) {
        useChatStore().resetState()
        useLedgerStore().reset()
        useCategoryStore().reset()
        useMarketStore().reset()
        useNotificationStore().reset()
        useCopilotStore().reset()
        resetFinancialEntities()
      }
      if (
        typeof __IS_MOBILE__ !== 'undefined' &&
        __IS_MOBILE__ &&
        logoutEpoch === authSessionEpoch
      ) {
        const { flushPersist } = await import('@/db/local')
        await flushPersist()
      }
      // 不在此处删除本地离线库：其中可能包含尚未同步的队列；
      // 同账号重新登录会保留并继续推送，切换账号由 adoptOwner() 负责清空
    } catch {
      // 清理失败不影响登出主流程
    }
    if (!options?.skipServer && prevToken) {
      if (hadBiometric) {
        try {
          const bio = await import('@/utils/biometric-auth')
          await authApi.mobileBiometricRevoke?.(bio.getOrCreateDeviceId(), prevToken)
        } catch {
          // 设备凭证吊销失败不阻塞登出清理
        }
      }
      try {
        await authApi.logout?.(prevToken)
      } catch {
        // 服务端吊销失败不阻塞本地状态清理
      }
    }
  }

  return {
    token,
    user,
    biometricEnabled,
    isAdmin,
    isInitialized,
    checkSystemStatus,
    setup,
    login,
    verify2FaLogin,
    register,
    logout,
    fetchUser,
    changePassword,
    setToken,
    setUser,
    reinitLocalDb,
    enableBiometricLogin,
    disableBiometricLogin,
    loginWithBiometric,
  }
})
