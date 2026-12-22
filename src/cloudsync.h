#pragma once
#include "webdavclient.h"

#include <QDateTime>
#include <QFrame>
#include <QList>
#include <QNetworkProxy>
#include <QString>
#include <QStringList>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTimer;

// WebDAV 云同步（模块F）：设置结构 + 同步引擎 + 设置卡 UI。
//
// 集成说明（设置页 / AppController 接入方）：
//   1) CMake 的 SNAPTRANS_SOURCES 追加 src/cloudsync.cpp
//      src/webdavclient.cpp src/syncmerge.cpp（头文件随 SNAPTRANS_HEADERS
//      或 AUTOMOC 自动处理，与现有文件一致）。
//   2) AppSettings 新增字段时直接内嵌 CloudSyncSettings（或逐字段映射，
//      字段名已按 config.ini [CloudSync] 段的键名语义命名）；
//      password 与 aiApiKey 一样明文落 config.ini，勿分享配置文件，
//      后续可迁系统钥匙串。lastSyncAt/lastSyncStatus 由引擎回调后回填保存。
//   3) 设置页嵌入 CloudSyncCard：setSettings() 灌入、settingsChanged()
//      信号回写 AppSettings 并 sync() 落盘、syncRequested() 信号里调
//      SyncEngine::sync()，finished 后 card->setLastSync(...) +
//      setSyncing(false)。代理用 setProxy(SyncEngine::proxyFromSettings(...))
//      注入（卡片的“测试连接”与引擎共用同一代理语义）。
//   4) 同步完成后必须让各数据层重读磁盘：VocabStore::load()、
//      Glossary::load()、CaptureHistory 重建/重读、（若同步了 config）
//      AppSettings::load() 并刷新 UI；否则内存旧数据下一次 save 会把
//      同步结果覆盖回去。同步期间也应避免用户同时编辑生词/术语。
//   5) 自动同步：engine->startAutoSync(intervalMin) 后监听 autoSyncDue()
//      用当前设置调 sync()；设置变更时重新 start/stop。
//
// 同步文件集（defaultFileSpecs）：
//   vocab.json（生词，条目级合并）/ glossary.json（术语，整文件新者胜）/
//   history/index.json（历史索引，条目级合并）/ config.ini（可选开关，
//   默认关，整文件新者胜）。
// 限制：
//   - 历史只同步 index.json，不含 PNG 原图/缩略图；远程独有条目因本地
//     无原图会被 CaptureHistory 加载时丢弃，实际效果是“索引墓碑与
//     已有条目信息对齐”，图片本身不跨设备（要同步图片需另做文件集）。
//   - config.ini 含 AI 密钥与 WebDAV 密码（若集成方存入），同步它等于
//     把密钥传到网盘：默认关，卡片上勾选时有明确警告文案。
//   - 生词/历史的删除防复活依赖 tombstone；现有 VocabStore::remove /
//     CaptureHistory::remove 尚未写 tombstone（见 syncmerge.h），补上前
//     本地删除可能被远程旧副本带回。
//   - 整文件冲突裁决依赖两边修改时间与上次同步基线哈希（状态文件
//     <localDir>/.snaptrans-sync-state.json，不同步到远程）；设备时钟
//     偏差大时新者胜可能判反，冲突备份 .conflict-<时间戳> 可手动找回。

// 云同步设置（供 AppSettings 内嵌/映射；密码明文存储，见上）。
struct CloudSyncSettings {
    bool enabled = false;              // 总开关（关时卡片禁用其余控件、引擎拒绝同步）
    QString serverUrl;                 // 如 https://dav.example.com/dav
    QString username;
    QString password;
    QString remoteDir = QStringLiteral("SnapTrans");
    bool autoSync = false;
    int autoSyncIntervalMin = 30;      // 自动同步间隔（分钟），卡片范围 5~1440
    bool syncVocab = true;
    bool syncGlossary = true;
    bool syncHistoryIndex = true;
    bool syncConfig = false;           // 同步 config.ini（默认关，含密钥警告见上）
    QDateTime lastSyncAt;              // 上次同步完成时间（无效 = 从未同步）
    QString lastSyncStatus;            // 上次结果一句话（成功摘要或错误原因）

    bool operator==(const CloudSyncSettings& o) const
    {
        return enabled == o.enabled && serverUrl == o.serverUrl
               && username == o.username && password == o.password
               && remoteDir == o.remoteDir && autoSync == o.autoSync
               && autoSyncIntervalMin == o.autoSyncIntervalMin
               && syncVocab == o.syncVocab && syncGlossary == o.syncGlossary
               && syncHistoryIndex == o.syncHistoryIndex
               && syncConfig == o.syncConfig && lastSyncAt == o.lastSyncAt
               && lastSyncStatus == o.lastSyncStatus;
    }
    bool operator!=(const CloudSyncSettings& o) const { return !(*this == o); }

    // 转 WebDavClient 配置（proxy 由调用方按 AppSettings 代理字段传入）。
    WebDavConfig toWebDavConfig(const QNetworkProxy& proxy) const;
    // 地址/用户名等可用性校验（不查 enabled）：可用返回空串。
    QString validationError() const;
};

struct SyncReport {
    int uploaded = 0;    // 上传到远程的文件数
    int downloaded = 0;  // 写入本地的文件数（含合并后落盘）
    int merged = 0;      // 条目级合并相对本地变化的条目总数（vocab+history）
    int conflicts = 0;   // 冲突数（整文件冲突备份 + 条目同刻异内容裁决）
    QString error;       // 非空 = 有失败（可能是部分文件失败，details 有明细）
    QStringList details; // 逐文件中文明细（成功动作/裁决理由/失败原因）
    QDateTime startedAt;
    QDateTime finishedAt;
    bool ok() const { return error.isEmpty(); }
    // 一句话摘要（回填 lastSyncStatus / 状态行用）。
    QString summary() const;
};

struct SyncFileSpec {
    enum class Kind { Vocab, Glossary, HistoryIndex, Config };
    Kind kind = Kind::Vocab;
    QString localPath;   // 本地绝对路径
    QString remoteName;  // 相对远程目录的文件名，如 "vocab.json"、"history/index.json"
};

// 同步引擎：先拉远程合并、再推合并结果，逐文件串行（文件集小，串行
// 错误定位清晰，也不给网盘限流添堵）。单文件失败不中断其余文件，
// 汇总进 SyncReport.error/details；建目录/列目录失败（多为地址/账号
// 问题）则整体中止。同一时刻只跑一轮，重复调用 sync() 直接忽略
// （isRunning() 可查，finished 只发一次）。
class SyncEngine : public QObject
{
    Q_OBJECT
public:
    explicit SyncEngine(QObject* parent = nullptr);

    bool isRunning() const { return m_running; }

    // 默认文件集：localDir 为数据目录（vocab.json/glossary.json 所在，
    // history 在其 history/ 子目录）；configPath 为 AppSettings::configPath()
    // （syncConfig 关或路径为空时不含 config.ini）。按 settings 的
    // syncVocab/syncGlossary/syncHistoryIndex/syncConfig 过滤。
    static QList<SyncFileSpec> defaultFileSpecs(const QString& localDir,
                                                const QString& configPath,
                                                const CloudSyncSettings& settings);

    // AppSettings 代理字段 -> QNetworkProxy，与 Translator::setProxy
    // 同一语义：socks5/http 显式代理（host/port），其余（none/system）
    // 返回默认构造（跟随 main 进程的全局代理设置）。
    static QNetworkProxy proxyFromSettings(const QString& mode,
                                           const QString& host, int port);

    // 跑一轮同步（异步，progress/finished 信号回报）。
    // stateFilePath 为基线状态文件（默认 localDir/.snaptrans-sync-state.json，
    // syncFiles 时由调用方给）。settings.enabled=false 或校验不过时
    // 立即（异步）finished 一份带 error 的报告，不发网络请求。
    void sync(const CloudSyncSettings& settings, const QString& localDir,
              const QString& configPath, const QNetworkProxy& proxy);
    void syncFiles(const CloudSyncSettings& settings,
                   const QList<SyncFileSpec>& files,
                   const QString& stateFilePath, const QNetworkProxy& proxy);

    // 自动同步节拍器：每 intervalMin 分钟发 autoSyncDue()（集成方在
    // 槽里用最新设置调 sync()，引擎忙时该轮自然被忽略）。
    // intervalMin<=0 等价 stopAutoSync()。
    void startAutoSync(int intervalMin);
    void stopAutoSync();

signals:
    void progress(const QString& stage, int done, int total);
    void finished(const SyncReport& report);
    void autoSyncDue();

private:
    struct Run; // 一轮同步的内部状态（cloudsync.cpp 定义）
    void runNextFile(Run* run);
    void finishRun(Run* run);

    bool m_running = false;
    QTimer* m_autoTimer = nullptr;
};

// 设置卡 UI：与设置页一致的白卡片（UiStyle::card 同款 objectName/style），
// 集成方直接 addWidget 进设置页布局即可，不要再套一层卡片。
// 字段：启用开关 / 服务器地址 / 用户名 / 密码（掩码+显示切换）/
// 远程目录 / 同步内容勾选 / 自动同步开关+间隔 / 测试连接 / 立即同步 /
// 上次同步状态。任一字段变更发 settingsChanged(settings())；
// “立即同步”发 syncRequested(settings()) 并自动进入忙碌态，集成方在
// 引擎 finished 后调 setSyncing(false) + setLastSync(...)；
// “测试连接”由卡片内部用 setProxy 注入的代理直接测并显示结果，
// testRequested 仅作通知（集成方不要重复发起测试）。
class CloudSyncCard : public QFrame
{
    Q_OBJECT
public:
    explicit CloudSyncCard(QWidget* parent = nullptr);

    void setSettings(const CloudSyncSettings& settings); // 灌入，不发 settingsChanged
    CloudSyncSettings settings() const;                  // 读当前控件值
    void setProxy(const QNetworkProxy& proxy);           // 测试连接用代理
    void setSyncing(bool syncing);                       // 忙碌态：禁用按钮+状态文案
    void setStatus(const QString& text, bool error = false);
    void setLastSync(const QDateTime& at, const QString& status);

signals:
    void settingsChanged(const CloudSyncSettings& settings);
    void syncRequested(const CloudSyncSettings& settings);
    void testRequested(const CloudSyncSettings& settings);

private:
    void emitSettingsChanged();
    void refreshEnabledState();
    void runTestConnection();

    QCheckBox* m_enabled = nullptr;
    QLineEdit* m_serverUrl = nullptr;
    QLineEdit* m_username = nullptr;
    QLineEdit* m_password = nullptr;
    QPushButton* m_showPassword = nullptr;
    QLineEdit* m_remoteDir = nullptr;
    QCheckBox* m_syncVocab = nullptr;
    QCheckBox* m_syncGlossary = nullptr;
    QCheckBox* m_syncHistory = nullptr;
    QCheckBox* m_syncConfig = nullptr;
    QCheckBox* m_autoSync = nullptr;
    QSpinBox* m_interval = nullptr;
    QPushButton* m_testBtn = nullptr;
    QPushButton* m_syncBtn = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_lastSync = nullptr;
    QNetworkProxy m_proxy;
    bool m_loading = false;  // setSettings 灌入期间抑制 settingsChanged
    bool m_syncing = false;
    bool m_testing = false;
    QDateTime m_lastSyncAt;       // 非控件字段，settings() 时原样带回
    QString m_lastSyncStatus;
};
