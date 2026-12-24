#include "cloudsync.h"

#include "syncmerge.h"
#include "uistyle.h"

#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

namespace {

QString kindName(SyncFileSpec::Kind kind)
{
    switch (kind) {
    case SyncFileSpec::Kind::Vocab: return QStringLiteral("生词本");
    case SyncFileSpec::Kind::Glossary: return QStringLiteral("术语表");
    case SyncFileSpec::Kind::HistoryIndex: return QStringLiteral("历史索引");
    case SyncFileSpec::Kind::Config: return QStringLiteral("配置文件");
    }
    return QString();
}

// 冲突备份路径：<原路径>.conflict-<yyyyMMdd-HHmmss>，重名加序号。
QString conflictBackupPath(const QString& localPath)
{
    const QString stamp =
        QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    QString candidate = localPath + QStringLiteral(".conflict-") + stamp;
    for (int i = 2; QFile::exists(candidate); ++i)
        candidate = localPath + QStringLiteral(".conflict-") + stamp
                    + QLatin1Char('-') + QString::number(i);
    return candidate;
}

} // namespace

// ---------------------------------------------------------------------------
// CloudSyncSettings / SyncReport
// ---------------------------------------------------------------------------

WebDavConfig CloudSyncSettings::toWebDavConfig(const QNetworkProxy& proxy) const
{
    WebDavConfig cfg;
    cfg.baseUrl = QUrl(serverUrl.trimmed());
    cfg.username = username.trimmed();
    cfg.password = password;
    cfg.remoteDir = remoteDir.trimmed();
    cfg.proxy = proxy;
    return cfg;
}

QString CloudSyncSettings::validationError() const
{
    // 复用 WebDavClient 的校验（不联网，临时对象即可）。
    WebDavClient probe(toWebDavConfig(QNetworkProxy()));
    return probe.configError();
}

QString SyncReport::summary() const
{
    if (!error.isEmpty())
        return QStringLiteral("同步未完全成功：%1").arg(error);
    if (uploaded == 0 && downloaded == 0)
        return QStringLiteral("已是最新，无需传输。");
    return QStringLiteral("同步完成：上传 %1 个、下载 %2 个文件，合并 %3 条，冲突 %4 处。")
        .arg(uploaded)
        .arg(downloaded)
        .arg(merged)
        .arg(conflicts);
}

// ---------------------------------------------------------------------------
// SyncEngine
// ---------------------------------------------------------------------------

struct SyncEngine::Run {
    CloudSyncSettings settings;
    QList<SyncFileSpec> files;
    QString stateFilePath;
    WebDavClient* client = nullptr;
    SyncReport report;
    QStringList failures;
    QHash<QString, QDateTime> remoteModified; // remoteName -> 远程修改时间
    QJsonObject stateFiles;                   // remoteName -> {sha256, syncedAt}
    int index = 0;
};

SyncEngine::SyncEngine(QObject* parent)
    : QObject(parent)
    , m_autoTimer(new QTimer(this))
{
    connect(m_autoTimer, &QTimer::timeout, this, &SyncEngine::autoSyncDue);
}

QList<SyncFileSpec> SyncEngine::defaultFileSpecs(const QString& localDir,
                                                 const QString& configPath,
                                                 const CloudSyncSettings& settings)
{
    QList<SyncFileSpec> files;
    const QDir dir(localDir);
    if (settings.syncVocab)
        files.append({SyncFileSpec::Kind::Vocab,
                      dir.filePath(QStringLiteral("vocab.json")),
                      QStringLiteral("vocab.json")});
    if (settings.syncGlossary)
        files.append({SyncFileSpec::Kind::Glossary,
                      dir.filePath(QStringLiteral("glossary.json")),
                      QStringLiteral("glossary.json")});
    if (settings.syncHistoryIndex)
        files.append({SyncFileSpec::Kind::HistoryIndex,
                      dir.filePath(QStringLiteral("history/index.json")),
                      QStringLiteral("history/index.json")});
    if (settings.syncConfig && !configPath.isEmpty())
        files.append({SyncFileSpec::Kind::Config, configPath,
                      QStringLiteral("config.ini")});
    return files;
}

QNetworkProxy SyncEngine::proxyFromSettings(const QString& mode,
                                            const QString& host, int port)
{
    // 与 Translator::setProxy 同一语义，见 cloudsync.h 注释。
    if (mode == QLatin1String("socks5"))
        return QNetworkProxy(QNetworkProxy::Socks5Proxy, host, quint16(port));
    if (mode == QLatin1String("http"))
        return QNetworkProxy(QNetworkProxy::HttpProxy, host, quint16(port));
    return QNetworkProxy();
}

void SyncEngine::sync(const CloudSyncSettings& settings, const QString& localDir,
                      const QString& configPath, const QNetworkProxy& proxy)
{
    syncFiles(settings, defaultFileSpecs(localDir, configPath, settings),
              QDir(localDir).filePath(QStringLiteral(".snaptrans-sync-state.json")),
              proxy);
}

void SyncEngine::startAutoSync(int intervalMin)
{
    if (intervalMin <= 0) {
        stopAutoSync();
        return;
    }
    m_autoTimer->start(intervalMin * 60 * 1000);
}

void SyncEngine::stopAutoSync()
{
    m_autoTimer->stop();
}

void SyncEngine::syncFiles(const CloudSyncSettings& settings,
                           const QList<SyncFileSpec>& files,
                           const QString& stateFilePath,
                           const QNetworkProxy& proxy)
{
    if (m_running)
        return; // 一轮未完不重入，finished 只发一次
    auto* run = new Run;
    run->settings = settings;
    run->files = files;
    run->stateFilePath = stateFilePath;
    run->report.startedAt = QDateTime::currentDateTime();

    QString earlyError;
    if (!settings.enabled)
        earlyError = QStringLiteral("云同步未启用：请先在设置里打开云同步开关。");
    else if (files.isEmpty())
        earlyError = QStringLiteral("没有勾选任何同步内容：请至少勾选生词本/术语表/历史索引之一。");
    else
        earlyError = settings.validationError();
    if (!earlyError.isEmpty()) {
        run->failures.append(earlyError);
        m_running = true;
        QTimer::singleShot(0, this, [this, run]() { finishRun(run); });
        return;
    }

    m_running = true;
    // 读基线状态（损坏/缺失按无基线处理，整文件冲突判定更保守，不致命）。
    QFile stateFile(stateFilePath);
    if (stateFile.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(stateFile.readAll());
        if (doc.isObject())
            run->stateFiles =
                doc.object().value(QStringLiteral("files")).toObject();
    }

    run->client = new WebDavClient(settings.toWebDavConfig(proxy), this);
    emit progress(QStringLiteral("连接 WebDAV 并确认远程目录…"), 0,
                  int(files.size()));
    run->client->ensureRemoteDir([this, run](const WebDavResult& r) {
        if (!r.ok) {
            run->failures.append(r.error);
            finishRun(run);
            return;
        }
        // 确保远程子目录（如 history/）存在，再收集远程修改时间。
        QStringList subdirs;
        for (const SyncFileSpec& f : run->files) {
            const QString parent =
                f.remoteName.section(QLatin1Char('/'), 0, -2);
            if (!parent.isEmpty() && !subdirs.contains(parent))
                subdirs.append(parent);
        }
        auto ensureSub = std::make_shared<std::function<void(int)>>();
        *ensureSub = [this, run, subdirs, ensureSub](int i) {
            if (i >= subdirs.size()) {
                // 收集远程元数据：根目录 + 各子目录 depth=1。
                QStringList dirs{QString()};
                dirs += subdirs;
                auto collect = std::make_shared<std::function<void(int)>>();
                *collect = [this, run, dirs, collect](int j) {
                    if (j >= dirs.size()) {
                        runNextFile(run);
                        return;
                    }
                    const QString dir = dirs.at(j);
                    run->client->propfind(
                        dir, 1, [this, run, dir, collect, j](const WebDavResult& pr) {
                            if (pr.ok) {
                                for (const WebDavEntry& e : pr.entries) {
                                    if (e.isCollection || e.name.isEmpty())
                                        continue;
                                    const QString remoteName =
                                        dir.isEmpty() ? e.name
                                                      : dir + QLatin1Char('/') + e.name;
                                    if (e.lastModified.isValid())
                                        run->remoteModified.insert(remoteName,
                                                                   e.lastModified);
                                }
                            }
                            // 列目录失败不致命：修改时间缺失时整文件裁决走保守分支，
                            // 文件本身的 GET 仍会给出准确错误。
                            (*collect)(j + 1);
                        });
                };
                (*collect)(0);
                return;
            }
            run->client->mkcol(subdirs.at(i),
                               [run, ensureSub, i](const WebDavResult& mr) {
                                   if (!mr.ok && mr.statusCode != 405)
                                       run->failures.append(mr.error);
                                   (*ensureSub)(i + 1);
                               });
        };
        (*ensureSub)(0);
    });
}

void SyncEngine::runNextFile(Run* run)
{
    if (run->index >= run->files.size()) {
        finishRun(run);
        return;
    }
    const SyncFileSpec spec = run->files.at(run->index);
    const QString name = kindName(spec.kind);
    emit progress(QStringLiteral("同步%1（%2）…").arg(name, spec.remoteName),
                  run->index, int(run->files.size()));

    // 读本地（不存在按空数据 + exists=false 区分“空文件”与“没文件”）。
    QByteArray localData;
    bool localExists = false;
    QDateTime localModified;
    QFile localFile(spec.localPath);
    if (localFile.exists()) {
        localExists = true;
        localModified = QFileInfo(spec.localPath).lastModified();
        if (!localFile.open(QIODevice::ReadOnly)) {
            run->failures.append(QStringLiteral("%1本地文件读不了（%2）：%3")
                                     .arg(name, spec.localPath,
                                          localFile.errorString()));
            ++run->index;
            runNextFile(run);
            return;
        }
        localData = localFile.readAll();
    }

    auto recordBaseline = [run, spec](const QByteArray& syncedData) {
        QJsonObject entry;
        entry.insert(QStringLiteral("sha256"), SyncMerge::sha256Hex(syncedData));
        entry.insert(QStringLiteral("syncedAt"),
                     QDateTime::currentDateTime().toString(Qt::ISODate));
        run->stateFiles.insert(spec.remoteName, entry);
        QJsonObject root;
        root.insert(QStringLiteral("version"), 1);
        root.insert(QStringLiteral("files"), run->stateFiles);
        // 状态文件写失败只影响下次冲突判定精度，不让本轮同步失败。
        SyncMerge::atomicWriteFile(
            run->stateFilePath,
            QJsonDocument(root).toJson(QJsonDocument::Indented));
    };
    auto next = [this, run]() {
        ++run->index;
        runNextFile(run);
    };
    auto fail = [run, name, next](const QString& why) {
        run->failures.append(QStringLiteral("%1：%2").arg(name, why));
        next();
    };
    auto upload = [this, run, spec, name, recordBaseline, next, fail](
                      const QByteArray& data, const QString& detail) {
        run->client->put(spec.remoteName, data,
                         [run, name, data, detail, recordBaseline, next, fail](
                             const WebDavResult& r) {
                             if (!r.ok) {
                                 fail(r.error);
                                 return;
                             }
                             ++run->report.uploaded;
                             run->report.details.append(
                                 QStringLiteral("%1：%2").arg(name, detail));
                             recordBaseline(data);
                             next();
                         });
    };
    auto writeLocal = [run, spec, name, fail](const QByteArray& data) -> bool {
        QString err;
        if (!SyncMerge::atomicWriteFile(spec.localPath, data, &err)) {
            fail(err);
            return false;
        }
        ++run->report.downloaded;
        return true;
    };

    run->client->get(
        spec.remoteName,
        [this, run, spec, name, localData, localExists, localModified,
         recordBaseline, next, fail, upload, writeLocal](const WebDavResult& r) {
            const bool remoteExists = r.ok;
            if (!r.ok && r.statusCode != 404) {
                fail(r.error);
                return;
            }
            const QByteArray remoteData = remoteExists ? r.data : QByteArray();

            if (!localExists && !remoteExists) {
                run->report.details.append(
                    QStringLiteral("%1：两边都没有该文件，跳过。").arg(name));
                next();
                return;
            }

            const bool entryMerge = spec.kind == SyncFileSpec::Kind::Vocab
                                    || spec.kind == SyncFileSpec::Kind::HistoryIndex;
            if (entryMerge && !remoteExists) {
                // 远程没有：校验后原样上传，不重排本地文件格式。
                const auto vc = SyncMerge::checkJsonVersion(localData);
                if (!vc.ok) {
                    fail(QStringLiteral("本地文件%1").arg(vc.error));
                    return;
                }
                upload(localData, QStringLiteral("远程没有该文件，首次上传。"));
                return;
            }
            if (entryMerge && !localExists) {
                const auto vc = SyncMerge::checkJsonVersion(remoteData);
                if (!vc.ok) {
                    fail(QStringLiteral("远程文件%1").arg(vc.error));
                    return;
                }
                if (!writeLocal(remoteData))
                    return;
                run->report.details.append(
                    QStringLiteral("%1：本地没有该文件，已从远程下载。").arg(name));
                recordBaseline(remoteData);
                next();
                return;
            }
            if (entryMerge) {
                // 先拉远程合并再推：合并结果同时收敛两边。
                const SyncMerge::MergeResult merged =
                    spec.kind == SyncFileSpec::Kind::Vocab
                        ? SyncMerge::mergeVocabJson(localData, remoteData)
                        : SyncMerge::mergeHistoryIndexJson(localData, remoteData);
                if (!merged.ok()) {
                    fail(merged.error);
                    return;
                }
                run->report.merged += merged.mergedEntries;
                run->report.conflicts += merged.conflicts;
                // 按解析后的 JSON 比较而非字节：仅排版/字段序不同不算变化，
                // 避免每轮同步都把本地文件重排一遍。
                auto jsonEqual = [](const QByteArray& a, const QByteArray& b) {
                    if (a == b)
                        return true;
                    const QJsonDocument da = QJsonDocument::fromJson(a);
                    const QJsonDocument db = QJsonDocument::fromJson(b);
                    return !da.isNull() && !db.isNull() && da.object() == db.object();
                };
                const bool needWriteLocal =
                    !localExists || !jsonEqual(merged.data, localData);
                const bool needUpload =
                    !remoteExists || !jsonEqual(merged.data, remoteData);
                if (!needWriteLocal && !needUpload) {
                    run->report.details.append(
                        QStringLiteral("%1：两边已一致，无需传输。").arg(name));
                    recordBaseline(merged.data);
                    next();
                    return;
                }
                if (needWriteLocal && !writeLocal(merged.data))
                    return; // fail 已推进到下一文件
                if (needUpload) {
                    upload(merged.data,
                           QStringLiteral("合并后上传（本地变化 %1 条，冲突裁决 %2 处，"
                                          "删除墓碑生效 %3 条）。")
                               .arg(merged.mergedEntries)
                               .arg(merged.conflicts)
                               .arg(merged.tombstonesApplied));
                } else {
                    run->report.details.append(
                        QStringLiteral("%1：已合并远程更新到本地（变化 %2 条）。")
                            .arg(name)
                            .arg(merged.mergedEntries));
                    recordBaseline(merged.data);
                    next();
                }
                return;
            }

            // 整文件新者胜（术语表 / 配置文件）。
            if (spec.kind == SyncFileSpec::Kind::Glossary) {
                // 版本/损坏校验：坏文件不许覆盖好文件（任一方向）。
                if (localExists) {
                    const auto vc = SyncMerge::checkJsonVersion(localData);
                    if (!vc.ok) {
                        fail(QStringLiteral("本地文件%1").arg(vc.error));
                        return;
                    }
                }
                if (remoteExists) {
                    const auto vc = SyncMerge::checkJsonVersion(remoteData);
                    if (!vc.ok) {
                        fail(QStringLiteral("远程文件%1").arg(vc.error));
                        return;
                    }
                }
            }
            if (!remoteExists) {
                upload(localData, QStringLiteral("远程没有该文件，首次上传。"));
                return;
            }
            if (!localExists) {
                if (!writeLocal(remoteData))
                    return;
                run->report.details.append(
                    QStringLiteral("%1：本地没有该文件，已从远程下载。").arg(name));
                recordBaseline(remoteData);
                next();
                return;
            }
            const QString baseline =
                run->stateFiles.value(spec.remoteName)
                    .toObject()
                    .value(QStringLiteral("sha256"))
                    .toString();
            const SyncMerge::WholeFileDecision decision = SyncMerge::decideWholeFile(
                localData, remoteData, localModified,
                run->remoteModified.value(spec.remoteName), baseline);
            using Winner = SyncMerge::WholeFileWinner;
            if (decision.winner == Winner::Identical) {
                run->report.details.append(
                    QStringLiteral("%1：%2").arg(name, decision.reason));
                recordBaseline(localData);
                next();
                return;
            }
            if (decision.conflict) {
                ++run->report.conflicts;
                const QByteArray loserData =
                    decision.winner == Winner::Local ? remoteData : localData;
                const QString backupPath = conflictBackupPath(spec.localPath);
                QString backupErr;
                if (!SyncMerge::atomicWriteFile(backupPath, loserData, &backupErr)) {
                    fail(QStringLiteral("冲突备份写不了，已中止该文件以免丢数据：%1")
                             .arg(backupErr));
                    return;
                }
                run->report.details.append(
                    QStringLiteral("%1：%2 败方已备份到 %3 。")
                        .arg(name, decision.reason, backupPath));
            }
            if (decision.winner == Winner::Local) {
                upload(localData, decision.conflict
                                      ? QStringLiteral("已上传本地版。")
                                      : decision.reason);
            } else {
                if (!writeLocal(remoteData))
                    return;
                if (!decision.conflict)
                    run->report.details.append(
                        QStringLiteral("%1：%2").arg(name, decision.reason));
                recordBaseline(remoteData);
                next();
            }
        });
}

void SyncEngine::finishRun(Run* run)
{
    run->report.finishedAt = QDateTime::currentDateTime();
    run->report.error = run->failures.join(QStringLiteral("；"));
    if (run->client)
        run->client->deleteLater();
    const SyncReport report = run->report;
    delete run;
    m_running = false; // 先解锁再发信号，槽里可立即发起下一轮
    emit progress(report.ok() ? QStringLiteral("同步完成。")
                              : QStringLiteral("同步未完全成功。"),
                  0, 0);
    emit finished(report);
}

// ---------------------------------------------------------------------------
// CloudSyncCard
// ---------------------------------------------------------------------------

CloudSyncCard::CloudSyncCard(QWidget* parent)
    : QFrame(parent)
{
    setObjectName(QStringLiteral("card")); // 与 UiStyle::card 同款样式
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(14, 10, 14, 12);
    body->setSpacing(7);

    auto* head = new QHBoxLayout;
    head->addWidget(UiStyle::section(QStringLiteral("云同步（WebDAV）"), this));
    head->addStretch(1);
    m_enabled = new QCheckBox(QStringLiteral("启用"), this);
    head->addWidget(m_enabled);
    body->addLayout(head);
    body->addWidget(UiStyle::hint(
        QStringLiteral("把生词本、术语表等同步到你的 WebDAV 网盘（如坚果云、"
                       "Nextcloud、群晖），多台设备共用一份数据。密码只用于登录该网盘，"
                       "明文保存在本机配置文件中，请勿分享配置文件。"),
        this));

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::DontWrapRows);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(7);

    m_serverUrl = new QLineEdit(this);
    m_serverUrl->setPlaceholderText(QStringLiteral("https://dav.example.com/dav"));
    form->addRow(QStringLiteral("服务器地址"), m_serverUrl);

    m_username = new QLineEdit(this);
    m_username->setPlaceholderText(QStringLiteral("账号（部分网盘填邮箱）"));
    form->addRow(QStringLiteral("用户名"), m_username);

    auto* passwordRow = new QHBoxLayout;
    passwordRow->setSpacing(6);
    m_password = new QLineEdit(this);
    m_password->setEchoMode(QLineEdit::Password);
    m_password->setPlaceholderText(QStringLiteral("密码或应用专用密码"));
    m_showPassword = UiStyle::iconButton(QStringLiteral("eye"), QString(),
                                         QStringLiteral("显示/隐藏密码"), this);
    m_showPassword->setCheckable(true);
    passwordRow->addWidget(m_password, 1);
    passwordRow->addWidget(m_showPassword);
    form->addRow(QStringLiteral("密码"), passwordRow);

    m_remoteDir = new QLineEdit(this);
    m_remoteDir->setPlaceholderText(QStringLiteral("SnapTrans"));
    form->addRow(QStringLiteral("远程目录"), m_remoteDir);

    auto* contentRow = new QHBoxLayout;
    contentRow->setSpacing(14);
    m_syncVocab = new QCheckBox(QStringLiteral("生词本"), this);
    m_syncGlossary = new QCheckBox(QStringLiteral("术语表"), this);
    m_syncHistory = new QCheckBox(QStringLiteral("历史索引"), this);
    m_syncConfig = new QCheckBox(QStringLiteral("配置文件"), this);
    m_syncConfig->setToolTip(
        QStringLiteral("同步 config.ini：其中含 AI 密钥等敏感信息，"
                       "等于把密钥传到网盘，默认不勾选。"));
    contentRow->addWidget(m_syncVocab);
    contentRow->addWidget(m_syncGlossary);
    contentRow->addWidget(m_syncHistory);
    contentRow->addWidget(m_syncConfig);
    contentRow->addStretch(1);
    form->addRow(QStringLiteral("同步内容"), contentRow);

    auto* autoRow = new QHBoxLayout;
    autoRow->setSpacing(8);
    m_autoSync = new QCheckBox(QStringLiteral("自动同步，每"), this);
    m_interval = new QSpinBox(this);
    m_interval->setRange(5, 1440);
    m_interval->setValue(30);
    m_interval->setSuffix(QStringLiteral(" 分钟"));
    m_interval->setMinimumWidth(112);
    autoRow->addWidget(m_autoSync);
    autoRow->addWidget(m_interval);
    autoRow->addStretch(1);
    form->addRow(QString(), autoRow);
    body->addLayout(form);

    auto* buttonRow = new QHBoxLayout;
    buttonRow->setSpacing(8);
    m_testBtn = UiStyle::ghostButton(QStringLiteral("测试连接"), this);
    m_syncBtn = UiStyle::primaryButton(QStringLiteral("立即同步"), this);
    buttonRow->addWidget(m_testBtn);
    buttonRow->addWidget(m_syncBtn);
    buttonRow->addStretch(1);
    body->addLayout(buttonRow);

    m_lastSync = UiStyle::hint(QStringLiteral("上次同步：尚未同步"), this);
    body->addWidget(m_lastSync);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    body->addWidget(m_status);

    // ---- 信号接线 ----
    connect(m_enabled, &QCheckBox::toggled, this, [this](bool) {
        refreshEnabledState();
        emitSettingsChanged();
    });
    for (QLineEdit* edit : {m_serverUrl, m_username, m_password, m_remoteDir})
        connect(edit, &QLineEdit::editingFinished, this,
                &CloudSyncCard::emitSettingsChanged);
    connect(m_showPassword, &QPushButton::toggled, this, [this](bool show) {
        m_password->setEchoMode(show ? QLineEdit::Normal : QLineEdit::Password);
        m_showPassword->setIcon(UiStyle::lineIcon(
            show ? QStringLiteral("eye-off") : QStringLiteral("eye")));
    });
    for (QCheckBox* box : {m_syncVocab, m_syncGlossary, m_syncHistory, m_syncConfig})
        connect(box, &QCheckBox::toggled, this,
                [this](bool) { emitSettingsChanged(); });
    connect(m_autoSync, &QCheckBox::toggled, this, [this](bool) {
        refreshEnabledState();
        emitSettingsChanged();
    });
    connect(m_interval, &QSpinBox::valueChanged, this,
            [this](int) { emitSettingsChanged(); });
    connect(m_testBtn, &QPushButton::clicked, this,
            &CloudSyncCard::runTestConnection);
    connect(m_syncBtn, &QPushButton::clicked, this, [this]() {
        const CloudSyncSettings s = settings();
        const QString err = s.validationError();
        if (!err.isEmpty()) {
            setStatus(err, true);
            return;
        }
        setSyncing(true);
        emit syncRequested(s);
    });

    setSettings(CloudSyncSettings());
}

void CloudSyncCard::setSettings(const CloudSyncSettings& settings)
{
    m_loading = true;
    m_enabled->setChecked(settings.enabled);
    m_serverUrl->setText(settings.serverUrl);
    m_username->setText(settings.username);
    m_password->setText(settings.password);
    m_remoteDir->setText(settings.remoteDir);
    m_syncVocab->setChecked(settings.syncVocab);
    m_syncGlossary->setChecked(settings.syncGlossary);
    m_syncHistory->setChecked(settings.syncHistoryIndex);
    m_syncConfig->setChecked(settings.syncConfig);
    m_autoSync->setChecked(settings.autoSync);
    m_interval->setValue(qBound(5, settings.autoSyncIntervalMin, 1440));
    m_lastSyncAt = settings.lastSyncAt;
    m_lastSyncStatus = settings.lastSyncStatus;
    m_loading = false;
    setLastSync(m_lastSyncAt, m_lastSyncStatus);
    refreshEnabledState();
}

CloudSyncSettings CloudSyncCard::settings() const
{
    CloudSyncSettings s;
    s.enabled = m_enabled->isChecked();
    s.serverUrl = m_serverUrl->text().trimmed();
    s.username = m_username->text().trimmed();
    s.password = m_password->text();
    s.remoteDir = m_remoteDir->text().trimmed();
    if (s.remoteDir.isEmpty())
        s.remoteDir = QStringLiteral("SnapTrans");
    s.autoSync = m_autoSync->isChecked();
    s.autoSyncIntervalMin = m_interval->value();
    s.syncVocab = m_syncVocab->isChecked();
    s.syncGlossary = m_syncGlossary->isChecked();
    s.syncHistoryIndex = m_syncHistory->isChecked();
    s.syncConfig = m_syncConfig->isChecked();
    s.lastSyncAt = m_lastSyncAt;
    s.lastSyncStatus = m_lastSyncStatus;
    return s;
}

void CloudSyncCard::setProxy(const QNetworkProxy& proxy)
{
    m_proxy = proxy;
}

void CloudSyncCard::setSyncing(bool syncing)
{
    m_syncing = syncing;
    if (syncing)
        setStatus(QStringLiteral("正在同步…"));
    refreshEnabledState();
}

void CloudSyncCard::setStatus(const QString& text, bool error)
{
    UiStyle::setStatus(m_status, text, error);
}

void CloudSyncCard::setLastSync(const QDateTime& at, const QString& status)
{
    m_lastSyncAt = at;
    m_lastSyncStatus = status;
    if (!at.isValid()) {
        m_lastSync->setText(QStringLiteral("上次同步：尚未同步"));
        return;
    }
    QString text = QStringLiteral("上次同步：%1")
                       .arg(at.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    if (!status.isEmpty())
        text += QStringLiteral(" · %1").arg(status);
    m_lastSync->setText(text);
}

void CloudSyncCard::emitSettingsChanged()
{
    if (!m_loading)
        emit settingsChanged(settings());
}

void CloudSyncCard::refreshEnabledState()
{
    const bool on = m_enabled->isChecked();
    const bool busy = m_syncing || m_testing;
    for (QWidget* w : std::initializer_list<QWidget*>{
             m_serverUrl, m_username, m_password, m_showPassword, m_remoteDir,
             m_syncVocab, m_syncGlossary, m_syncHistory, m_syncConfig, m_autoSync})
        w->setEnabled(on && !busy);
    m_interval->setEnabled(on && m_autoSync->isChecked() && !busy);
    m_testBtn->setEnabled(on && !busy);
    m_syncBtn->setEnabled(on && !busy);
    m_syncBtn->setText(m_syncing ? QStringLiteral("同步中…")
                                 : QStringLiteral("立即同步"));
    m_testBtn->setText(m_testing ? QStringLiteral("测试中…")
                                 : QStringLiteral("测试连接"));
}

void CloudSyncCard::runTestConnection()
{
    const CloudSyncSettings s = settings();
    emit testRequested(s); // 仅通知，测试由卡片内部完成（见头文件）
    const QString err = s.validationError();
    if (!err.isEmpty()) {
        setStatus(err, true);
        return;
    }
    m_testing = true;
    refreshEnabledState();
    setStatus(QStringLiteral("正在测试连接…"));
    auto* client = new WebDavClient(s.toWebDavConfig(m_proxy), this);
    QPointer<CloudSyncCard> self(this);
    client->testConnection([self, client](const WebDavResult& r) {
        client->deleteLater();
        if (!self)
            return;
        self->m_testing = false;
        self->refreshEnabledState();
        if (r.ok)
            self->setStatus(QStringLiteral("连接成功：远程目录可读写，可以开始同步。"));
        else
            self->setStatus(r.error, true);
    });
}
