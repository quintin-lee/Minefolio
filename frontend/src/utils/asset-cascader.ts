import type { Asset, Category } from '@/types'

export interface AssetCascaderNode {
  value: string | number
  label: string
  disabled?: boolean
  children?: AssetCascaderNode[]
}

export interface BuildAssetCascaderOptions {
  assets: Asset[]
  categories?: Category[]
  defaultAccountLabel?: string
  uncategorizedLabel?: string
  formatAssetLabel?: (asset: Asset) => string
  isAssetDisabled?: (asset: Asset) => boolean
}

interface CategorySegment {
  id: number
  name: string
  sort_order: number
}

interface CategoryBucket {
  value: string
  label: string
  sortOrder: number
  categories: Map<number, CategoryBucket>
  assets: { asset: Asset; node: AssetCascaderNode }[]
}

interface AccountBucket {
  value: string
  label: string
  accountId: number
  isDefault: boolean
  categories: Map<number, CategoryBucket>
}

export function formatAssetLeafBase(asset: Asset): string {
  const name = (asset.name ?? '').trim()
  const parts: string[] = [name]
  const symbol = asset.symbol?.trim()
  if (symbol && !name.includes(symbol)) {
    parts.push(`[${symbol}]`)
  }
  const accountNo = asset.account_no?.trim()
  if (accountNo && !name.includes(accountNo)) {
    parts.push(`· ${accountNo}`)
  }
  return parts.filter(Boolean).join(' ')
}

function indexCategories(nodes: Category[] | undefined): Map<number, Category> {
  const map = new Map<number, Category>()
  if (!Array.isArray(nodes) || nodes.length === 0) return map

  const visit = (list: Category[]) => {
    for (const node of list) {
      const id = Number(node.id)
      if (!Number.isFinite(id) || id <= 0) continue
      if (!map.has(id)) {
        map.set(id, { ...node, id })
      }
      if (Array.isArray(node.children) && node.children.length > 0) {
        visit(node.children)
      }
    }
  }

  visit(nodes)
  return map
}

function resolveCategoryPath(
  asset: Asset,
  categoryMap: Map<number, Category>,
  uncategorizedLabel: string,
): CategorySegment[] {
  const startId = Number(asset.category_id)
  const path: CategorySegment[] = []
  const visited = new Set<number>()
  let cur = Number.isFinite(startId) && startId > 0 ? categoryMap.get(startId) : undefined

  while (cur) {
    const id = Number(cur.id)
    if (visited.has(id)) break
    visited.add(id)
    path.unshift({
      id,
      name: cur.name?.trim() || uncategorizedLabel,
      sort_order: Number(cur.sort_order ?? 0),
    })
    const pid = cur.parent_id != null ? Number(cur.parent_id) : 0
    cur = pid > 0 && pid !== id ? categoryMap.get(pid) : undefined
  }

  if (path.length > 0) return path

  return [
    {
      id: Number.isFinite(startId) && startId > 0 ? startId : 0,
      name: asset.category_name?.trim() || uncategorizedLabel,
      sort_order: Number.MAX_SAFE_INTEGER,
    },
  ]
}

function materializeCategoryBuckets(map: Map<number, CategoryBucket>): AssetCascaderNode[] {
  const buckets = Array.from(map.values()).sort((a, b) => {
    if (a.sortOrder !== b.sortOrder) return a.sortOrder - b.sortOrder
    return a.label.localeCompare(b.label, 'zh-CN')
  })

  return buckets.map((bucket) => {
    const childCategories = materializeCategoryBuckets(bucket.categories)
    const childAssets = [...bucket.assets]
      .sort((a, b) => {
        const cmp = (a.asset.name ?? '').localeCompare(b.asset.name ?? '', 'zh-CN')
        if (cmp !== 0) return cmp
        return Number(a.asset.id) - Number(b.asset.id)
      })
      .map((item) => item.node)

    return {
      value: bucket.value,
      label: bucket.label,
      children: [...childCategories, ...childAssets],
    }
  })
}

export function buildAssetCascaderOptions(options: BuildAssetCascaderOptions): AssetCascaderNode[] {
  const defaultAccountLabel = options.defaultAccountLabel ?? '默认账户'
  const uncategorizedLabel = options.uncategorizedLabel ?? '未分类'
  const categoryMap = indexCategories(options.categories)
  const accountBuckets = new Map<string, AccountBucket>()

  for (const asset of options.assets) {
    const rawAccId = Number(asset.account_id)
    const accountId = Number.isFinite(rawAccId) && rawAccId > 0 ? rawAccId : 0
    const accountLabel = asset.account_name?.trim() || defaultAccountLabel
    const accountKey = `acc:${accountId}`

    let accBucket = accountBuckets.get(accountKey)
    if (!accBucket) {
      accBucket = {
        value: accountKey,
        label: accountLabel,
        accountId,
        isDefault: accountId === 0 || accountLabel === defaultAccountLabel,
        categories: new Map<number, CategoryBucket>(),
      }
      accountBuckets.set(accountKey, accBucket)
    }

    const segments = resolveCategoryPath(asset, categoryMap, uncategorizedLabel)
    let parentValue = accBucket.value
    let currentMap = accBucket.categories
    let leafBucket: CategoryBucket | null = null

    for (const seg of segments) {
      const catValue = `${parentValue}/cat:${seg.id}`
      let catBucket = currentMap.get(seg.id)
      if (!catBucket) {
        catBucket = {
          value: catValue,
          label: seg.name,
          sortOrder: seg.sort_order,
          categories: new Map<number, CategoryBucket>(),
          assets: [],
        }
        currentMap.set(seg.id, catBucket)
      }
      parentValue = catBucket.value
      currentMap = catBucket.categories
      leafBucket = catBucket
    }

    if (!leafBucket) continue

    const node: AssetCascaderNode = {
      value: Number(asset.id),
      label: options.formatAssetLabel
        ? options.formatAssetLabel(asset)
        : formatAssetLeafBase(asset),
    }
    if (options.isAssetDisabled?.(asset)) {
      node.disabled = true
    }
    leafBucket.assets.push({ asset, node })
  }

  return Array.from(accountBuckets.values())
    .sort((a, b) => {
      if (a.isDefault !== b.isDefault) return a.isDefault ? 1 : -1
      return a.label.localeCompare(b.label, 'zh-CN')
    })
    .map((acc) => ({
      value: acc.value,
      label: acc.label,
      children: materializeCategoryBuckets(acc.categories),
    }))
}
