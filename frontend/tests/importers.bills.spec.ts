import { beforeEach, describe, expect, it } from 'vitest'
import {
  deleteMappingPreset,
  inferDefaultMapping,
  loadMappingPresets,
  parseBillBuffer,
  saveMappingPreset,
} from '@/utils/importers'

function utf8Buf(text: string): ArrayBuffer {
  return new TextEncoder().encode(text).buffer
}

describe('bill & broker importers', () => {
  beforeEach(() => {
    localStorage.clear()
  })

  it('decodes GB18030/GBK Alipay bytes and parses Alipay CSV while filtering non-expense/closed rows', () => {
    // 已知 GBK 字节序列编码的最小支付宝表头 + 1 条支出 + 1 条不计收支:
    // "交易时间,交易分类,交易对方,商品说明,收/支,金额,收/付款方式,交易状态,交易订单号\n"
    // GBK bytes:
    // 交易时间: BD BB D2 D7 CA B1 BC E4
    // 交易分类: BD BB D2 D7 B7 D6 C0 E0
    // 交易对方: BD BB D2 D7 B6 D4 B7 BD
    // 商品说明: C9 CC C6 B7 CB B5 C3 F7
    // 收/支: CA D5 2F D6 A7
    // 金额: BD F0 B6 EE
    // 收/付款方式: CA D5 2F B8 B6 BF EE B7 BD CA BD
    // 交易状态: BD BB D2 D7 D7 B4 CC AC
    // 交易订单号: BD BB D2 D7 B6 A9 B5 A5 BA C5
    // 支出: D6 A7 B3 F6 ; 餐饮: B2 CD D2 FB ; 余额宝: D3 E0 B6 EE B1 A6 ; 交易成功: BD BB D2 D7 B3 C9 B9 A6
    const gbkBytes = new Uint8Array([
      // header
      0xbd,
      0xbb,
      0xd2,
      0xd7,
      0xca,
      0xb1,
      0xbc,
      0xe4,
      0x2c,
      0xbd,
      0xbb,
      0xd2,
      0xd7,
      0xb7,
      0xd6,
      0xc0,
      0xe0,
      0x2c,
      0xbd,
      0xbb,
      0xd2,
      0xd7,
      0xb6,
      0xd4,
      0xb7,
      0xbd,
      0x2c,
      0xc9,
      0xcc,
      0xc6,
      0xb7,
      0xcb,
      0xb5,
      0xc3,
      0xf7,
      0x2c,
      0xca,
      0xd5,
      0x2f,
      0xd6,
      0xa7,
      0x2c,
      0xbd,
      0xf0,
      0xb6,
      0xee,
      0x2c,
      0xca,
      0xd5,
      0x2f,
      0xb8,
      0xb6,
      0xbf,
      0xee,
      0xb7,
      0xbd,
      0xca,
      0xbd,
      0x2c,
      0xbd,
      0xbb,
      0xd2,
      0xd7,
      0xd7,
      0xb4,
      0xcc,
      0xac,
      0x2c,
      0xbd,
      0xbb,
      0xd2,
      0xd7,
      0xb6,
      0xa9,
      0xb5,
      0xa5,
      0xba,
      0xc5,
      0x0a,
      // row: 2026-12-01 12:00:00,餐饮,KFC,Lunch,支出,35.50,余额宝(1234),交易成功,ALP001
      ...new TextEncoder().encode('2026-12-01 12:00:00,'),
      0xb2,
      0xcd,
      0xd2,
      0xfb,
      0x2c,
      ...new TextEncoder().encode('KFC,Lunch,'),
      0xd6,
      0xa7,
      0xb3,
      0xf6,
      0x2c,
      ...new TextEncoder().encode('35.50,'),
      0xd3,
      0xe0,
      0xb6,
      0xee,
      0xb1,
      0xa6,
      ...new TextEncoder().encode('(1234),'),
      0xbd,
      0xbb,
      0xd2,
      0xd7,
      0xb3,
      0xc9,
      0xb9,
      0xa6,
      0x2c,
      ...new TextEncoder().encode('ALP001\n'),
    ])

    const res = parseBillBuffer(gbkBytes.buffer, 'alipay_gbk.csv', 'daily_expenses')
    expect(res.encoding).toBe('gb18030')
    expect(res.format).toBe('alipay')
    expect(res.rows.length).toBe(1)
    expect(res.rows[0]).toMatchObject({
      date: '2026-12-01 12:00:00',
      amount: '35.50',
      type: 'expense',
      asset_name: '余额宝',
      category_name: '餐饮',
      counterparty: 'KFC',
      external_id: 'ALP001',
    })
  })

  it('parses UTF-8 Alipay CSV with preamble and skips 不计收支 / 交易关闭 rows', () => {
    const csv = [
      '支付宝交易明细',
      '------------------------',
      '交易时间,交易分类,交易对方,商品说明,收/支,金额,收/付款方式,交易状态,交易订单号',
      '2026-12-01 08:30:00 , 餐饮美食 , 星巴克 , 美式咖啡 , 支出 , 28.00 , 招商银行(6688)&红包 , 交易成功 , 20261201001\t',
      '2026-12-01 09:00:00,理财,基金,转入,不计收支,1000.00,余额宝,交易成功,20261201002',
      '2026-12-01 10:00:00,购物,淘宝,退单,支出,99.00,花呗,交易关闭,20261201003',
    ].join('\n')

    const res = parseBillBuffer(utf8Buf(`\uFEFF${csv}`), 'alipay.csv', 'daily_expenses')
    expect(res.encoding).toBe('utf-8')
    expect(res.format).toBe('alipay')
    expect(res.rows.length).toBe(1)
    expect(res.skippedCount).toBe(2)
    expect(res.rows[0]?.asset_name).toBe('招商银行')
    expect(res.rows[0]?.external_id).toBe('20261201001')
  })

  it('parses WeChat Pay CSV, strips ¥ prefix, and filters neutral / refunded rows', () => {
    const csv = [
      '微信支付账单明细',
      '----------------------微信支付账单明细列表--------------------',
      '交易时间,交易类型,交易对方,商品,收/支,金额(元),支付方式,当前状态,交易单号,商户单号,备注',
      '2026-12-02 12:15:00,商户消费,美团外卖,午饭,支出,¥42.50,零钱,支付成功,WX10001,M1,/',
      '2026-12-02 13:00:00,零钱提现,零钱,/,/,¥500.00,零钱,已存入零钱,WX10002,M2,/',
      '2026-12-02 14:00:00,商户消费,某店,退款商品,支出,¥18.00,零钱,已全额退款,WX10003,M3,/',
      '2026-12-02 15:00:00,转账,张三,还款,收入,￥100.00,零钱通,已收钱,WX10004,M4,朋友转回',
    ].join('\n')

    const res = parseBillBuffer(utf8Buf(csv), 'wechat.csv', 'daily_expenses')
    expect(res.format).toBe('wechat')
    expect(res.rows.length).toBe(2)
    expect(res.skippedCount).toBe(2)
    expect(res.rows[0]).toMatchObject({
      amount: '42.50',
      type: 'expense',
      asset_name: '零钱',
      external_id: 'WX10001',
    })
    expect(res.rows[1]).toMatchObject({
      amount: '100.00',
      type: 'income',
      asset_name: '零钱通',
      external_id: 'WX10004',
    })
  })

  it('parses IBKR Activity Statement and Flex CSV cleanly', () => {
    const activity = [
      'Statement,Header,Field Name,Field Value',
      'Trades,Header,DataDiscriminator,Asset Category,Currency,Symbol,Date/Time,Quantity,T. Price,C. Price,Proceeds,Comm/Fee,Basis,Realized P/L,MTM P/L,Code',
      'Trades,Data,Order,Stocks,USD,AAPL,"2026-12-01, 09:30:00",10,220.50,221.00,-2205.00,-1.05,2206.05,0,5,O',
      'Trades,Data,Order,Stocks,USD,MSFT,"2026-12-02, 10:00:00",-5,400.00,399.00,2000.00,-1.25,-1900,98.75,5,C',
      'Trades,Data,SubTotal,,USD,AAPL,,,,,,,,0,5,',
    ].join('\n')

    const resAct = parseBillBuffer(utf8Buf(activity), 'ibkr_act.csv', 'transactions')
    expect(resAct.format).toBe('ibkr')
    expect(resAct.rows.length).toBe(2)
    expect(resAct.rows[0]).toMatchObject({
      date: '2026-12-01 09:30:00',
      type: 'buy',
      symbol: 'AAPL',
      quantity: '10',
      price: '220.50',
      amount: '2205.00',
      fee: '1.05',
      currency: 'USD',
    })
    expect(resAct.rows[1]).toMatchObject({
      type: 'sell',
      symbol: 'MSFT',
      quantity: '5',
      price: '400.00',
    })

    const flex = [
      'Symbol,TradeDate,Quantity,TradePrice,Proceeds,IBCommission,CurrencyPrimary,TradeID',
      'NVDA,20261203,2.5,140.25,-350.625,-1.00,USD,FLEX998',
    ].join('\n')
    const resFlex = parseBillBuffer(utf8Buf(flex), 'ibkr_flex.csv', 'transactions')
    expect(resFlex.format).toBe('ibkr')
    expect(resFlex.rows[0]).toMatchObject({
      date: '2026-12-03',
      symbol: 'NVDA',
      quantity: '2.5',
      price: '140.25',
      external_id: 'FLEX998',
    })
  })

  it('parses Futu and Eastmoney broker CSVs with exact decimal fee aggregation', () => {
    const futu = [
      '方向,代码,名称,成交数量,成交价格,成交金额,合计费用,币种,成交时间,订单号',
      '买入,00700,腾讯控股,100,400.20,40020.00,58.35,港币,2026-12-01 10:15:00,FT001',
    ].join('\n')
    const resFutu = parseBillBuffer(utf8Buf(futu), 'futu.csv', 'transactions')
    expect(resFutu.format).toBe('futu')
    expect(resFutu.rows[0]).toMatchObject({
      type: 'buy',
      symbol: '00700',
      currency: 'HKD',
      fee: '58.35',
      external_id: 'FT001',
    })

    const em = [
      '成交日期,成交时间,证券代码,证券名称,买卖标志,成交数量,成交均价,成交金额,手续费,印花税,过户费,合同编号',
      '20261202,14:05:10,600519,贵州茅台,证券卖出,100,1500.00,150000.00,15.10,75.20,1.50,EM888',
    ].join('\n')
    const resEm = parseBillBuffer(utf8Buf(em), 'eastmoney.csv', 'transactions')
    expect(resEm.format).toBe('eastmoney')
    expect(resEm.rows[0]).toMatchObject({
      date: '2026-12-02 14:05:10',
      type: 'sell',
      symbol: '600519',
      currency: 'CNY',
      fee: '91.8',
      external_id: 'EM888',
    })
  })

  it('parses OFX 1.x SGML bank statements and OFX 2.x XML investment transactions', () => {
    const sgml = [
      'OFXHEADER:100',
      '<OFX><BANKMSGSRSV1><STMTTRNRS><STMTRS><CURDEF>USD<BANKTRANLIST>',
      '<STMTTRN>',
      '<TRNTYPE>DEBIT',
      '<DTPOSTED>20261201120000',
      '<TRNAMT>-45.67',
      '<FITID>FIT_101',
      '<NAME>Whole Foods',
      '<MEMO>Groceries',
      '</STMTTRN>',
      '</BANKTRANLIST></STMTRS></STMTTRNRS></BANKMSGSRSV1></OFX>',
    ].join('\n')

    const resSgml = parseBillBuffer(utf8Buf(sgml), 'bank.ofx', 'daily_expenses')
    expect(resSgml.format).toBe('ofx')
    expect(resSgml.rows[0]).toMatchObject({
      date: '2026-12-01 12:00:00',
      amount: '45.67',
      currency: 'USD',
      type: 'expense',
      external_id: 'FIT_101',
    })

    const invXml = `
      <OFX><INVSTMTMSGSRSV1><INVSTMTTRNRS><INVSTMTRS><CURDEF>USD<INVTRANLIST>
        <BUYSTOCK>
          <INVBUY><INVTRAN><FITID>INV_77</FITID><DTTRADE>20261203</DTTRADE></INVTRAN>
          <SECID><UNIQUEID>AAPL</UNIQUEID></SECID>
          <UNITS>5</UNITS><UNITPRICE>225.00</UNITPRICE><COMMISSION>1.50</COMMISSION><TOTAL>-1126.50</TOTAL></INVBUY>
        </BUYSTOCK>
      </INVTRANLIST></INVSTMTRS></INVSTMTTRNRS></INVSTMTMSGSRSV1></OFX>
    `
    const resInv = parseBillBuffer(utf8Buf(invXml), 'broker.qfx', 'transactions')
    expect(resInv.format).toBe('ofx')
    expect(resInv.rows[0]).toMatchObject({
      date: '2026-12-03',
      type: 'buy',
      symbol: 'AAPL',
      quantity: '5',
      price: '225.00',
      amount: '1126.50',
      fee: '1.5',
      external_id: 'INV_77',
    })
  })

  it('parses Beancount journal for daily expenses and investment trades', () => {
    const bean = [
      'option "operating_currency" "CNY"',
      '',
      '2026-12-01 * "麦当劳" "工作午餐"',
      '  Expenses:Food:Dining  38.00 CNY',
      '  Assets:Cash:Alipay   -38.00 CNY',
      '',
      '2026-12-02 * "发薪日" "11月工资"',
      '  Assets:Bank:CMB       20000.00 CNY',
      '  Income:Salary        -20000.00 CNY',
      '',
      '2026-12-03 * "买入苹果"',
      '  Assets:Broker:AAPL    10 AAPL @ 220.00 USD',
      '  Assets:Broker:Cash   -2200.00 USD',
    ].join('\n')

    const expRes = parseBillBuffer(utf8Buf(bean), 'ledger.beancount', 'daily_expenses')
    expect(expRes.format).toBe('beancount')
    expect(expRes.rows.length).toBe(2)
    expect(expRes.rows[0]).toMatchObject({
      type: 'expense',
      amount: '38.00',
      category_name: 'Dining',
      asset_name: 'Alipay',
    })
    expect(expRes.rows[1]).toMatchObject({
      type: 'income',
      amount: '20000.00',
      category_name: 'Salary',
      asset_name: 'CMB',
    })

    const txRes = parseBillBuffer(utf8Buf(bean), 'ledger.bean', 'transactions')
    expect(txRes.rows[2]).toMatchObject({
      type: 'buy',
      symbol: 'AAPL',
      quantity: '10',
      price: '220.00',
      amount: '2200.00',
      currency: 'USD',
    })
  })

  it('supports custom CSV column mapping with preset persistence and Minefolio CSV compatibility', () => {
    const customCsv = [
      '发生日,商户名称,支出金额,资金账户',
      '2026/12/04,滴滴出行,26.80,招商储蓄卡',
    ].join('\n')
    const initial = parseBillBuffer(utf8Buf(customCsv), 'bank.csv', 'daily_expenses')
    expect(initial.format).toBe('custom')
    expect(initial.rows[0]).toMatchObject({
      date: '2026-12-04',
      counterparty: '滴滴出行',
      amount: '26.80',
      asset_name: '招商储蓄卡',
    })

    const mapping = inferDefaultMapping(initial.csvMatrix!, 'daily_expenses')
    saveMappingPreset({ id: 'p1', name: '招行信用卡', target: 'daily_expenses', mapping })
    expect(loadMappingPresets('daily_expenses').length).toBe(1)
    deleteMappingPreset('p1')
    expect(loadMappingPresets('daily_expenses').length).toBe(0)

    const mfCsv = [
      '日期,资产名称,分类名称,类型,金额,币种,备注',
      '2026-12-05,现金账户,餐饮美食,expense,50,CNY,午餐',
    ].join('\n')
    const mfRes = parseBillBuffer(utf8Buf(mfCsv), 'minefolio.csv', 'daily_expenses')
    expect(mfRes.format).toBe('minefolio_csv')
    expect(mfRes.rows[0]).toMatchObject({
      date: '2026-12-05',
      asset_name: '现金账户',
      category_name: '餐饮美食',
      type: 'expense',
      amount: '50',
    })
  })
})
