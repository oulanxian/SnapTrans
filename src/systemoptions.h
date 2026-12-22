#pragma once
#include <QString>

// 系统集成操作：开机自启动 / 配置备份 / 管理员重启（三端）
//
// 自启动实现：
//   Windows user  = HKCU Run 注册表；admin = 计划任务（最高权限，登录免 UAC）
//   macOS   user  = ~/Library/LaunchAgents/com.snaptrans.app.plist
//   Linux   user  = $XDG_CONFIG_HOME/autostart/snaptrans.desktop
//   admin 仅 Windows 支持，其它平台返回错误且不触碰现有自启项。
namespace SystemOptions {

// 应用自启动设置。返回空串成功，否则返回汇总的错误描述（多项失败逐条列出）。
// mode: off | user | admin（大小写不敏感；非法值返回错误且不删除现有自启）。
// allowElevation=false 时不弹 UAC（启动时校准路径用）：需要提权才能完成
// 的部分只报告、不执行。已是目标状态时直接成功，不重复创建/不弹 UAC。
QString applyAutoStart(const QString& mode, const QString& exePath,
                       bool allowElevation = true);

// 配置备份：复制到 <config目录>/backups/config_yyyyMMdd_HHmmss_zzz.ini
// （同秒多次备份不冲突），保留最近 keep 份，文件权限收紧为仅当前用户。
// 备份含翻译密钥明文，调用方应在界面上提示。返回备份路径（失败空串）。
QString backupConfig(const QString& configPath, int keep = 10);
QString backupsDir(const QString& configPath);

// 以管理员身份重启本程序（仅 Windows，触发一次 UAC）。
// 返回 true 表示新进程已成功启动，当前进程此时才应退出；
// 返回 false 表示用户拒绝 UAC / 启动失败 / 平台不支持，当前进程应继续运行，
// error 给出原因。新进程带 --wait-for-previous-instance 参数，
// 会等待旧进程释放单实例通道后再接管，不会因旧实例未退而自杀。
bool restartAsAdmin(const QString& exePath, QString* error = nullptr);

// 当前平台是否支持管理员重启 / admin 自启（仅 Windows）。
bool supportsAdminElevation();

} // namespace SystemOptions
