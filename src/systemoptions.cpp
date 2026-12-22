#include "systemoptions.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>

#include <windows.h>

namespace SystemOptions {
namespace {
constexpr auto kTaskName = L"SnapTrans AutoStart";
constexpr auto kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr auto kRegValue = L"SnapTrans";

bool deleteAdminTask()
{
    // 直接尝试删除（可能因权限不足失败，忽略）
    QProcess p;
    p.start(QStringLiteral("schtasks"),
            {QStringLiteral("/Delete"), QStringLiteral("/TN"), QString::fromWCharArray(kTaskName),
             QStringLiteral("/F")});
    p.waitForFinished(8000);
    return p.exitCode() == 0;
}

bool createAdminTask(const QString& exePath)
{
    deleteAdminTask();
    const QString tr = QStringLiteral("\"") + exePath + QStringLiteral("\"");
    QProcess p;
    p.start(QStringLiteral("schtasks"),
            {QStringLiteral("/Create"), QStringLiteral("/TN"), QString::fromWCharArray(kTaskName),
             QStringLiteral("/TR"), tr, QStringLiteral("/SC"), QStringLiteral("ONLOGON"),
             QStringLiteral("/RL"), QStringLiteral("HIGHEST"), QStringLiteral("/F")});
    p.waitForFinished(8000);
    return p.exitCode() == 0;
}

// 通过 UAC 提权执行一条命令（用户确认后生效）
void runElevated(const QString& command, const QString& args)
{
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = (LPCWSTR)command.utf16();
    sei.lpParameters = (LPCWSTR)args.utf16();
    sei.nShow = SW_HIDE;
    ShellExecuteExW(&sei);
}
} // namespace

QString applyAutoStart(const QString& mode, const QString& exePath)
{
    QSettings reg(QStringLiteral("HKEY_CURRENT_USER\\") + QString::fromWCharArray(kRunKey),
                  QSettings::NativeFormat);

    if (mode == QLatin1String("user")) {
        reg.setValue(QString::fromWCharArray(kRegValue),
                     QStringLiteral("\"") + exePath + QStringLiteral("\""));
        deleteAdminTask();
        return {};
    }
    if (mode == QLatin1String("admin")) {
        reg.remove(QString::fromWCharArray(kRegValue));
        if (createAdminTask(exePath))
            return {};
        // 无管理员权限直接创建失败 → 提权重试（弹一次 UAC）
        const QString args = QStringLiteral(
            "/Create /TN \"%1\" /TR \"\\\"%2\\\"\" /SC ONLOGON /RL HIGHEST /F")
                                 .arg(QString::fromWCharArray(kTaskName), exePath);
        runElevated(QStringLiteral("schtasks.exe"), args);
        return {}; // 用户可能在 UAC 中拒绝，此时静默失败
    }
    // off
    reg.remove(QString::fromWCharArray(kRegValue));
    deleteAdminTask();
    return {};
}

QString backupsDir(const QString& configPath)
{
    return QFileInfo(configPath).absolutePath() + QStringLiteral("/backups");
}

QString backupConfig(const QString& configPath, int keep)
{
    if (!QFile::exists(configPath))
        return {};
    const QString dir = backupsDir(configPath);
    QDir().mkpath(dir);

    const QString name = QStringLiteral("config_%1.ini")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    const QString dest = dir + QLatin1Char('/') + name;
    if (!QFile::copy(configPath, dest))
        return {};

    // 清理旧备份，保留最近 keep 份
    QDir d(dir, QStringLiteral("config_*.ini"), QDir::Time, QDir::Files);
    const auto files = d.entryList();
    for (int i = keep; i < files.size(); ++i)
        d.remove(files.at(i));
    return dest;
}

void restartAsAdmin(const QString& exePath)
{
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = (LPCWSTR)exePath.utf16();
    sei.nShow = SW_SHOW;
    ShellExecuteExW(&sei);
}

} // namespace SystemOptions
