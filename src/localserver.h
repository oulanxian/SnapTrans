#pragma once
#include <QList>
#include <QObject>
#include <QString>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QProcess;
class QTimer;

// 本地离线翻译推理服务：按需启动 llama-server.exe（llama.cpp，OpenAI 兼容接口），
// 全进程共用一个实例（模型只加载一次，常驻内存）。
class LocalServer : public QObject
{
    Q_OBJECT
public:
    // 回调：(端口, 错误信息)；成功时 port > 0 且 error 为空
    using ReadyFn = std::function<void(int port, const QString& error)>;

    static LocalServer* instance();

    // 确保服务已按指定模型/线程数启动；就绪后经事件循环回调 cb
    void acquire(const QString& modelPath, int threads, ReadyFn cb);
    // 结束子进程（程序退出时调用）
    void shutdown();

    static QString resolveModelPath(const QString& configured);
    static QString runtimeDir();
    static QString serverExePath();
    static QString defaultModelName();
    static int effectiveThreads(int configured);

private:
    explicit LocalServer(QObject* parent);
    ~LocalServer() override;

    void start(const QString& modelPath, int threads);
    void pollHealth();
    void finish(bool ok, const QString& error);
    void stopProcess();
    void deliver(const QList<ReadyFn>& fns, int port, const QString& error);

    QNetworkAccessManager* m_healthNam = nullptr;
    QProcess* m_proc = nullptr;
    QTimer* m_pollTimer = nullptr;
    QNetworkReply* m_healthReply = nullptr;
    QString m_modelPath;
    QString m_lastError;
    int m_threads = 0;
    int m_port = 0;
    int m_waitedMs = 0;
    bool m_starting = false;
    bool m_ready = false;
    QList<ReadyFn> m_waiters;
};
