#pragma once
#include <QString>

// Windows 系统集成操作：开机自启动 / 配置备份 / 管理员重启
namespace SystemOptions {

// 应用自启动设置。返回空串成功，否则返回错误描述。
// mode: off | user | admin
QString applyAutoStart(const QString& mode, const QString& exePath);

// 配置备份：复制到 <config目录>/backups/config_yyyyMMdd_HHmmss.ini，
// 保留最近 keep 份。返回备份文件路径（失败返回空串）。
QString backupConfig(const QString& configPath, int keep = 10);
QString backupsDir(const QString& configPath);

// 以管理员身份重启本程序（触发一次 UAC 弹窗），成功则当前进程应退出
void restartAsAdmin(const QString& exePath);

} // namespace SystemOptions
