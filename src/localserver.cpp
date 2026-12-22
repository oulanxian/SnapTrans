#include "localserver.h"

#include <cwchar>
#include <iterator>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QThread>
#include <QTimer>
#include <QUrl>

#ifdef Q_OS_WIN
#  include <windows.h>
#  include <tlhelp32.h>
#endif

namespace {
constexpr int kPollIntervalMs = 250;
constexpr int kStartTimeoutMs = 180000; // 大模型首次加载可能较慢
constexpr int kHealthTimeoutMs = 3000;

// 上次进程被强制结束（任务管理器/崩溃）时可能残留同目录的 llama-server.exe，启动前清理
void terminateStaleServers()
{
#ifdef Q_OS_WIN
    const QString target = QDir::cleanPath(QCoreApplication::applicationDirPath()
                                           + QStringLiteral("/llama/llama-server.exe"));
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return;
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"llama-server.exe") != 0)
                continue;
            HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE,
                                    pe.th32ProcessID);
            if (!hp)
                continue;
            wchar_t buf[MAX_PATH * 2];
            DWORD len = DWORD(std::size(buf));
            if (QueryFullProcessImageNameW(hp, 0, buf, &len)) {
                const QString path = QDir::cleanPath(QString::fromWCharArray(buf, int(len)));
                if (path.compare(target, Qt::CaseInsensitive) == 0)
                    TerminateProcess(hp, 0);
            }
            CloseHandle(hp);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
#endif
}
} // namespace

LocalServer* LocalServer::instance()
{
    static LocalServer* s = nullptr;
    if (!s) {
        QCoreApplication* app = QCoreApplication::instance();
        s = new LocalServer(app);
        if (app) {
            LocalServer* srv = s;
            QObject::connect(app, &QCoreApplication::aboutToQuit, srv, [srv] { srv->shutdown(); });
        }
    }
    return s;
}

LocalServer::LocalServer(QObject* parent)
    : QObject(parent)
{
    m_healthNam = new QNetworkAccessManager(this);
    m_healthNam->setProxy(QNetworkProxy(QNetworkProxy::NoProxy)); // 本机回环，绕过系统/全局代理
    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(kPollIntervalMs);
    connect(m_pollTimer, &QTimer::timeout, this, &LocalServer::pollHealth);
}

LocalServer::~LocalServer()
{
    stopProcess();
}

QString LocalServer::runtimeDir()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/llama");
}

QString LocalServer::serverExePath()
{
    return runtimeDir() + QStringLiteral("/llama-server.exe");
}

QString LocalServer::defaultModelName()
{
    return QStringLiteral("models/Hy-MT3-1.8B-Q4_K_M.gguf");
}

int LocalServer::effectiveThreads(int configured)
{
    if (configured > 0)
        return qBound(1, configured, 32);
    return qBound(4, QThread::idealThreadCount() / 2, 12);
}

QString LocalServer::resolveModelPath(const QString& configured)
{
    QString p = configured.trimmed();
    if (p.isEmpty())
        p = defaultModelName();
    p.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (QDir::isAbsolutePath(p))
        return QDir::cleanPath(p);

    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList bases{appDir, appDir + QStringLiteral("/.."), QDir::currentPath()};
    for (const QString& base : bases) {
        const QString cand = QDir::cleanPath(QDir(base).absoluteFilePath(p));
        if (QFileInfo::exists(cand))
            return cand;
    }
    return QDir::cleanPath(QDir(appDir).absoluteFilePath(p));
}

void LocalServer::acquire(const QString& modelPath, int threads, ReadyFn cb)
{
    const QString model = resolveModelPath(modelPath);
    const int th = effectiveThreads(threads);
    m_waiters.append(cb);

    if (m_ready && m_proc && m_proc->state() == QProcess::Running
        && model == m_modelPath && th == m_threads) {
        const QList<ReadyFn> fns = m_waiters;
        m_waiters.clear();
        const int port = m_port;
        QTimer::singleShot(0, this, [this, fns, port] { deliver(fns, port, QString()); });
        return;
    }
    if (m_starting && model == m_modelPath && th == m_threads)
        return; // 正在启动同一配置，等当前启动完成即可

    // 运行中/启动中的是旧配置：停掉后按新配置重启
    stopProcess();
    m_modelPath = model;
    m_threads = th;

    QString error;
    if (!QFileInfo::exists(model)) {
        error = QStringLiteral("未找到本地翻译模型：%1\n请在「设置 → 翻译」中检查模型路径（默认 %2）")
                    .arg(QDir::toNativeSeparators(model), defaultModelName());
    } else if (!QFileInfo::exists(serverExePath())) {
        error = QStringLiteral("未找到本地翻译运行时：%1\n请确认程序目录下的 llama 文件夹完整")
                    .arg(QDir::toNativeSeparators(serverExePath()));
    }
    if (!error.isEmpty()) {
        const QList<ReadyFn> fns = m_waiters;
        m_waiters.clear();
        QTimer::singleShot(0, this, [this, fns, error] { deliver(fns, 0, error); });
        return;
    }

    start(model, th);
}

void LocalServer::start(const QString& modelPath, int threads)
{
    stopProcess();
    terminateStaleServers();

    int port = 0;
    {
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, 0))
            port = int(probe.serverPort());
        probe.close();
    }
    if (port <= 0)
        port = 18080 + int(QRandomGenerator::global()->bounded(1000));

    m_port = port;
    m_starting = true;
    m_ready = false;
    m_waitedMs = 0;
    m_lastError.clear();

    m_proc = new QProcess(this);
    m_proc->setWorkingDirectory(runtimeDir());
    m_proc->setStandardOutputFile(QProcess::nullDevice());
    m_proc->setStandardErrorFile(QCoreApplication::applicationDirPath() + QStringLiteral("/llama-server.log"),
                                 QIODevice::Truncate);
#ifdef Q_OS_WIN
    m_proc->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags |= CREATE_NO_WINDOW; // 不弹出控制台窗口
    });
#endif
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (m_starting && e == QProcess::FailedToStart) {
            finish(false, QStringLiteral("无法启动本地翻译服务：%1")
                              .arg(QDir::toNativeSeparators(serverExePath())));
        }
    });
    connect(m_proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                if (m_starting) {
                    finish(false, QStringLiteral("本地翻译服务启动失败（退出码 %1），详情见程序目录下 llama-server.log")
                                      .arg(code));
                } else if (m_ready) {
                    m_ready = false; // 进程意外退出：下次请求会自动重启
                }
            });

    const QStringList args{
        QStringLiteral("-m"), modelPath,
        QStringLiteral("--host"), QStringLiteral("127.0.0.1"),
        QStringLiteral("--port"), QString::number(port),
        QStringLiteral("-t"), QString::number(threads),
        QStringLiteral("-c"), QStringLiteral("8192"),
        QStringLiteral("--no-webui"),
    };
    m_proc->start(serverExePath(), args);
    m_pollTimer->start();
}

void LocalServer::pollHealth()
{
    if (!m_starting) {
        m_pollTimer->stop();
        return;
    }
    if (!m_proc || m_proc->state() != QProcess::Running)
        return; // finished 信号会处理失败
    m_waitedMs += kPollIntervalMs;
    if (m_waitedMs > kStartTimeoutMs) {
        finish(false, QStringLiteral("本地翻译服务启动超时（%1 秒），详情见程序目录下 llama-server.log")
                          .arg(kStartTimeoutMs / 1000));
        return;
    }
    if (m_healthReply)
        return; // 上一次探测尚未返回

    QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:%1/health").arg(m_port)));
    req.setTransferTimeout(kHealthTimeoutMs);
    QNetworkReply* reply = m_healthNam->get(req);
    m_healthReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_healthReply == reply)
            m_healthReply = nullptr;
        reply->deleteLater();
        if (!m_starting)
            return;
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonObject obj = QJsonDocument::fromJson(reply->readAll()).object();
        if (http == 200 && obj.value(QStringLiteral("status")).toString() == QLatin1String("ok"))
            finish(true, QString());
    });
}

void LocalServer::finish(bool ok, const QString& error)
{
    m_pollTimer->stop();
    m_starting = false;
    m_ready = ok;
    m_lastError = error;
    const int port = ok ? m_port : 0;
    if (!ok)
        stopProcess();

    const QList<ReadyFn> fns = m_waiters;
    m_waiters.clear();
    QTimer::singleShot(0, this, [this, fns, port, error] { deliver(fns, port, error); });
}

void LocalServer::stopProcess()
{
    m_pollTimer->stop();
    m_starting = false;
    m_ready = false;
    if (m_healthReply) {
        QNetworkReply* r = m_healthReply;
        m_healthReply = nullptr;
        r->abort();
        r->deleteLater();
    }
    if (m_proc) {
        QProcess* p = m_proc;
        m_proc = nullptr;
        p->disconnect(this);
        if (p->state() != QProcess::NotRunning) {
            p->kill();
            p->waitForFinished(3000);
        }
        p->deleteLater();
    }
}

void LocalServer::deliver(const QList<ReadyFn>& fns, int port, const QString& error)
{
    for (const ReadyFn& fn : fns) {
        if (fn)
            fn(port, error);
    }
}

void LocalServer::shutdown()
{
    stopProcess();
    m_waiters.clear();
}
