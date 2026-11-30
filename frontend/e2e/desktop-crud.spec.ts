/**
 * 桌面端资产表单交互：打开新增弹窗、必填校验、字段可填。
 * 针对已部署服务，globalSetup 已登录。
 */
import { test, expect } from '@playwright/test'

test('新增资产弹窗：必填校验 + 字段可填', async ({ page }) => {
  await page.goto('/assets')
  await expect(page).toHaveTitle(/Minefolio/)

  await page
    .getByRole('button', { name: /新增资产/ })
    .first()
    .click()
  const dialog = page.getByRole('dialog')
  await expect(dialog).toBeVisible()

  // 必填校验：空表单提交不应关闭弹窗
  await dialog.getByRole('button', { name: /保存资产/ }).click()
  await expect(dialog).toBeVisible()

  // 资产名称字段可编辑
  const name = `E2E资产${Date.now().toString().slice(-6)}`
  await dialog.locator('input[placeholder*="招商银行卡"]').fill(name)
  await expect(dialog.locator('input[placeholder*="招商银行卡"]')).toHaveValue(name)
})
