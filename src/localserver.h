#pragma once
#include <QList>
#include <QObject>
#include <QString>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QProcess;
class QTimer;

// 本地离线翻译推理服务：按需启动 llama-server（llama.cpp，OpenAI 兼容接口），
// 全进程共用一个实例（模型只加载一次，常驻内存）。
//
// - 每次配置（模型/线程）变更递增“代际”，等待回调绑定代际：旧配置的 waiter
//   只会收到取消错误，不会收到新配置的端口/错误串话。
// - 新配置先校验（模型/运行时存在）再停旧服务，改错路径不影响正在运行的服务。
// - 启动时生成随机 api-key 传给 llama-server，健康/身份检查与翻译请求都携带，
//   避免端口被陌生本地服务占用时把文本发给对方。
// - 残留进程清理只终止自己记录文件中的 PID，且创建时间与 exe 路径都吻合。
class LocalServer : public QObject
{
    Q_OBJECT
public:
    // 回调：(端口, 错误信息)；成功时 port > 0 且 error 为空
    using ReadyFn = std::function<void(int port, const QString& error)>;
    // 带 api-key 的回调：请求本地服务时需以 Authorization: Bearer <apiKey> 携带
    using ReadyFnEx = std::function<void(int port, const QString& apiKey, const QString& error)>;

    static LocalServer* instance();

    // 确保服务已按指定模型/线程数启动；就绪后经事件循环回调 cb。
    // 服务已就绪时先做一次健康复查，假死会自动重启后再回调。
    void acquire(const QString& modelPath, int threads, ReadyFn cb);
    void acquireEx(const QString& modelPath, int threads, ReadyFnEx cb);
    // 翻译请求超时/连接失败时通知：标记服务不健康，下次 acquire 自动重启
    void notifyUnhealthy();
    // 结束子进程（程序退出时调用）；所有未回调的 waiter 都会收到取消错误
    void shutdown();

    QString apiKey() const { return m_apiKey; }

    static QString resolveModelPath(const QString& configured);
    static QString runtimeDir();
    static QString serverExePath();
    static QString defaultModelName();
    static int effectiveThreads(int configured);

private:
    struct Waiter {
        quint64 generation = 0;
        ReadyFnEx fn;
    };

    explicit LocalServer(QObject* parent);
    ~LocalServer() override;

    void start(const QString& modelPath, int threads);
    void pollHealth();
    void verifyIdentity(quint64 generation);
    void probeHealth(quint64 generation);
    void maybeProbeOrDeliver();
    void restartSameConfig();
    void finish(bool ok, const QString& error);
    void stopProcess(bool waitForExit = false);
    void cancelWaiters(const QString& error);
    void deliverAsync(QList<Waiter> waiters, int port, const QString& apiKey,
                      const QString& error, quint64 generation);
    static void deliverNow(const QList<Waiter>& waiters, int port, const QString& apiKey,
                           const QString& error);
    bool validateConfig(const QString& model, QString& error) const;
    QString logFilePath() const;

    QNetworkAccessManager* m_healthNam = nullptr;
    QProcess* m_proc = nullptr;
    QTimer* m_pollTimer = nullptr;
    QNetworkReply* m_healthReply = nullptr;
    QString m_modelPath;
    QString m_lastError;
    QString m_apiKey;
    QString m_logPath;
    qint64 m_procPid = 0;
    qint64 m_lastHealthyAtMs = 0;
    int m_threads = 0;
    int m_port = 0;
    int m_waitedMs = 0;
    quint64 m_generation = 0; // 配置代际：waiter 只接受同代际的结果
    bool m_hasConfig = false;
    bool m_starting = false;
    bool m_ready = false;
    bool m_probing = false;
    bool m_shuttingDown = false;
    QList<Waiter> m_waiters;
};
