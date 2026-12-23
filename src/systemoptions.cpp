#include "systemoptions.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>

#include <string>

#if defined(Q_OS_WIN)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>
#endif

namespace SystemOptions {
namespace {

QString normalizeMode(const QString& mode)
{
    const QString m = mode.trimmed().toLower();
    if (m == QLatin1String("off") || m == QLatin1String("false") || m == QLatin1String("0"))
        return QStringLiteral("off");
    if (m == QLatin1String("user") || m == QLatin1String("true") || m == QLatin1String("1"))
        return QStringLiteral("user");
    if (m == QLatin1String("admin"))
        return QStringLiteral("admin");
    return QString(); // 非法
}

bool writeFileAtomic(const QString& path, const QByteArray& data, QString* error)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        if (error)
            *error = QStringLiteral("无法创建目录：%1")
                         .arg(QDir::toNativeSeparators(QFileInfo(path).absolutePath()));
        return false;
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        if (error)
            *error = QStringLiteral("无法写入 %1（%2）")
                         .arg(QDir::toNativeSeparators(path), f.errorString());
        return false;
    }
    return true;
}

#if defined(Q_OS_WIN)
constexpr auto kTaskName = L"SnapTrans AutoStart";
const QString kRunKey = QStringLiteral(
    "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");
const QString kRegValue = QStringLiteral("SnapTrans");

QString quoted(const QString& path)
{
    return QLatin1Char('"') + path + QLatin1Char('"');
}

// 运行 schtasks，返回退出码；启动失败返回 -1，output 带合并输出。
int runSchtasks(const QStringList& args, QString* output = nullptr)
{
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(QStringLiteral("schtasks.exe"), args);
    if (!p.waitForStarted(8000))
        return -1;
    if (!p.waitForFinished(15000)) {
        p.kill();
        p.waitForFinished(2000);
        return -1;
    }
    if (output)
        *output = QString::fromLocal8Bit(p.readAll()).trimmed();
    return p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
}

bool adminTaskExists()
{
    return runSchtasks({QStringLiteral("/Query"), QStringLiteral("/TN"),
                        QString::fromWCharArray(kTaskName)})
        == 0;
}

// 计划任务当前指向的 exe（查不到返回空）
QString adminTaskExePath()
{
    QString xml;
    if (runSchtasks({QStringLiteral("/Query"), QStringLiteral("/TN"),
                     QString::fromWCharArray(kTaskName), QStringLiteral("/XML")},
                    &xml)
        != 0)
        return QString();
    const int begin = xml.indexOf(QStringLiteral("<Command>"));
    const int end = xml.indexOf(QStringLiteral("</Command>"));
    if (begin < 0 || end <= begin)
        return QString();
    return xml.mid(begin + 9, end - begin - 9).trimmed().remove(QLatin1Char('"'));
}

// 通过 UAC 提权执行命令并等待完成。返回 true 且 exitCode 为进程退出码；
// 用户拒绝 UAC / 启动失败返回 false 并给出原因。
bool runElevated(const QString& command, const QString& args, int* exitCode, QString* error)
{
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    const std::wstring file = command.toStdWString();
    const std::wstring params = args.toStdWString();
    sei.lpFile = file.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        const DWORD err = GetLastError();
        if (error)
            *error = err == ERROR_CANCELLED
                ? QStringLiteral("用户取消了管理员授权（UAC）")
                : QStringLiteral("提权启动失败（错误码 %1）").arg(err);
        return false;
    }
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 30000);
        DWORD code = 1;
        GetExitCodeProcess(sei.hProcess, &code);
        CloseHandle(sei.hProcess);
        if (exitCode)
            *exitCode = int(code);
    } else if (exitCode) {
        *exitCode = 0;
    }
    return true;
}

// 删除最高权限计划任务：不存在视为成功；直接删失败时走提权删并验证。
QString deleteAdminTask(bool allowElevation)
{
    if (!adminTaskExists())
        return QString();
    if (runSchtasks({QStringLiteral("/Delete"), QStringLiteral("/TN"),
                     QString::fromWCharArray(kTaskName), QStringLiteral("/F")})
            == 0
        && !adminTaskExists())
        return QString();
    if (!allowElevation)
        return QStringLiteral("管理员自启计划任务仍存在，删除需要管理员授权"
                              "（可在设置中保存一次以完成）");
    int code = -1;
    QString err;
    const QString args = QStringLiteral("/Delete /TN \"%1\" /F")
                             .arg(QString::fromWCharArray(kTaskName));
    if (!runElevated(QStringLiteral("schtasks.exe"), args, &code, &err))
        return QStringLiteral("删除管理员自启计划任务失败：%1").arg(err);
    if (code != 0 || adminTaskExists())
        return QStringLiteral("删除管理员自启计划任务失败（schtasks 退出码 %1），"
                              "开机时可能仍会以管理员身份启动")
            .arg(code);
    return QString();
}

// 创建/校准最高权限计划任务；已指向当前 exe 时不做任何事（不弹 UAC）。
QString ensureAdminTask(const QString& exePath, bool allowElevation)
{
    if (adminTaskExists()
        && QFileInfo(adminTaskExePath()).absoluteFilePath()
               == QFileInfo(exePath).absoluteFilePath())
        return QString();
    const QStringList createArgs = {QStringLiteral("/Create"), QStringLiteral("/TN"),
                                    QString::fromWCharArray(kTaskName),
                                    QStringLiteral("/TR"), quoted(exePath),
                                    QStringLiteral("/SC"), QStringLiteral("ONLOGON"),
                                    QStringLiteral("/RL"), QStringLiteral("HIGHEST"),
                                    QStringLiteral("/F")};
    if (runSchtasks(createArgs) == 0 && adminTaskExists())
        return QString();
    if (!allowElevation)
        return QStringLiteral("管理员自启计划任务需要更新（程序路径已变化），"
                              "但启动校准不弹 UAC；请在设置中保存一次以完成");
    int code = -1;
    QString err;
    const QString args = QStringLiteral(
                             "/Create /TN \"%1\" /TR \"\\\"%2\\\"\" /SC ONLOGON /RL HIGHEST /F")
                             .arg(QString::fromWCharArray(kTaskName), exePath);
    if (!runElevated(QStringLiteral("schtasks.exe"), args, &code, &err))
        return QStringLiteral("创建管理员自启计划任务失败：%1").arg(err);
    if (code != 0 || !adminTaskExists())
        return QStringLiteral("创建管理员自启计划任务失败（schtasks 退出码 %1）").arg(code);
    return QString();
}

QString applyAutoStartWindows(const QString& mode, const QString& exePath, bool allowElevation)
{
    QStringList errors;
    QSettings reg(kRunKey, QSettings::NativeFormat);
    const QString current = reg.value(kRegValue).toString();

    if (mode == QLatin1String("user")) {
        if (current != quoted(exePath)) {
            reg.setValue(kRegValue, quoted(exePath));
            reg.sync();
            if (reg.status() != QSettings::NoError)
                errors << QStringLiteral("写入开机自启注册表失败");
        }
        const QString e = deleteAdminTask(allowElevation);
        if (!e.isEmpty())
            errors << e;
    } else if (mode == QLatin1String("admin")) {
        if (!current.isEmpty()) {
            reg.remove(kRegValue);
            reg.sync();
            if (reg.status() != QSettings::NoError)
                errors << QStringLiteral("移除注册表自启失败，可能与计划任务双启动");
        }
        const QString e = ensureAdminTask(exePath, allowElevation);
        if (!e.isEmpty())
            errors << e;
    } else { // off
        if (!current.isEmpty()) {
            reg.remove(kRegValue);
            reg.sync();
            if (reg.status() != QSettings::NoError)
                errors << QStringLiteral("移除注册表自启失败");
        }
        const QString e = deleteAdminTask(allowElevation);
        if (!e.isEmpty())
            errors << e;
    }
    return errors.join(QStringLiteral("；"));
}
#elif defined(Q_OS_MACOS)
QString launchAgentPath()
{
    return QDir::homePath() + QStringLiteral("/Library/LaunchAgents/com.snaptrans.app.plist");
}

QString xmlEscape(const QString& s)
{
    QString r = s;
    r.replace(QLatin1Char('&'), QStringLiteral("&amp;"))
        .replace(QLatin1Char('<'), QStringLiteral("&lt;"))
        .replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    return r;
}

QString applyAutoStartMac(const QString& mode, const QString& exePath)
{
    const QString path = launchAgentPath();
    if (mode == QLatin1String("off")) {
        if (QFile::exists(path) && !QFile::remove(path))
            return QStringLiteral("删除 LaunchAgent 失败：%1").arg(QDir::toNativeSeparators(path));
        return QString();
    }
    // user：写入 LaunchAgent（路径变化时校准重写）
    const QString plist = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n<dict>\n"
        "  <key>Label</key><string>com.snaptrans.app</string>\n"
        "  <key>ProgramArguments</key>\n  <array><string>%1</string></array>\n"
        "  <key>RunAtLoad</key><true/>\n"
        "</dict>\n</plist>\n")
                              .arg(xmlEscape(exePath));
    QFile existing(path);
    if (existing.open(QIODevice::ReadOnly)
        && existing.readAll() == plist.toUtf8())
        return QString(); // 已是目标状态
    QString err;
    if (!writeFileAtomic(path, plist.toUtf8(), &err))
        return QStringLiteral("写入开机自启（LaunchAgent）失败：%1").arg(err);
    return QString();
}
#else // Linux 及其它
QString autostartDesktopPath()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.config");
    return dir + QStringLiteral("/autostart/snaptrans.desktop");
}

QString applyAutoStartLinux(const QString& mode, const QString& exePath)
{
    const QString path = autostartDesktopPath();
    if (mode == QLatin1String("off")) {
        if (QFile::exists(path) && !QFile::remove(path))
            return QStringLiteral("删除自启文件失败：%1").arg(QDir::toNativeSeparators(path));
        return QString();
    }
    QString exec = exePath;
    exec.replace(QLatin1Char('\\'), QStringLiteral("\\\\"))
        .replace(QLatin1Char('"'), QStringLiteral("\\\""))
        .replace(QLatin1Char('%'), QStringLiteral("%%"));
    const QString desktop = QStringLiteral(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=SnapTrans\n"
        "Comment=截图 / OCR / 翻译\n"
        "Exec=\"%1\"\n"
        "Icon=snaptrans\n"
        "Terminal=false\n"
        "Categories=Utility;\n"
        "X-GNOME-Autostart-enabled=true\n")
                                .arg(exec);
    QFile existing(path);
    if (existing.open(QIODevice::ReadOnly)
        && existing.readAll() == desktop.toUtf8())
        return QString();
    QString err;
    if (!writeFileAtomic(path, desktop.toUtf8(), &err))
        return QStringLiteral("写入开机自启文件失败：%1").arg(err);
    return QString();
}
#endif

} // namespace

bool supportsAdminElevation()
{
#if defined(Q_OS_WIN)
    return true;
#else
    return false;
#endif
}

QString applyAutoStart(const QString& mode, const QString& exePath, bool allowElevation)
{
    const QString normalized = normalizeMode(mode);
    if (normalized.isEmpty())
        return QStringLiteral("autoStart 配置值“%1”无效（应为 off / user / admin），"
                              "现有自启设置未做任何改动")
            .arg(mode.trimmed());
    if (normalized == QLatin1String("admin") && !supportsAdminElevation())
        return QStringLiteral("admin 自启仅 Windows 支持，当前平台现有自启设置未做改动");
#if defined(Q_OS_WIN)
    return applyAutoStartWindows(normalized, exePath, allowElevation);
#elif defined(Q_OS_MACOS)
    Q_UNUSED(allowElevation);
    return applyAutoStartMac(normalized, exePath);
#else
    Q_UNUSED(allowElevation);
    return applyAutoStartLinux(normalized, exePath);
#endif
}

QString backupsDir(const QString& configPath)
{
    return QFileInfo(configPath).absolutePath() + QStringLiteral("/backups");
}

QString backupConfig(const QString& configPath, int keep)
{
    if (!QFile::exists(configPath))
        return QString();
    const QString dir = backupsDir(configPath);
    if (!QDir().mkpath(dir))
        return QString();

    const QString stamp = QDateTime::currentDateTime().toString(
        QStringLiteral("yyyyMMdd_HHmmss_zzz"));
    QString dest = dir + QStringLiteral("/config_%1.ini").arg(stamp);
    for (int i = 1; QFile::exists(dest); ++i)
        dest = dir + QStringLiteral("/config_%1_%2.ini").arg(stamp).arg(i);
    if (!QFile::copy(configPath, dest))
        return QString();
    // 备份含密钥明文：收紧权限
    QFile::setPermissions(dest, QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    QDir d(dir, QStringLiteral("config_*.ini"), QDir::Time, QDir::Files);
    const QStringList files = d.entryList();
    for (int i = qMax(keep, 0); i < files.size(); ++i)
        d.remove(files.at(i));
    return dest;
}

bool restartAsAdmin(const QString& exePath, QString* error)
{
    if (error)
        error->clear();
#if defined(Q_OS_WIN)
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    const std::wstring file = exePath.toStdWString();
    // 新进程等待旧进程释放单实例通道后再接管，避免双双退出。
    const std::wstring params = L"--wait-for-previous-instance";
    sei.lpFile = file.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOW;
    if (!ShellExecuteExW(&sei)) {
        const DWORD err = GetLastError();
        if (error)
            *error = err == ERROR_CANCELLED
                ? QStringLiteral("已取消管理员授权，程序继续以当前权限运行。")
                : QStringLiteral("以管理员身份启动失败（错误码 %1），程序继续运行。").arg(err);
        return false;
    }
    if (sei.hProcess)
        CloseHandle(sei.hProcess);
    return true;
#else
    Q_UNUSED(exePath);
    if (error)
        *error = QStringLiteral("以管理员身份重启仅 Windows 支持。");
    return false;
#endif
}

} // namespace SystemOptions
