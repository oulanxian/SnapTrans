#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMessageBox>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>
#include <QtGlobal>

#include "appcontroller.h"
#include "appsettings.h"
#include "crashlog.h"
#include "uistyle.h"

namespace {

// 单实例通道名（按用户隔离；Windows 为命名管道，mac/Linux 为 Unix socket）
QString singleInstanceName()
{
    QString user = qEnvironmentVariable("USERNAME");
    if (user.isEmpty())
        user = qEnvironmentVariable("USER");
    user.removeIf([](QChar c) { return !c.isLetterOrNumber() && c != QLatin1Char('-'); });
    return QStringLiteral("SnapTrans.SingleInstance")
        + (user.isEmpty() ? QString() : QLatin1Char('.') + user);
}

// 尝试通知已有实例打开小窗；连得上返回 true（本进程应退出）。
bool notifyExistingInstance(const QString& name)
{
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(400))
        return false;
    socket.write("show\n");
    socket.flush();
    socket.waitForBytesWritten(400);
    socket.disconnectFromServer();
    return true;
}

// 日志轮转：log.txt 超过上限时轮转为 log.1.txt … log.3.txt
constexpr qint64 kLogMaxBytes = 2 * 1024 * 1024;
constexpr int kLogKeep = 3;

void rotateLog(const QString& path)
{
    if (QFileInfo(path).size() < kLogMaxBytes)
        return;
    const QFileInfo fi(path);
    const QString base = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName();
    const QString suffix = fi.suffix().isEmpty() ? QString() : QLatin1Char('.') + fi.suffix();
    QFile::remove(base + QStringLiteral(".%1").arg(kLogKeep) + suffix);
    for (int i = kLogKeep - 1; i >= 1; --i)
        QFile::rename(base + QStringLiteral(".%1").arg(i) + suffix,
                      base + QStringLiteral(".%1").arg(i + 1) + suffix);
    QFile::rename(path, base + QStringLiteral(".1") + suffix);
}

void logMessageHandler(QtMsgType type, const QMessageLogContext&, const QString& msg)
{
    static QMutex mutex;
    QMutexLocker lock(&mutex);
    static QFile file;
    static QString path;
    if (path.isEmpty()) {
        path = AppSettings().logPath(); // 配置路径已在启动时锁定，不漂移
        QDir().mkpath(QFileInfo(path).absolutePath());
        rotateLog(path);
        file.setFileName(path);
        file.open(QIODevice::Append | QIODevice::Text);
    }
    if (file.isOpen()) {
        if (file.size() >= kLogMaxBytes) {
            file.close();
            rotateLog(path);
            file.open(QIODevice::WriteOnly | QIODevice::Text);
        }
        if (file.isOpen()) {
            const char* level = type == QtWarningMsg ? "WARN"
                : type == QtCriticalMsg || type == QtFatalMsg ? "ERROR"
                : type == QtDebugMsg ? "DEBUG" : "INFO";
            file.write(QStringLiteral("[%1] [%2] %3\n")
                           .arg(QDateTime::currentDateTime().toString(Qt::ISODate),
                                QString::fromLatin1(level), msg)
                           .toUtf8());
            file.flush();
        }
    }
}

} // namespace

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("SnapTrans"));
    QApplication::setOrganizationName(QStringLiteral("SnapTrans"));
    QApplication::setApplicationVersion(QStringLiteral("0.3.0"));
    // 统一所有界面的视觉风格（Fusion + 浅蓝青主题 + 素净卡片）
    UiStyle::apply(app);
    QApplication::setWindowIcon(UiStyle::appIcon());
    // 托盘常驻程序：关闭文字翻译 / OCR / 设置 / 结果面板等窗口时不应退出进程
    QApplication::setQuitOnLastWindowClosed(false);

    // 启动即锁定配置路径（便携/应用数据二选一，之后不再漂移）
    AppSettings().configPath();
    // 崩溃捕获最先安装：之后任何未处理异常 / 致命信号都会留下
    // log.txt 的 [CRASH] 行与 crash/ 下的 minidump（Windows）/调用栈（Unix）
    CrashLog::install();
    qInstallMessageHandler(logMessageHandler);

    const QStringList args = QApplication::arguments();
    const bool waitForPrevious = args.contains(QStringLiteral("--wait-for-previous-instance"));
    const QString instanceName = singleInstanceName();

    // 单实例：已有实例在跑则通知它打开小窗，本进程退出。
    // 管理员重启的新进程带 --wait-for-previous-instance：等旧进程退出、
    // 通道释放后再接管（最多约 10 秒），不会与旧进程双双退出。
    AppController controller;
    QLocalServer server;
    bool listening = false;
    for (int attempt = 0; attempt < (waitForPrevious ? 50 : 1); ++attempt) {
        if (notifyExistingInstance(instanceName)) {
            if (!waitForPrevious)
                return 0;
            QThread::msleep(200);
            continue;
        }
        QLocalServer::removeServer(instanceName); // 清理崩溃残留的 socket 文件
        if (server.listen(instanceName)) {
            listening = true;
            break;
        }
        if (!waitForPrevious)
            break;
        QThread::msleep(200);
    }
    if (!listening) {
        // 仍连不上也听不了：已有实例大概率在运行，提示后退出，避免双开抢热键。
        if (notifyExistingInstance(instanceName))
            return 0;
        QMessageBox::information(nullptr, QStringLiteral("SnapTrans"),
                                 QStringLiteral("SnapTrans 已在运行，请查看系统托盘。"));
        return 0;
    }
    QObject::connect(&server, &QLocalServer::newConnection, &controller, [&server, &controller] {
        while (QLocalSocket* socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::readyRead, socket, [socket, &controller] {
                if (socket->readAll().contains("show"))
                    controller.showMainWindow();
            });
            QObject::connect(socket, &QLocalSocket::disconnected, socket,
                             &QObject::deleteLater);
        }
    });

    controller.start();
    return app.exec();
}
