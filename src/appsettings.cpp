#include "appsettings.h"

#include <QCoreApplication>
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
; 翻译引擎：local（本地混元 Hy-MT3 大模型，离线，默认）| google_free（免密钥，需可达 google）| deepl | baidu | mymemory
translator=local
; 目标语言：zh en ja ko fr de ru es
targetLang=zh
; 当识别出的语言与目标语言相同时，改用此备用目标
fallbackLang=en
; DeepL API 密钥（free 版以 :fx 结尾）
deeplKey=
; 百度翻译开放平台 APP ID 与密钥
baiduAppId=
baiduKey=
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
    translator = normalizeEnum(
        str(QStringLiteral("General"), QStringLiteral("translator"), translator),
        {QStringLiteral("local"), QStringLiteral("google_free"), QStringLiteral("deepl"),
         QStringLiteral("baidu"), QStringLiteral("mymemory")},
        QStringLiteral("local"),
        {{QStringLiteral("google"), QStringLiteral("google_free")},
         {QStringLiteral("google-free"), QStringLiteral("google_free")},
         {QStringLiteral("hy-mt3"), QStringLiteral("local")}});
    targetLang = normalizeLang(str(QStringLiteral("General"), QStringLiteral("targetLang"), targetLang),
                               QStringLiteral("zh"));
    fallbackLang = normalizeLang(str(QStringLiteral("General"), QStringLiteral("fallbackLang"), fallbackLang),
                                 QStringLiteral("en"));
    deeplKey = str(QStringLiteral("General"), QStringLiteral("deeplKey"), QString());
    baiduAppId = str(QStringLiteral("General"), QStringLiteral("baiduAppId"), QString());
    baiduKey = str(QStringLiteral("General"), QStringLiteral("baiduKey"), QString());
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
        {QStringLiteral("General"), QStringLiteral("deeplKey"), deeplKey},
        {QStringLiteral("General"), QStringLiteral("baiduAppId"), baiduAppId},
        {QStringLiteral("General"), QStringLiteral("baiduKey"), baiduKey},
        {QStringLiteral("General"), QStringLiteral("localModelPath"), localModelPath},
        {QStringLiteral("General"), QStringLiteral("localThreads"), QString::number(localThreads)},
        {QStringLiteral("System"), QStringLiteral("language"), language},
        {QStringLiteral("System"), QStringLiteral("desktopSprite"),
         desktopSprite ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("System"), QStringLiteral("autoStart"), autoStart},
        {QStringLiteral("System"), QStringLiteral("autoBackupConfig"),
         autoBackupConfig ? QStringLiteral("true") : QStringLiteral("false")},
        {QStringLiteral("Network"), QStringLiteral("proxyMode"), proxyMode},
        {QStringLiteral("Network"), QStringLiteral("proxyHost"), proxyHost},
        {QStringLiteral("Network"), QStringLiteral("proxyPort"), QString::number(proxyPort)},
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
                               QStringLiteral("Network")}) {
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
