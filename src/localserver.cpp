#include "localserver.h"

#include <cwchar>
#include <iterator>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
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
#include <QStandardPaths>
#include <QTcpServer>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QUuid>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <csignal>
#  include <unistd.h>
#  ifdef Q_OS_MACOS
#    include <libproc.h>
#    include <sys/proc_info.h>
#  endif
#endif

namespace {
constexpr int kPollIntervalMs = 250;
constexpr int kStartTimeoutMs = 180000; // 大模型首次加载可能较慢
constexpr int kHealthTimeoutMs = 3000;
constexpr int kProbeTimeoutMs = 2000;   // acquire 健康复查超时
constexpr qint64 kProbeSkipMs = 3000;   // 最近刚确认健康则跳过复查，避免频繁探测

bool envFlagEnabled(const char* name)
{
    const QString v = qEnvironmentVariable(name).trimmed();
    return !v.isEmpty() && v != QLatin1String("0")
        && v.compare(QLatin1String("false"), Qt::CaseInsensitive) != 0;
}

// 可写数据目录（日志、PID 记录）：装在 Program Files 时 exe 目录不可写，必须放这里
QString appDataDir()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath() + QStringLiteral("/SnapTrans");
    QDir().mkpath(dir);
    return dir;
}

QString pidRecordPath()
{
    return appDataDir() + QStringLiteral("/llama-server.pid");
}

// ---------------------------------------------------------------------------
// 残留进程记录：只清理自己上次启动并记录的 llama-server（PID + 创建时间 + exe
// 路径三者吻合才终止），不再按 exe 路径扫杀同目录的他人进程。
// ---------------------------------------------------------------------------
struct PidRecord {
    qint64 pid = 0;
    quint64 creation = 0;
    QString exe;
};

bool readPidRecord(PidRecord& rec)
{
    QFile f(pidRecordPath());
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
    if (lines.size() < 3)
        return false;
    bool okPid = false, okCreation = false;
    rec.pid = lines.at(0).trimmed().toLongLong(&okPid);
    rec.creation = lines.at(1).trimmed().toULongLong(&okCreation);
    rec.exe = QDir::cleanPath(lines.at(2).trimmed());
    return okPid && okCreation && rec.pid > 1 && rec.creation != 0 && !rec.exe.isEmpty();
}

void writePidRecord(qint64 pid, quint64 creation, const QString& exe)
{
    if (pid <= 1 || creation == 0)
        return;
    QFile f(pidRecordPath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return;
    f.write(QStringLiteral("%1\n%2\n%3\n")
                .arg(pid)
                .arg(creation)
                .arg(QDir::cleanPath(exe))
                .toUtf8());
}

void removePidRecordIfPid(qint64 pid)
{
    if (pid <= 0)
        return;
    PidRecord rec;
    if (readPidRecord(rec) && rec.pid == pid)
        QFile::remove(pidRecordPath());
}

// 查询进程身份：exe 路径 + 创建时间（平台原生刻度，仅用于与记录比对是否同一进程）
bool processIdentity(qint64 pid, QString& exePath, quint64& creation)
{
    exePath.clear();
    creation = 0;
    if (pid <= 1)
        return false;
#ifdef Q_OS_WIN
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!hp)
        return false;
    wchar_t buf[MAX_PATH * 2];
    DWORD len = DWORD(std::size(buf));
    bool ok = QueryFullProcessImageNameW(hp, 0, buf, &len) != FALSE;
    if (ok)
        exePath = QDir::cleanPath(QString::fromWCharArray(buf, int(len)));
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(hp, &created, &exited, &kernel, &user))
        creation = (quint64(created.dwHighDateTime) << 32) | quint64(created.dwLowDateTime);
    CloseHandle(hp);
    return ok && creation != 0;
#elif defined(Q_OS_LINUX)
    // /proc/<pid>/stat 第 22 字段 starttime；comm 可能含空格/括号，从最后一个 ')' 后数
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QString stat = QString::fromUtf8(f.readAll());
    const int close = stat.lastIndexOf(QLatin1Char(')'));
    if (close < 0)
        return false;
    const QStringList fields = stat.mid(close + 2).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    // fields[0] 是第 3 字段 state，starttime 是第 22 字段
    if (fields.size() <= 19)
        return false;
    bool ok = false;
    creation = fields.at(19).toULongLong(&ok);
    if (!ok || creation == 0)
        return false;
    exePath = QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).symLinkTarget();
    const QString deletedSuffix = QStringLiteral(" (deleted)");
    if (exePath.endsWith(deletedSuffix))
        exePath.chop(deletedSuffix.size());
    exePath = QDir::cleanPath(exePath);
    return !exePath.isEmpty();
#elif defined(Q_OS_MACOS)
    char buf[PROC_PIDPATHINFO_MAXSIZE];
    const int n = proc_pidpath(int(pid), buf, sizeof(buf));
    if (n <= 0)
        return false;
    exePath = QDir::cleanPath(QString::fromUtf8(buf, n));
    struct proc_bsdinfo info {};
    if (proc_pidinfo(int(pid), PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != int(sizeof(info)))
        return false;
    creation = quint64(info.pbi_start_tvsec) * 1000000ULL + quint64(info.pbi_start_tvusec);
    return creation != 0;
#else
    Q_UNUSED(pid)
    return false; // 无可靠身份校验的平台不做残留清理，宁可留残留也不误杀
#endif
}

bool terminatePid(qint64 pid)
{
    if (pid <= 1)
        return false;
#ifdef Q_OS_WIN
    HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(pid));
    if (!hp)
        return false;
    const bool ok = TerminateProcess(hp, 0) != FALSE;
    CloseHandle(hp);
    return ok;
#else
    return ::kill(pid_t(pid), SIGKILL) == 0;
#endif
}

// 上次进程被强制结束（任务管理器/崩溃）时可能残留自己启动的 llama-server，启动前清理
void cleanupStaleRecord(qint64 excludePid)
{
    PidRecord rec;
    if (!readPidRecord(rec))
        return;
    // 记录已失效（进程不存在 / PID 被复用 / 不是我们记录的那个）都删掉记录；
    // 只有身份完全吻合时才终止进程
    QFile::remove(pidRecordPath());
    if (rec.pid == excludePid || rec.pid == QCoreApplication::applicationPid())
        return;
    QString exe;
    quint64 creation = 0;
    if (!processIdentity(rec.pid, exe, creation))
        return;
#ifdef Q_OS_WIN
    const bool sameExe = exe.compare(rec.exe, Qt::CaseInsensitive) == 0;
#else
    const bool sameExe = exe == rec.exe;
#endif
    if (creation == rec.creation && sameExe)
        terminatePid(rec.pid);
}

QString logTail(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const qint64 size = f.size();
    if (size > 4096)
        f.seek(size - 4096);
    const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
    for (int i = lines.size() - 1; i >= 0; --i) {
        const QString line = lines.at(i).trimmed();
        if (!line.isEmpty())
            return line.left(300);
    }
    return {};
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
    m_shuttingDown = true;
    stopProcess(true);
    m_waiters.clear();
}

QString LocalServer::runtimeDir()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/llama");
}

QString LocalServer::serverExePath()
{
    // 允许用环境变量指定外部 llama-server（Linux/macOS 打包或开发调试时常用）
    const QString overridePath = qEnvironmentVariable("SNAPTRANS_LLAMA_SERVER").trimmed();
    if (!overridePath.isEmpty())
        return QDir::cleanPath(overridePath);
#ifdef Q_OS_WIN
    return runtimeDir() + QStringLiteral("/llama-server.exe");
#else
    return runtimeDir() + QStringLiteral("/llama-server");
#endif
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

    // 不默认查找当前工作目录（从任意目录启动可能加载到意料外的模型），
    // 仅当显式设置 SNAPTRANS_ALLOW_CWD_MODELS=1 时才包含 cwd（开发调试用）
    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList bases{appDir, appDir + QStringLiteral("/..")};
    if (envFlagEnabled("SNAPTRANS_ALLOW_CWD_MODELS"))
        bases << QDir::currentPath();
    for (const QString& base : bases) {
        const QString cand = QDir::cleanPath(QDir(base).absoluteFilePath(p));
        if (QFileInfo::exists(cand))
            return cand;
    }
    return QDir::cleanPath(QDir(appDir).absoluteFilePath(p));
}

QString LocalServer::logFilePath() const
{
    return appDataDir() + QStringLiteral("/llama-server.log");
}

bool LocalServer::validateConfig(const QString& model, QString& error) const
{
    if (!QFileInfo(model).isFile()) {
        error = QStringLiteral("未找到本地翻译模型：%1\n请在「设置 → 翻译」中检查模型路径（默认 %2）")
                    .arg(QDir::toNativeSeparators(model), defaultModelName());
        return false;
    }
    if (!QFileInfo(serverExePath()).isFile()) {
        error = QStringLiteral("未找到本地翻译运行时：%1\n请确认程序目录下的 llama 文件夹完整")
                    .arg(QDir::toNativeSeparators(serverExePath()));
        return false;
    }
    return true;
}

void LocalServer::acquire(const QString& modelPath, int threads, ReadyFn cb)
{
    if (!cb)
        return;
    acquireEx(modelPath, threads,
              [cb](int port, const QString&, const QString& error) { cb(port, error); });
}

void LocalServer::acquireEx(const QString& modelPath, int threads, ReadyFnEx cb)
{
    if (!cb)
        return;
    if (m_shuttingDown) {
        cb(0, QString(), QStringLiteral("本地翻译服务已关闭，本次请求已取消"));
        return;
    }

    const QString model = resolveModelPath(modelPath);
    const int th = effectiveThreads(threads);
    const bool sameConfig = m_hasConfig && model == m_modelPath && th == m_threads;

    if (sameConfig && (m_ready || m_starting)) {
        m_waiters.append(Waiter{m_generation, cb});
        if (m_ready)
            maybeProbeOrDeliver();
        return; // 正在启动同一配置，等当前启动完成即可
    }

    // 先校验新配置再动现有服务：改错模型路径只让本次请求失败，
    // 健康的旧服务和它的 waiter 都不受影响
    QString error;
    if (!validateConfig(model, error)) {
        deliverAsync(QList<Waiter>{Waiter{m_generation, cb}}, 0, QString(), error, m_generation);
        return;
    }

    // 配置变更（或同配置重启）：旧代际 waiter 收到取消错误，不与新配置串话
    ++m_generation;
    cancelWaiters(QStringLiteral("本地翻译配置已变更，本次请求已取消"));
    stopProcess();
    m_modelPath = model;
    m_threads = th;
    m_hasConfig = true;
    m_waiters.append(Waiter{m_generation, cb});
    start(model, th);
}

void LocalServer::maybeProbeOrDeliver()
{
    if (m_probing || m_waiters.isEmpty())
        return;
    // 最近刚确认过健康：直接交付，避免每次翻译都多一次探测往返
    if (QDateTime::currentMSecsSinceEpoch() - m_lastHealthyAtMs < kProbeSkipMs) {
        const QList<Waiter> waiters = m_waiters;
        m_waiters.clear();
        deliverAsync(waiters, m_port, m_apiKey, QString(), m_generation);
        return;
    }
    m_probing = true;
    probeHealth(m_generation);
}

// 健康复查：带 api-key 请求 /v1/models，同时验证服务身份（陌生服务拿不到 key）
void LocalServer::probeHealth(quint64 generation)
{
    QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:%1/v1/models").arg(m_port)));
    req.setTransferTimeout(kProbeTimeoutMs);
    req.setRawHeader(QByteArrayLiteral("Authorization"),
                     QByteArrayLiteral("Bearer ") + m_apiKey.toUtf8());
    QNetworkReply* reply = m_healthNam->get(req);
    m_healthReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation] {
        if (m_healthReply == reply)
            m_healthReply = nullptr;
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        m_probing = false;
        if (generation != m_generation || m_shuttingDown || !m_ready)
            return; // 配置已变更/已关闭，waiter 已由取消路径处理
        if (http == 200) {
            m_lastHealthyAtMs = QDateTime::currentMSecsSinceEpoch();
            const QList<Waiter> waiters = m_waiters;
            m_waiters.clear();
            deliverAsync(waiters, m_port, m_apiKey, QString(), generation);
        } else {
            // 假死/被抢占/身份不符：自动重启同一配置，waiter 迁移到新代际继续等
            restartSameConfig();
        }
    });
}

void LocalServer::restartSameConfig()
{
    ++m_generation;
    for (Waiter& w : m_waiters)
        w.generation = m_generation;
    stopProcess();
    start(m_modelPath, m_threads);
}

void LocalServer::notifyUnhealthy()
{
    if (m_shuttingDown || !m_ready)
        return; // 启动中由健康轮询/超时处理
    ++m_generation;
    cancelWaiters(QStringLiteral("本地翻译服务无响应，正在重启，请重试"));
    stopProcess();
    // 保留配置：下次 acquire 同配置会自动重新启动
}

void LocalServer::start(const QString& modelPath, int threads)
{
    if (m_proc)
        stopProcess();
    cleanupStaleRecord(m_procPid);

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
    m_apiKey = QUuid::createUuid().toString(QUuid::WithoutBraces)
        + QString::number(QRandomGenerator::global()->generate64(), 16);
    m_logPath = logFilePath();

    const quint64 generation = m_generation;
    const QString exe = serverExePath();
    m_proc = new QProcess(this);
    QProcess* proc = m_proc;
    const QString workDir = QFileInfo(exe).absolutePath();
    m_proc->setWorkingDirectory(QFileInfo(workDir).isDir() ? workDir : runtimeDir());
    m_proc->setStandardOutputFile(QProcess::nullDevice());
    // 日志写可写数据目录（exe 目录在 Program Files 下不可写）
    m_proc->setStandardErrorFile(m_logPath, QIODevice::Truncate);
#ifdef Q_OS_WIN
    m_proc->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags |= CREATE_NO_WINDOW; // 不弹出控制台窗口
    });
#endif
    connect(proc, &QProcess::started, this, [this, proc, exe] {
        if (proc != m_proc)
            return;
        m_procPid = proc->processId();
        QString exePath;
        quint64 creation = 0;
        if (processIdentity(m_procPid, exePath, creation))
            writePidRecord(m_procPid, creation, exePath.isEmpty() ? exe : exePath);
    });
    connect(proc, &QProcess::errorOccurred, this,
            [this, proc, generation, exe](QProcess::ProcessError e) {
                if (proc != m_proc || generation != m_generation)
                    return;
                if (m_starting && e == QProcess::FailedToStart) {
                    finish(false, QStringLiteral("无法启动本地翻译服务：%1（%2）\n日志：%3")
                                      .arg(QDir::toNativeSeparators(exe), proc->errorString(),
                                           QDir::toNativeSeparators(m_logPath)));
                }
            });
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, proc, generation](int code, QProcess::ExitStatus) {
                if (proc != m_proc || generation != m_generation)
                    return;
                if (m_starting) {
                    QString error = QStringLiteral("本地翻译服务启动失败（退出码 %1）").arg(code);
                    const QString tail = logTail(m_logPath);
                    if (!tail.isEmpty())
                        error += QStringLiteral("：%1").arg(tail);
                    error += QStringLiteral("\n日志：%1")
                                 .arg(QDir::toNativeSeparators(m_logPath));
                    finish(false, error);
                } else if (m_ready) {
                    // 就绪后进程意外退出：有 waiter 在等就立即重启，没有就等下次 acquire
                    if (!m_waiters.isEmpty()) {
                        restartSameConfig();
                    } else {
                        m_ready = false;
                        ++m_generation; // 让已排队的成功交付失效
                    }
                }
            });

    const QStringList args{
        QStringLiteral("-m"), modelPath,
        QStringLiteral("--host"), QStringLiteral("127.0.0.1"),
        QStringLiteral("--port"), QString::number(port),
        QStringLiteral("--api-key"), m_apiKey,
        QStringLiteral("-t"), QString::number(threads),
        QStringLiteral("-c"), QStringLiteral("8192"),
        QStringLiteral("--no-webui"),
    };
    m_proc->start(exe, args);
    m_pollTimer->start();
}

void LocalServer::pollHealth()
{
    if (!m_starting) {
        m_pollTimer->stop();
        return;
    }
    if (!m_proc || m_proc->state() != QProcess::Running)
        return; // finished/errorOccurred 信号会处理失败
    m_waitedMs += kPollIntervalMs;
    if (m_waitedMs > kStartTimeoutMs) {
        finish(false, QStringLiteral("本地翻译服务启动超时（%1 秒），详情见日志：%2")
                          .arg(kStartTimeoutMs / 1000)
                          .arg(QDir::toNativeSeparators(m_logPath)));
        return;
    }
    if (m_healthReply)
        return; // 上一次探测尚未返回

    const quint64 generation = m_generation;
    QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:%1/health").arg(m_port)));
    req.setTransferTimeout(kHealthTimeoutMs);
    req.setRawHeader(QByteArrayLiteral("Authorization"),
                     QByteArrayLiteral("Bearer ") + m_apiKey.toUtf8());
    QNetworkReply* reply = m_healthNam->get(req);
    m_healthReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation] {
        if (m_healthReply == reply)
            m_healthReply = nullptr;
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonObject obj = QJsonDocument::fromJson(reply->readAll()).object();
        reply->deleteLater();
        if (generation != m_generation || !m_starting)
            return;
        if (http == 200 && obj.value(QStringLiteral("status")).toString() == QLatin1String("ok")) {
            m_pollTimer->stop();
            verifyIdentity(generation);
        }
    });
}

// /health 可能不校验 api-key，再带 key 请求 /v1/models 确认对方就是我们启动的服务
void LocalServer::verifyIdentity(quint64 generation)
{
    QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:%1/v1/models").arg(m_port)));
    req.setTransferTimeout(kHealthTimeoutMs);
    req.setRawHeader(QByteArrayLiteral("Authorization"),
                     QByteArrayLiteral("Bearer ") + m_apiKey.toUtf8());
    QNetworkReply* reply = m_healthNam->get(req);
    m_healthReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation] {
        if (m_healthReply == reply)
            m_healthReply = nullptr;
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        if (generation != m_generation || !m_starting)
            return;
        if (http == 200) {
            finish(true, QString());
        } else if (http == 401 || http == 403) {
            finish(false, QStringLiteral("本地翻译服务身份校验失败（端口 %1 上的服务不接受"
                                         "本程序的密钥，可能被其他程序占用）")
                              .arg(m_port));
        } else if (m_waitedMs > kStartTimeoutMs) {
            finish(false, QStringLiteral("本地翻译服务启动超时（%1 秒），详情见日志：%2")
                              .arg(kStartTimeoutMs / 1000)
                              .arg(QDir::toNativeSeparators(m_logPath)));
        } else {
            m_pollTimer->start(); // 还没完全就绪，继续轮询
        }
    });
}

void LocalServer::finish(bool ok, const QString& error)
{
    m_pollTimer->stop();
    m_starting = false;
    m_ready = ok;
    m_lastError = error;
    const int port = ok ? m_port : 0;
    const QString apiKey = ok ? m_apiKey : QString();
    if (ok)
        m_lastHealthyAtMs = QDateTime::currentMSecsSinceEpoch();
    else
        stopProcess();

    QList<Waiter> current;
    QList<Waiter> stale;
    for (const Waiter& w : m_waiters)
        (w.generation == m_generation ? current : stale).append(w);
    m_waiters.clear();
    deliverAsync(current, port, apiKey, error, m_generation);
    if (!stale.isEmpty())
        deliverAsync(stale, 0, QString(),
                     QStringLiteral("本地翻译配置已变更，本次请求已取消"), m_generation);
}

void LocalServer::cancelWaiters(const QString& error)
{
    if (m_waiters.isEmpty())
        return;
    const QList<Waiter> waiters = m_waiters;
    m_waiters.clear();
    deliverAsync(waiters, 0, QString(), error, m_generation);
}

// 异步交付；排队期间代际变化/已关闭时，成功结果降级为取消错误，避免串话
void LocalServer::deliverAsync(QList<Waiter> waiters, int port, const QString& apiKey,
                               const QString& error, quint64 generation)
{
    if (waiters.isEmpty())
        return;
    QTimer::singleShot(0, this, [this, waiters, port, apiKey, error, generation] {
        if (port > 0 && (generation != m_generation || m_shuttingDown)) {
            deliverNow(waiters, 0, QString(),
                       QStringLiteral("本地翻译配置已变更，本次请求已取消"));
            return;
        }
        deliverNow(waiters, port, apiKey, error);
    });
}

void LocalServer::deliverNow(const QList<Waiter>& waiters, int port, const QString& apiKey,
                             const QString& error)
{
    for (const Waiter& w : waiters) {
        if (w.fn)
            w.fn(port, apiKey, error);
    }
}

void LocalServer::stopProcess(bool waitForExit)
{
    m_pollTimer->stop();
    m_starting = false;
    m_ready = false;
    m_probing = false;
    if (m_healthReply) {
        QNetworkReply* r = m_healthReply;
        m_healthReply = nullptr;
        r->abort();
        r->deleteLater();
    }
    if (!m_proc)
        return;
    QProcess* p = m_proc;
    m_proc = nullptr;
    removePidRecordIfPid(m_procPid);
    m_procPid = 0;
    p->disconnect(this);
    if (p->state() == QProcess::NotRunning) {
        p->deleteLater();
        return;
    }
    p->kill();
    if (waitForExit) {
        // 仅退出路径同步等（上限 2 秒），确保不留孤儿进程
        p->waitForFinished(2000);
        p->deleteLater();
    } else {
        // 常规路径不阻塞 UI：kill 后异步回收，兜底定时器防进程对象泄漏
        connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                p, &QObject::deleteLater);
        QTimer::singleShot(5000, p, [p] { p->deleteLater(); });
    }
}

void LocalServer::shutdown()
{
    if (m_shuttingDown)
        return;
    m_shuttingDown = true;
    ++m_generation;
    const QList<Waiter> waiters = m_waiters;
    m_waiters.clear();
    stopProcess(true);
    // 退出时事件循环可能不再运行，同步回调全部 waiter
    deliverNow(waiters, 0, QString(), QStringLiteral("本地翻译服务已关闭，本次请求已取消"));
}
