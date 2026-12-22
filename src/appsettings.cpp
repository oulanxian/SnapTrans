#include "appsettings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>

static const char kTemplate[] = R";;(
; SnapTrans 配置文件
; 修改后通过托盘菜单“重载配置”生效（或重启程序）

[General]
; 截图热键，支持组合：Ctrl+Alt+A / F1 / Ctrl+Shift+PrtSc ...
; 注意避开 Snipaste 等已占用的 F1/F3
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

[General\System]
; 界面语言：system（跟随系统）| zh | en
language=system
; 显示桌面精灵（屏幕右下角悬浮小助手，点击小窗直接 OCR / 翻译）
desktopSprite=true
; 开机自启动：off | user（当前用户注册表）| admin（计划任务以管理员运行，登录时免UAC）
autoStart=off
; 退出时自动备份配置到 backups/（保留最近 10 份）
autoBackupConfig=true

[General\Network]
; 代理：none | system（跟随系统代理）| socks5 | http
proxyMode=none
proxyHost=127.0.0.1
proxyPort=10808
);;";

QString AppSettings::configPath() const
{
    const QString portable = QCoreApplication::applicationDirPath() + QStringLiteral("/config.ini");
    if (QFile::exists(portable))
        return portable;
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir + QStringLiteral("/config.ini");
}

QString AppSettings::logPath() const
{
    const QFileInfo fi(configPath());
    return fi.absolutePath() + QStringLiteral("/log.txt");
}

void AppSettings::ensureDefaultFile() const
{
    const QString path = configPath();
    if (QFile::exists(path))
        return;
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        f.write(kTemplate);
        f.close();
    }
}

void AppSettings::load()
{
    ensureDefaultFile();
    QSettings s(configPath(), QSettings::IniFormat);
    hotkeySnip          = s.value(QStringLiteral("hotkeySnip"), hotkeySnip).toString();
    hotkeyPinClipboard  = s.value(QStringLiteral("hotkeyPinClipboard"), hotkeyPinClipboard).toString();
    hotkeyTextTrans     = s.value(QStringLiteral("hotkeyTextTrans"), hotkeyTextTrans).toString();
    hotkeyOcrClipboard  = s.value(QStringLiteral("hotkeyOcrClipboard"), hotkeyOcrClipboard).toString();
    saveDir             = s.value(QStringLiteral("saveDir")).toString();
    ocrModel            = s.value(QStringLiteral("ocrModel"), ocrModel).toString().trimmed().toLower();
    if (ocrModel != QLatin1String("tiny") && ocrModel != QLatin1String("small")
        && ocrModel != QLatin1String("medium"))
        ocrModel = QStringLiteral("small");
    translator          = s.value(QStringLiteral("translator"), translator).toString();
    targetLang          = s.value(QStringLiteral("targetLang"), targetLang).toString();
    fallbackLang        = s.value(QStringLiteral("fallbackLang"), fallbackLang).toString();
    deeplKey            = s.value(QStringLiteral("deeplKey")).toString();
    baiduAppId          = s.value(QStringLiteral("baiduAppId")).toString();
    baiduKey            = s.value(QStringLiteral("baiduKey")).toString();
    localModelPath      = s.value(QStringLiteral("localModelPath"), localModelPath).toString();
    localThreads        = s.value(QStringLiteral("localThreads"), localThreads).toInt();

    s.beginGroup(QStringLiteral("System"));
    language            = s.value(QStringLiteral("language"), language).toString();
    desktopSprite       = s.value(QStringLiteral("desktopSprite"), desktopSprite).toBool();
    autoStart           = s.value(QStringLiteral("autoStart"), autoStart).toString();
    autoBackupConfig    = s.value(QStringLiteral("autoBackupConfig"), autoBackupConfig).toBool();
    s.endGroup();

    s.beginGroup(QStringLiteral("Network"));
    proxyMode           = s.value(QStringLiteral("proxyMode"), proxyMode).toString();
    proxyHost           = s.value(QStringLiteral("proxyHost"), proxyHost).toString();
    proxyPort           = s.value(QStringLiteral("proxyPort"), proxyPort).toInt();
    s.endGroup();
}

void AppSettings::sync() const
{
    QSettings s(configPath(), QSettings::IniFormat);
    s.setValue(QStringLiteral("hotkeySnip"), hotkeySnip);
    s.setValue(QStringLiteral("hotkeyPinClipboard"), hotkeyPinClipboard);
    s.setValue(QStringLiteral("hotkeyTextTrans"), hotkeyTextTrans);
    s.setValue(QStringLiteral("hotkeyOcrClipboard"), hotkeyOcrClipboard);
    s.setValue(QStringLiteral("saveDir"), saveDir);
    s.setValue(QStringLiteral("ocrModel"), ocrModel);
    s.setValue(QStringLiteral("translator"), translator);
    s.setValue(QStringLiteral("targetLang"), targetLang);
    s.setValue(QStringLiteral("fallbackLang"), fallbackLang);
    s.setValue(QStringLiteral("deeplKey"), deeplKey);
    s.setValue(QStringLiteral("baiduAppId"), baiduAppId);
    s.setValue(QStringLiteral("baiduKey"), baiduKey);
    s.setValue(QStringLiteral("localModelPath"), localModelPath);
    s.setValue(QStringLiteral("localThreads"), localThreads);
    s.setValue(QStringLiteral("System/language"), language);
    s.setValue(QStringLiteral("System/desktopSprite"), desktopSprite);
    s.setValue(QStringLiteral("System/autoStart"), autoStart);
    s.setValue(QStringLiteral("System/autoBackupConfig"), autoBackupConfig);
    s.setValue(QStringLiteral("Network/proxyMode"), proxyMode);
    s.setValue(QStringLiteral("Network/proxyHost"), proxyHost);
    s.setValue(QStringLiteral("Network/proxyPort"), proxyPort);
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
