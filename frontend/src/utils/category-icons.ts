import type { Category, CategoryType } from '@/types'

export const CATEGORY_ASSET_TYPES = [
  { label: '现金', value: 'cash' },
  { label: '股票', value: 'stock' },
  { label: '基金', value: 'fund' },
  { label: '债券', value: 'bond' },
  { label: '加密货币', value: 'crypto' },
  { label: '房产', value: 'real_estate' },
  { label: '车辆', value: 'vehicle' },
  { label: '其他资产', value: 'other_asset' },
  { label: '贷款', value: 'loan' },
  { label: '信用卡', value: 'credit_card' },
  { label: '其他负债', value: 'other_liability' },
]

const ASSET_TYPE_LABEL_MAP: Record<string, string> = Object.fromEntries(
  CATEGORY_ASSET_TYPES.map((t) => [t.value, t.label]),
)

export const CATEGORY_ICON_OPTIONS = [
  { label: '💰 钱包', value: '💰' },
  { label: '🏦 银行', value: '🏦' },
  { label: '💵 现金', value: '💵' },
  { label: '📱 支付宝', value: '📱' },
  { label: '💬 微信', value: '💬' },
  { label: '💳 信用卡', value: '💳' },
  { label: '📈 股票', value: '📈' },
  { label: '📊 基金', value: '📊' },
  { label: '🪙 加密货币', value: '🪙' },
  { label: '💎 投资', value: '💎' },
  { label: '🏠 房产', value: '🏠' },
  { label: '🚗 车辆', value: '🚗' },
  { label: '💸 贷款', value: '💸' },
  { label: '🛒 购物', value: '🛒' },
  { label: '🍔 餐饮', value: '🍔' },
  { label: '🚌 交通', value: '🚌' },
  { label: '🎮 娱乐', value: '🎮' },
  { label: '🏥 医疗', value: '🏥' },
  { label: '📚 教育', value: '📚' },
  { label: '🎁 人情', value: '🎁' },
  { label: '💼 工作', value: '💼' },
  { label: '📋 交易', value: '📋' },
  { label: '⚡ 公用事业', value: '⚡' },
  { label: '🏛 资产', value: '🏛' },
  { label: '💹 理财', value: '💹' },
  { label: '🔑 其他', value: '🔑' },
]

const ASSET_ICONS: Record<string, string> = {
  cash: '💵',
  stock: '📈',
  fund: '📊',
  bond: '💎',
  crypto: '🪙',
  real_estate: '🏠',
  vehicle: '🚗',
  other_asset: '📦',
  loan: '💸',
  credit_card: '💳',
  other_liability: '⚖️',
}

const CHILD_ICONS: Record<string, string> = {
  '早晚餐/正餐': '🍜',
  水果零食: '🍎',
  外卖聚餐: '🥡',
  咖啡奶茶: '☕',
  公共交通: '🚇',
  打车网约车: '🚕',
  加油停车: '⛽',
  飞机高铁: '✈️',
  '高速/停车费': '🛣',
  服饰鞋包: '👗',
  日用百货: '🧴',
  数码家电: '💻',
  生鲜果蔬: '🥬',
  家居清洁: '🧹',
  房租房贷: '🏘',
  水电燃气: '⚡',
  网络话费: '📶',
  物业费: '🏢',
  维修家政: '🔧',
  游戏影视: '🎬',
  运动健身: '🏃',
  旅游度假: '🏖',
  会员订阅: '📺',
  文娱演出: '🎭',
  药品诊疗: '💊',
  保健体检: '🩺',
  住院手术: '🏥',
  医疗保险: '🛡',
  礼金红包: '🧧',
  孝敬父母: '👨',
  请客送礼: '🎁',
  捐赠公益: '❤️',
  学费培训: '📘',
  书籍资料: '📖',
  在线课程: '💡',
  考证报名: '📝',
  宠物食品: '🦴',
  宠物医疗: '🐾',
  宠物用品: '🧸',
  宠物美容: '✂️',
  保险费用: '🔒',
  其他杂费: '📦',
  基本工资: '💼',
  绩效奖金: '⭐',
  兼职外包: '🔨',
  年终奖: '🎄',
  加班费: '⏰',
  补贴津贴: '💵',
  '股票/基金收益': '💹',
  存款利息: '🪙',
  股息分红: '📈',
  租金收入: '🏠',
  外汇收益: '💱',
  二手转让: '♻️',
  政府补贴: '📢',
  退款返现: '🏷',
  '奖学金/补助': '🎓',
  股票买卖: '📈',
  基金申赎: '📊',
  债券买卖: '🎫',
  '港股/美股交易': '🌏',
  新股申购: '📋',
  现货买卖: '↕️',
  合约质押: '⛓',
  交易所出入金: '🔄',
  '银证/出入金': '💸',
  '存现/取现': '➕',
  交易手续费: '🧾',
  资产转移: '🔀',
  贵金属: '🥇',
  收藏品: '🏛',
  黄金积存: '🪙',
  现金账户: '💰',
  银行存款: '🏦',
  支付宝: '📱',
  微信零钱: '💬',
  '余额宝/零钱通': '🐷',
  京东金融: '🛒',
  股票证券: '📉',
  基金理财: '📊',
  加密货币: '⛓',
  债券投资: '💎',
  港美股账户: '🌏',
  房产: '🏠',
  车辆: '🚗',
  信用卡: '💳',
  '花呗/白条': '📲',
  '房贷/车贷/贷款': '💸',
  '消费贷/网贷': '📱',
  应收款项: '🪪',
  '预付卡/储值卡': '🎫',
}

export function categoryTypeLabel(t: CategoryType): string {
  if (t === 'asset') return '资产'
  if (t === 'expense') return '支出'
  if (t === 'income') return '收入'
  if (t === 'transaction') return '交易'
  return t || '资产'
}

export function assetTypeLabel(t: string): string {
  return ASSET_TYPE_LABEL_MAP[t] || t
}

export function defaultCategoryIcon(cat: Category): string {
  if (cat.name && CHILD_ICONS[cat.name]) return CHILD_ICONS[cat.name]!
  if (cat.asset_type && ASSET_ICONS[cat.asset_type]) return ASSET_ICONS[cat.asset_type]!
  return { asset: '🏦', expense: '🛒', income: '💰', transaction: '📋' }[cat.type] ?? '🔑'
}
