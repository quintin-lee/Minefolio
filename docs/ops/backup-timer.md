# 定时备份与失败告警

`scripts/backup.sh` 负责生成一致性备份（SQLite `sqlite3.backup()` 快照 / PostgreSQL `pg_dump -Fc`），
支持 `--keep` 轮转、`--include-im` 卷备份与 `--dry-run`。

本文档提供**定时化**与**失败告警**两种接线方式。

---

## 一、systemd timer（推荐，适用于 Linux 宿主机 / 群晖 NAS 支持 systemd 的环境）

1. 按实际部署目录修改 `scripts/systemd/minefolio-backup.service` 中的 `MINEFOLIO_DEPLOY_DIR`。
2. 复制到系统单元目录：

```bash
sudo cp scripts/systemd/minefolio-backup.service /etc/systemd/system/
sudo cp scripts/systemd/minefolio-backup.timer   /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now minefolio-backup.timer
```

3. 验证：

```bash
systemctl list-timers minefolio-backup.timer   # 看下次触发时间
sudo systemctl start minefolio-backup.service  # 立即跑一次
journalctl -u minefolio-backup.service -n 50   # 看输出
```

> 默认每天 03:30 触发，`Persistent=true` 表示关机期间错过的任务开机后补齐。
> 群晖 DSM 支持通过 **控制面板 → 任务计划 → 新增 → 计划的任务 → 用户定义的脚本** 跑 `backup.sh`，
> 效果等价，见下方 cron 方式。

### 可选：通过环境文件覆盖默认值

```bash
sudo mkdir -p /etc/minefolio
sudo tee /etc/minefolio/backup.env >/dev/null <<'EOF'
MINEFOLIO_BACKUP_KEEP=14
MINEFOLIO_ALERT_WEBHOOK=https://your.webhook/endpoint
EOF
sudo chmod 600 /etc/minefolio/backup.env
```

---

## 二、cron / 群晖任务计划

```cron
# 每天 03:30 备份，保留 14 份
30 3 * * * cd /volume3/Synology/docker/minefolio && MINEFOLIO_BACKUP_KEEP=14 /bin/bash scripts/backup.sh >> /var/log/minefolio-backup.log 2>&1
```

群晖 DSM：**控制面板 → 任务计划 → 新增 → 计划的任务 → 用户定义的脚本**，命令填上面的
`cd ... && ... scripts/backup.sh`，时间选每天 03:30。

---

## 三、失败告警

`backup.sh` 在退出码非 0 时，若设置了 `MINEFOLIO_ALERT_WEBHOOK`，会向该地址 POST 一段 JSON：

```json
{"type":"backup_failed","exit_code":1,"host":"nas-hostname","ts":"2026-01-01T03:30:12Z"}
```

把 `MINEFOLIO_ALERT_WEBHOOK` 写进 `.env`（或 `/etc/minefolio/backup.env`）即可接入任意 webhook
接收端（IM gateway、企业微信、钉钉、Slack 中转入）。

告警投递失败**不会**影响备份脚本自身的退出码（`curl ... || true`）。

---

## 四、恢复与校验

- 校验备份完整性：`cd <备份目录> && sha256sum -c checksums.sha256`
- 恢复：`./scripts/restore.sh latest --yes`（默认先自动备份当前状态；详见 `scripts/restore.sh --help`）
- 轮转保留的份数由 `--keep`（默认 7）或 `MINEFOLIO_BACKUP_KEEP` 控制，`0` 表示不清理。
