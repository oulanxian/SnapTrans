#include "appsettings.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QVariant>

namespace {

// 进程内锁定的配置路径：首次 configPath() 确定后不再变化。
QString& lockedPath()
{
    static QString path;
    return path;
}

const char kTemplate[] = R";;(
; SnapTrans 配置文件
; 修改后通过托盘菜单“重载配置”生效（或重启程序）
; 注意：本文件含翻译引擎密钥（明文），请勿分享；backups/ 里的备份同样含密钥。

[General]
; 截图热键，支持组合：Ctrl+Alt+A / F1 / Ctrl+Shift+PrtSc ...
; 注意避开 Snipaste 等已占用的 F1/F3；无修饰单键（F 键除外）会被拒绝
hotkeySnip=Ctrl+Alt+A
; 将剪贴板中的图片贴为贴图
hotkeyPinClipboard=Ctrl+Alt+P
; 打开“文字翻译”窗口（留空禁用）
hotkeyTextTrans=Ctrl+Alt+T
; OCR 提取剪贴板中的图片（留空禁用）
hotkeyOcrClipboard=Ctrl+Alt+O
; 截图保存目录（留空 = 图片/SnapTrans）
saveDir=
; OCR 模型等级：tiny（最快、体积最小）| small（均衡，默认）| medium（精度优先，较慢）
ocrModel=small
; 翻译引擎：local（本地混元 Hy-MT3 大模型，离线，默认）| ai（AI 模型，需在下方填协议/地址/密钥/模型）| google_free（免密钥，需可达 google）| mymemory
translator=local
; 目标语言：zh en ja ko fr de ru es
targetLang=zh
; 当识别出的语言与目标语言相同时，改用此备用目标
fallbackLang=en
; AI 模型协议：openai（OpenAI 兼容接口）| anthropic（Claude）| gemini（Google Gemini）
aiProtocol=openai
; AI 接口地址（末尾斜杠、带不带 /v1 或 /v1beta 均可自动容错）
;   openai 示例：https://api.openai.com（或任意 OpenAI 兼容网关）
;   anthropic 示例：https://api.anthropic.com
;   gemini 示例：https://generativelanguage.googleapis.com
aiBaseUrl=https://api.openai.com
; AI 服务 API 密钥（明文，勿分享本文件）
aiApiKey=
; AI 模型名（可在设置里“获取模型”后选择，或手动填写，如 gpt-4o-mini）
aiModel=
; 本地翻译模型（GGUF，相对路径基于程序目录；留空使用默认）
localModelPath=models/Hy-MT3-1.8B-Q4_K_M.gguf
; 本地推理线程数：0 = 自动
localThreads=0

[System]
; 界面语言：system（跟随系统）| zh | en
language=system
; 显示桌面精灵（屏幕右下角悬浮小助手，点击小窗直接 OCR / 翻译）
desktopSprite=true
; 开机自启动：off | user（当前用户）| admin（仅 Windows：计划任务以管理员运行，登录时免UAC）
autoStart=off
; 退出时自动备份配置到 backups/（保留最近 10 份，备份含密钥明文）
autoBackupConfig=true

[Network]
; 代理：none | system（跟随系统代理）| socks5 | http
proxyMode=none
proxyHost=127.0.0.1
proxyPort=10808

[Capture]
; 延时截图秒数：0（立即）| 3 | 5 | 10（触发后倒计时再进入截图，方便打开菜单/悬停状态）
captureDelaySec=0
; 静默截图：true 时触发截图热键直接全屏截图存文件、不打开框选界面（托盘提示保存位置）
silentCapture=false
; 静默截图保存目录（留空 = 跟随上面的 saveDir）
silentCaptureDir=
; 截图后动作链（多选，默认全关）：完成截图后自动执行
captureActionCopy=false
captureActionOcr=false
captureActionPin=false
captureActionSave=false
; 历史记录上限（精灵 OCR / 翻译历史等，5~500）
historyLimit=50
; 术语表开关：开启后翻译按术语表统一专有名词译法（AI 提示注入 + 译文后强制替换）
glossaryEnabled=false

[CloudSync]
; WebDAV 云同步：同步生词本 / 术语表 / 截图历史索引（可选含本配置文件，含密钥默认关）
; 密码明文存于本文件，请勿分享；也可在「设置 → 云同步」里填写与测试
enabled=false
serverUrl=
username=
password=
remoteDir=SnapTrans
autoSync=false
autoSyncIntervalMin=30
syncVocab=true
syncGlossary=true
syncHistoryIndex=true
syncConfig=false
lastSyncAt=
lastSyncStatus=
);;";

// 枚举归一化：trim + 小写 + 别名映射，不在允许集合内返回 fallback。
QString normalizeEnum(const QString& raw, const QStringList& allowed,
                      const QString& fallback,
                      const QList<QPair<QString, QString>>& aliases = {})
{
    QString v = raw.trimmed().toLower();
    for (const auto& [from, to] : aliases) {
        if (v == from)
            v = to;
    }
    return allowed.contains(v) ? v : fallback;
}

QString normalizeLang(const QString& raw, const QString& fallback)
{
    QString v = raw.trimmed().toLower().replace(QLatin1Char('_'), QLatin1Char('-'));
    v = v.section(QLatin1Char('-'), 0, 0); // zh-cn -> zh
    static const QStringList kLangs = {QStringLiteral("zh"), QStringLiteral("en"),
                                       QStringLiteral("ja"), QStringLiteral("ko"),
                                       QStringLiteral("fr"), QStringLiteral("de"),
                                       QStringLiteral("ru"), QStringLiteral("es")};
    return kLangs.contains(v) ? v : fallback;
}

bool parseBool(const QVariant& v, bool fallback)
{
    if (v.typeId() == QMetaType::Bool)
        return v.toBool();
    const QString s = v.toString().trimmed().toLower();
    if (s == QLatin1String("true") || s == QLatin1String("1") || s == QLatin1String("yes")
        || s == QLatin1String("on"))
        return true;
    if (s == QLatin1String("false") || s == QLatin1String("0") || s == QLatin1String("no")
        || s == QLatin1String("off"))
        return false;
    return fallback;
}

// 读键：优先 [section]，兼容旧模板误写的 [General\section] 段
// （QSettings 把它解析为 General/section 子组）。
QVariant readKey(const QSettings& s, const QString& section, const QString& key,
                 const QVariant& fallback)
{
    if (section.isEmpty() || section == QLatin1String("General")) {
        if (s.contains(key))
            return s.value(key);
        const QString generalKey = QStringLiteral("General/") + key;
        return s.contains(generalKey) ? s.value(generalKey) : fallback;
    }
    const QString full = section + QLatin1Char('/') + key;
    if (s.contains(full))
        return s.value(full);
    const QString legacy = QStringLiteral("General/") + section + QLatin1Char('/') + key;
    return s.contains(legacy) ? s.value(legacy) : fallback;
}

// INI 值转义：含特殊字符时用双引号包裹（QSettings IniFormat 可读回）。
QString iniValue(const QString& v)
{
    bool needQuote = v != v.trimmed();
    for (const QChar c : v) {
        if (c == QLatin1Char(';') || c == QLatin1Char('#') || c == QLatin1Char('=')
            || c == QLatin1Char('"') || c == QLatin1Char('\\') || c == QLatin1Char('\n')
            || c == QLatin1Char('\r') || c == QLatin1Char('\t'))
            needQuote = true;
    }
    if (!needQuote)
        return v;
    QString escaped = v;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"))
        .replace(QLatin1Char('"'), QStringLiteral("\\\""))
        .replace(QLatin1Char('\n'), QStringLiteral("\\n"))
        .replace(QLatin1Char('\r'), QStringLiteral("\\r"))
        .replace(QLatin1Char('\t'), QStringLiteral("\\t"));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

struct KeyValue {
    QString section; // "General" / "System" / "Network"
    QString key;
    QString value;
};

} // namespace

void AppSettings::setConfigPathOverride(const QString& path)
{
    lockedPath() = path;
}

QString AppSettings::configPathOverride()
{
    return lockedPath();
}

QString AppSettings::configPath() const
{
    QString& locked = lockedPath();
    if (!locked.isEmpty())
        return locked;

    const QString env = qEnvironmentVariable("SNAPTRANS_CONFIG").trimmed();
    if (!env.isEmpty()) {
        locked = QFileInfo(env).absoluteFilePath();
        return locked;
    }
    const QString portable = QCoreApplication::applicationDirPath() + QStringLiteral("/config.ini");
    if (QFile::exists(portable)) {
        locked = portable;
        return locked;
    }
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.snaptrans");
    QDir().mkpath(dir);
    locked = dir + QStringLiteral("/config.ini");
    return locked;
}

QString AppSettings::logPath() const
{
    return QFileInfo(configPath()).absolutePath() + QStringLiteral("/log.txt");
}

void AppSettings::ensureDefaultFile() const
{
    const QString path = configPath();
    if (QFile::exists(path))
        return;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        f.write(kTemplate);
        f.commit();
    }
}

void AppSettings::load()
{
    // 先重置为默认值：删键即恢复默认，重载不会残留旧值。
    *this = AppSettings();
    ensureDefaultFile();
    QSettings s(configPath(), QSettings::IniFormat);

    auto str = [&s](const QString& section, const QString& key, const QString& fallback) {
        return readKey(s, section, key, fallback).toString().trimmed();
    };

    hotkeySnip = str(QStringLiteral("General"), QStringLiteral("hotkeySnip"), hotkeySnip);
    hotkeyPinClipboard = str(QStringLiteral("General"), QStringLiteral("hotkeyPinClipboard"), hotkeyPinClipboard);
    hotkeyTextTrans = str(QStringLiteral("General"), QStringLiteral("hotkeyTextTrans"), hotkeyTextTrans);
    hotkeyOcrClipboard = str(QStringLiteral("General"), QStringLiteral("hotkeyOcrClipboard"), hotkeyOcrClipboard);
    saveDir = str(QStringLiteral("General"), QStringLiteral("saveDir"), QString());
    ocrModel = normalizeEnum(
        str(QStringLiteral("General"), QStringLiteral("ocrModel"), ocrModel),
        {QStringLiteral("tiny"), QStringLiteral("small"), QStringLiteral("medium")},
        QStringLiteral("small"));
    {
        // 旧引擎迁移：deepl/baidu 已下线，统一迁到 ai 并记录原引擎名供 UI 提示补填配置。
        // 旧 deeplKey/baiduAppId/baiduKey 键行不删除（行保留式 sync 把它们当未知键原样保留），
        // 只是不再读取。未知引擎值归一化为 local。
        const QString raw = str(QStringLiteral("General"), QStringLiteral("translator"),
                                translator)
                                .toLower();
        if (raw == QLatin1String("deepl")) {
            translator = QStringLiteral("ai");
            legacyEngineMigrated = QStringLiteral("DeepL");
        } else if (raw == QLatin1String("baidu")) {
            translator = QStringLiteral("ai");
            legacyEngineMigrated = QStringLiteral("百度翻译");
        } else {
            translator = normalizeEnum(
                raw,
                {QStringLiteral("local"), QStringLiteral("ai"),
                 QStringLiteral("google_free"), QStringLiteral("mymemory")},
                QStringLiteral("local"),
                {{QStringLiteral("google"), QStringLiteral("google_free")},
                 {QStringLiteral("google-free"), QStringLiteral("google_free")},
                 {QStringLiteral("hy-mt3"), QStringLiteral("local")}});
        }
    }
    targetLang = normalizeLang(str(QStringLiteral("General"), QStringLiteral("targetLang"), targetLang),
                               QStringLiteral("zh"));
    fallbackLang = normalizeLang(str(QStringLiteral("General"), QStringLiteral("fallbackLang"), fallbackLang),
                                 QStringLiteral("en"));
    aiProtocol = normalizeEnum(
        str(QStringLiteral("General"), QStringLiteral("aiProtocol"), aiProtocol),
        {QStringLiteral("openai"), QStringLiteral("anthropic"), QStringLiteral("gemini")},
        QStringLiteral("openai"));
    // aiBaseUrl：删键恢复默认地址；显式写空则保留空（视为未配置，翻译时给出填写指引）
    aiBaseUrl = str(QStringLiteral("General"), QStringLiteral("aiBaseUrl"), aiBaseUrl);
    aiApiKey = str(QStringLiteral("General"), QStringLiteral("aiApiKey"), QString());
    aiModel = str(QStringLiteral("General"), QStringLiteral("aiModel"), QString());
    localModelPath = str(QStringLiteral("General"), QStringLiteral("localModelPath"), localModelPath);
    if (localModelPath.isEmpty())
        localModelPath = AppSettings().localModelPath;
    bool ok = false;
    const int threads = readKey(s, QStringLiteral("General"), QStringLiteral("localThreads"), 0)
                            .toInt(&ok);
    localThreads = ok ? qBound(0, threads, 64) : 0;

    language = normalizeEnum(
        str(QStringLiteral("System"), QStringLiteral("language"), language),
        {QStringLiteral("system"), QStringLiteral("zh"), QStringLiteral("en")},
        QStringLiteral("system"),
        {{QStringLiteral("zh-cn"), QStringLiteral("zh")},
         {QStringLiteral("zh_cn"), QStringLiteral("zh")},
         {QStringLiteral("en-us"), QStringLiteral("en")},
         {QStringLiteral("auto"), QStringLiteral("system")}});
    desktopSprite = parseBool(readKey(s, QStringLiteral("System"),
                                      QStringLiteral("desktopSprite"), desktopSprite),
                              true);
    accent = str(QStringLiteral("System"), QStringLiteral("accent"), accent).toLower();
    if (accent != QLatin1String("teal") && accent != QLatin1String("indigo")
        && accent != QLatin1String("violet") && accent != QLatin1String("green")
        && accent != QLatin1String("graphite"))
        accent = QStringLiteral("teal");
    hideWindowsOnCapture = parseBool(readKey(s, QStringLiteral("System"),
                                             QStringLiteral("hideWindowsOnCapture"),
                                             hideWindowsOnCapture),
                                     false);
    // autoStart：合法值归一化大小写；非法值原样保留，applyAutoStart 报错且不删现有自启。
    {
        const QString raw = str(QStringLiteral("System"), QStringLiteral("autoStart"), autoStart);
        const QString lower = raw.toLower();
        if (lower == QLatin1String("off") || lower == QLatin1String("false")
            || lower == QLatin1String("0") || lower == QLatin1String("no"))
            autoStart = QStringLiteral("off");
        else if (lower == QLatin1String("user") || lower == QLatin1String("true")
                 || lower == QLatin1String("1") || lower == QLatin1String("yes"))
            autoStart = QStringLiteral("user");
        else if (lower == QLatin1String("admin"))
            autoStart = QStringLiteral("admin");
        else
            autoStart = raw; // 非法：保留，等待报错/用户修正
    }
    autoBackupConfig = parseBool(readKey(s, QStringLiteral("System"),
                                         QStringLiteral("autoBackupConfig"), autoBackupConfig),
                                 true);

    proxyMode = normalizeEnum(
        str(QStringLiteral("Network"), QStringLiteral("proxyMode"), proxyMode),
        {QStringLiteral("none"), QStringLiteral("system"), QStringLiteral("socks5"),
         QStringLiteral("http")},
        QStringLiteral("none"),
        {{QStringLiteral("socks"), QStringLiteral("socks5")},
         {QStringLiteral("off"), QStringLiteral("none")}});
    proxyHost = str(QStringLiteral("Network"), QStringLiteral("proxyHost"), proxyHost);
    if (proxyHost.isEmpty())
        proxyHost = QStringLiteral("127.0.0.1");
    const int port = readKey(s, QStringLiteral("Network"), QStringLiteral("proxyPort"), proxyPort)
                         .toInt(&ok);
    proxyPort = (ok && port >= 1 && port <= 65535) ? port : 10808;

    // [Capture] 截图：延时只认 0/3/5/10，其余归一化为 0（立即），避免手改出超长倒计时。
    const int delay = readKey(s, QStringLiteral("Capture"),
                              QStringLiteral("captureDelaySec"), captureDelaySec)
                          .toInt(&ok);
    captureDelaySec = (ok && (delay == 3 || delay == 5 || delay == 10)) ? delay : 0;
    silentCapture = parseBool(readKey(s, QStringLiteral("Capture"),
                                      QStringLiteral("silentCapture"), silentCapture),
                              false);
    silentCaptureDir = str(QStringLiteral("Capture"), QStringLiteral("silentCaptureDir"),
                           QString());
    captureActionCopy = parseBool(readKey(s, QStringLiteral("Capture"),
                                          QStringLiteral("captureActionCopy"), captureActionCopy),
                                  false);
    captureActionOcr = parseBool(readKey(s, QStringLiteral("Capture"),
                                         QStringLiteral("captureActionOcr"), captureActionOcr),
                                 false);
    captureActionPin = parseBool(readKey(s, QStringLiteral("Capture"),
                                         QStringLiteral("captureActionPin"), captureActionPin),
                                 false);
    captureActionSave = parseBool(readKey(s, QStringLiteral("Capture"),
                                          QStringLiteral("captureActionSave"), captureActionSave),
                                  false);
    const int limit = readKey(s, QStringLiteral("Capture"),
                              QStringLiteral("historyLimit"), historyLimit)
                          .toInt(&ok);
    historyLimit = ok ? qBound(5, limit, 500) : 50;
    glossaryEnabled = parseBool(readKey(s, QStringLiteral("Capture"),
                                        QStringLiteral("glossaryEnabled"), glossaryEnabled),
                                false);

    // [CloudSync] WebDAV 云同步
    const QString cs = QStringLiteral("CloudSync");
    cloudSync.enabled = parseBool(readKey(s, cs, QStringLiteral("enabled"), false), false);
    cloudSync.serverUrl = str(cs, QStringLiteral("serverUrl"), QString());
    cloudSync.username = str(cs, QStringLiteral("username"), QString());
    cloudSync.password = str(cs, QStringLiteral("password"), QString());
    cloudSync.remoteDir = str(cs, QStringLiteral("remoteDir"),
                              QStringLiteral("SnapTrans"));
    cloudSync.autoSync = parseBool(readKey(s, cs, QStringLiteral("autoSync"), false), false);
    const int interval = readKey(s, cs, QStringLiteral("autoSyncIntervalMin"), 30).toInt(&ok);
    cloudSync.autoSyncIntervalMin = ok ? qBound(5, interval, 1440) : 30;
    cloudSync.syncVocab = parseBool(readKey(s, cs, QStringLiteral("syncVocab"), true), true);
    cloudSync.syncGlossary = parseBool(readKey(s, cs, QStringLiteral("syncGlossary"), true), true);
    cloudSync.syncHistoryIndex = parseBool(
        readKey(s, cs, QStringLiteral("syncHistoryIndex"), true), true);
    cloudSync.syncConfig = parseBool(readKey(s, cs, QStringLiteral("syncConfig"), false), false);
    cloudSync.lastSyncAt = QDateTime::fromString(
        str(cs, QStringLiteral("lastSyncAt"), QString()), Qt::ISODate);
    cloudSync.lastSyncStatus = str(cs, QStringLiteral("lastSyncStatus"), QString());
}

bool AppSettings::sync(QString* error) const
{
    if (error)
        error->clear();
    const QString path = configPath();
    const QString dir = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(dir)) {
        if (error)
            *error = QStringLiteral("无法创建配置目录：%1").arg(QDir::toNativeSeparators(dir));
        return false;
    }
    ensureDefaultFile();

    const QList<KeyValue> entries = {
        {QStringLiteral("General"), QStringLiteral("hotkeySnip"), hotkeySnip},
        {QStringLiteral("General"), QStringLiteral("hotkeyPinClipboard"), hotkeyPinClipboard},
        {QStringLiteral("General"), QStringLiteral("hotkeyTextTrans"), hotkeyTextTrans},
        {QStringLiteral("General"), QStringLiteral("hotkeyOcrClipboard"), hotkeyOcrClipboard},
        {QStringLiteral("General"), QStringLiteral("saveDir"), saveDir},
        {QStringLiteral("General"), QStringLiteral("ocrModel"), ocrModel},
        {QStringLiteral("General"), QStringLiteral("translator"), translator},
        {QStringLiteral("General"), QStringLiteral("targetLang"), targetLang},
        {QStringLiteral("General"), QStringLiteral("fallbackLang"), fallbackLang},
        {QStringLiteral("General"), QStringLiteral("aiProtocol"), aiProtocol},
        {QStringLiteral("General"), QStringLiteral("aiBaseUrl"), aiBaseUrl},
        {QStringLiteral("General"), QStringLiteral("aiApiKey"), aiApiKey},
        {QStringLiteral("General"), QStringLiteral("aiModel"), aiModel},
        {QStringLiteral("General"), QStringLiteral("localModelPath"), localModelPath},
        {QStringLiteral("General"), QStringLiteral("localThreads"), QString::number(localThreads)},
        {QStringLiteral("System"), QStringLiteral("language"), language},
        {QStringLiteral("System"), QStringLiteral("desktopSprite"),
         desktopSprite ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("System"), QStringLiteral("accent"), accent},
        {QStringLiteral("System"), QStringLiteral("hideWindowsOnCapture"),
         hideWindowsOnCapture ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("System"), QStringLiteral("autoStart"), autoStart},
        {QStringLiteral("System"), QStringLiteral("autoBackupConfig"),
         autoBackupConfig ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("Network"), QStringLiteral("proxyMode"), proxyMode},
        {QStringLiteral("Network"), QStringLiteral("proxyHost"), proxyHost},
        {QStringLiteral("Network"), QStringLiteral("proxyPort"), QString::number(proxyPort)},
        {QStringLiteral("Capture"), QStringLiteral("captureDelaySec"),
         QString::number(captureDelaySec)},
        {QStringLiteral("Capture"), QStringLiteral("silentCapture"),
         silentCapture ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("Capture"), QStringLiteral("silentCaptureDir"), silentCaptureDir},
        {QStringLiteral("Capture"), QStringLiteral("captureActionCopy"),
         captureActionCopy ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("Capture"), QStringLiteral("captureActionOcr"),
         captureActionOcr ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("Capture"), QStringLiteral("captureActionPin"),
         captureActionPin ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("Capture"), QStringLiteral("captureActionSave"),
         captureActionSave ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("Capture"), QStringLiteral("historyLimit"),
         QString::number(historyLimit)},
        {QStringLiteral("Capture"), QStringLiteral("glossaryEnabled"),
         glossaryEnabled ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("CloudSync"), QStringLiteral("enabled"),
         cloudSync.enabled ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("CloudSync"), QStringLiteral("serverUrl"), cloudSync.serverUrl},
        {QStringLiteral("CloudSync"), QStringLiteral("username"), cloudSync.username},
        {QStringLiteral("CloudSync"), QStringLiteral("password"), cloudSync.password},
        {QStringLiteral("CloudSync"), QStringLiteral("remoteDir"), cloudSync.remoteDir},
        {QStringLiteral("CloudSync"), QStringLiteral("autoSync"),
         cloudSync.autoSync ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("CloudSync"), QStringLiteral("autoSyncIntervalMin"),
         QString::number(cloudSync.autoSyncIntervalMin)},
        {QStringLiteral("CloudSync"), QStringLiteral("syncVocab"),
         cloudSync.syncVocab ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("CloudSync"), QStringLiteral("syncGlossary"),
         cloudSync.syncGlossary ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("CloudSync"), QStringLiteral("syncHistoryIndex"),
         cloudSync.syncHistoryIndex ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("CloudSync"), QStringLiteral("syncConfig"),
         cloudSync.syncConfig ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("CloudSync"), QStringLiteral("lastSyncAt"),
         cloudSync.lastSyncAt.isValid()
             ? cloudSync.lastSyncAt.toString(Qt::ISODate) : QString()},
        {QStringLiteral("CloudSync"), QStringLiteral("lastSyncStatus"),
         cloudSync.lastSyncStatus},
    };

    // 行保留式写入：保留注释/未知键，只替换已知键所在行；
    // 旧模板的 [General\System]、[General\Network] 段整体移除（值已由 load 迁移）。
    QStringList lines;
    {
        QFile f(path);
        if (f.exists() && !f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            if (error)
                *error = QStringLiteral("无法读取现有配置：%1（%2）")
                             .arg(QDir::toNativeSeparators(path), f.errorString());
            return false;
        }
        if (f.isOpen())
            lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
    }

    QSet<QString> written; // "section/key"
    QStringList out;
    QString section;       // 当前段名（原样）
    bool droppingLegacy = false;
    for (const QString& line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QLatin1Char('[')) && trimmed.endsWith(QLatin1Char(']'))) {
            section = trimmed.mid(1, trimmed.size() - 2).trimmed();
            droppingLegacy = section == QLatin1String("General\\System")
                || section == QLatin1String("General\\Network")
                || section == QLatin1String("General/System")
                || section == QLatin1String("General/Network");
            if (!droppingLegacy)
                out << line;
            continue;
        }
        if (droppingLegacy)
            continue;
        // 键行：key=value（注释/空行原样保留）
        const int eq = trimmed.indexOf(QLatin1Char('='));
        bool replaced = false;
        if (eq > 0 && !trimmed.startsWith(QLatin1Char(';')) && !trimmed.startsWith(QLatin1Char('#'))) {
            const QString key = trimmed.left(eq).trimmed();
            const QString effectiveSection = section.isEmpty() ? QStringLiteral("General") : section;
            for (const KeyValue& e : entries) {
                const bool sectionMatch = e.section == effectiveSection
                    || (e.section == QLatin1String("General") && effectiveSection.isEmpty());
                if (sectionMatch && e.key == key) {
                    const QString id = e.section + QLatin1Char('/') + e.key;
                    if (!written.contains(id)) {
                        out << e.key + QLatin1Char('=') + iniValue(e.value);
                        written.insert(id);
                    }
                    replaced = true; // 重复键行丢弃，只留第一处
                    break;
                }
            }
        }
        if (!replaced)
            out << line;
    }
    // 补齐文件中缺失的键（按段追加到文末对应段；段不存在则新建）
    for (const QString& sec : {QStringLiteral("General"), QStringLiteral("System"),
                               QStringLiteral("Network"), QStringLiteral("Capture"),
                               QStringLiteral("CloudSync")}) {
        QStringList missing;
        for (const KeyValue& e : entries) {
            if (e.section == sec && !written.contains(sec + QLatin1Char('/') + e.key))
                missing << e.key + QLatin1Char('=') + iniValue(e.value);
        }
        if (missing.isEmpty())
            continue;
        // 找该段最后一行位置插入；找不到则文末新建段
        int insertAt = -1;
        QString cur;
        for (int i = 0; i < out.size(); ++i) {
            const QString t = out.at(i).trimmed();
            if (t.startsWith(QLatin1Char('[')) && t.endsWith(QLatin1Char(']'))) {
                if (cur == sec)
                    insertAt = i; // 段结束处
                cur = t.mid(1, t.size() - 2).trimmed();
            }
        }
        if (cur == sec)
            insertAt = out.size();
        if (insertAt < 0) {
            if (!out.isEmpty() && !out.last().trimmed().isEmpty())
                out << QString();
            out << QStringLiteral("[%1]").arg(sec);
            out += missing;
        } else {
            for (int i = missing.size() - 1; i >= 0; --i)
                out.insert(insertAt, missing.at(i));
        }
    }

    QString content = out.join(QLatin1Char('\n'));
    if (!content.endsWith(QLatin1Char('\n')))
        content += QLatin1Char('\n');

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error)
            *error = QStringLiteral("无法写入配置：%1（%2）")
                         .arg(QDir::toNativeSeparators(path), f.errorString());
        return false;
    }
    const QByteArray data = content.toUtf8();
    if (f.write(data) != data.size() || !f.commit()) {
        if (error)
            *error = QStringLiteral("写入配置失败：%1（%2）")
                         .arg(QDir::toNativeSeparators(path), f.errorString());
        return false;
    }
    // 配置含密钥明文：尽量收紧为仅当前用户可读写（Windows 上为近似）。
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

QString AppSettings::resolvedSaveDir() const
{
    QString d = saveDir;
    if (d.isEmpty()) {
        d = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)
            + QStringLiteral("/SnapTrans");
    }
    QDir().mkpath(d);
    return d;
}

QString AppSettings::resolvedSilentCaptureDir() const
{
    if (silentCaptureDir.trimmed().isEmpty())
        return resolvedSaveDir();
    QDir().mkpath(silentCaptureDir);
    return silentCaptureDir;
}
