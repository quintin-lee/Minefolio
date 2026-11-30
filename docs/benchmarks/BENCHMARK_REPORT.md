# Minefolio 微基准报告

> 本报告由 `scripts/benchmark.sh` 自动生成。微基准只测量纯计算路径，**不能**用于推断端到端 HTTP 吞吐或常驻内存。

## 运行环境

- 日期（UTC）：2026-11-30 10:43:25
- 内核：Linux 6.12.108-1-MANJARO x86_64 GNU/Linux
- CPU：Intel(R) Core(TM) i7-8550U CPU @ 1.80GHz
- 编译器：cc (GCC) 16.2.1 20260810
- 迭代次数/轮：200000（每基准 3 轮取中位数）

## 结果

```text
# Minefolio decimal micro-benchmark
iterations_per_round=200000 rounds=3

## core/financial/decimal.c

| benchmark | ns/op |
| :--- | ---: |
| decimal_add            |      10.20 |
| decimal_sub            |      12.65 |
| decimal_mul            |      19.53 |
| decimal_div            |     132.69 |
| decimal_round(HALF_EVEN) |      35.64 |
| decimal_from_string    |      72.64 |
| decimal_to_string      |     227.31 |
# Minefolio ledger math micro-benchmark
iterations_per_round=200000 rounds=3

## core/ledger/ledger_math.c

| benchmark | ns/op |
| :--- | ---: |
| ledger_calc_buy_position |     200.89 |
| ledger_calc_sell_position |     539.66 |
| ledger_calc_unrealized_pnl |     139.53 |
```

## 复现

```bash
./scripts/benchmark.sh
# 或指定迭代次数：MINEFOLIO_BENCH_ITERS=1000000 ./scripts/benchmark.sh
```
