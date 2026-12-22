#pragma once
#include <QString>

// 全局配置：优先便携模式（exe 同目录 config.ini），否则应用数据目录
// （Windows %APPDATA%/SnapTrans、macOS ~/Library/Application Support/SnapTrans、
//  Linux ~/.local/share/SnapTrans）。
//
// 配置路径在进程内首次确定后即锁定：运行中途在 exe 目录新建 config.ini
// 不会让配置/日志路径漂移。测试可用 setConfigPathOverride() 或环境变量
// SNAPTRANS_CONFIG 指定隔离的配置文件。
class AppSettings
{
public:
    QString hotkeySnip = QStringLiteral("Ctrl+Alt+A");          // 截图热键
    QString hotkeyPinClipboard = QStringLiteral("Ctrl+Alt+P");  // 剪贴板贴图热键
    QString hotkeyTextTrans = QStringLiteral("Ctrl+Alt+T");     // 打开文字翻译窗口
    QString hotkeyOcrClipboard = QStringLiteral("Ctrl+Alt+O");  // OCR 提取剪贴板图片
    QString saveDir;                                    // 空 = 图片/SnapTrans
    QString ocrModel = QStringLiteral("small");          // OCR 模型等级：tiny | small | medium
    QString translator = QStringLiteral("local");   // local | google_free | deepl | baidu | mymemory
    QString targetLang = QStringLiteral("zh");
    QString fallbackLang = QStringLiteral("en");
    QString deeplKey;                                   // DeepL 密钥（free 版以 :fx 结尾）
    QString baiduAppId;                                 // 百度翻译 APP ID
    QString baiduKey;                                   // 百度翻译密钥
    QString localModelPath = QStringLiteral("models/Hy-MT3-1.8B-Q4_K_M.gguf"); // 本地 Hy-MT3 GGUF（相对路径基于程序目录）
    int localThreads = 0;                               // 本地推理线程数；0 = 自动（CPU 逻辑线程的一半，4~12）

    // 常规
    QString language = QStringLiteral("system");        // system | zh | en
    bool desktopSprite = true;                          // 显示桌面精灵（右下角悬浮小助手）
    // off | user（当前用户自启）| admin（Windows 计划任务，免 UAC）。
    // 非法值原样保留（不归一化为 off），由 SystemOptions::applyAutoStart
    // 报错且不触碰现有自启项，避免写错就删掉自启。
    QString autoStart = QStringLiteral("off");
    bool autoBackupConfig = true;                       // 退出时自动备份配置

    // 网络代理
    QString proxyMode = QStringLiteral("none");         // none | system | socks5 | http
    QString proxyHost = QStringLiteral("127.0.0.1");    // 本地 v2ray/xray 常见端口 10808
    int proxyPort = 10808;

    // 读取（文件不存在时用默认值）。每次 load 先重置为默认值，
    // 因此删掉某个键后重载即恢复该项默认；枚举字段做归一化校验。
    void load();
    // 把当前值写回文件。行保留式写入：只改动已知键的值，
    // 保留模板注释、未知键与手改内容。失败返回 false 并在 error 给出原因。
    bool sync(QString* error = nullptr) const;
    void ensureDefaultFile() const; // 首次运行生成带注释的模板
    QString configPath() const;     // 进程内锁定，见类注释
    QString logPath() const;
    QString resolvedSaveDir() const;

    // 锁定配置路径（selftest 隔离配置用）；应在首次 load/configPath 前调用。
    static void setConfigPathOverride(const QString& path);
    static QString configPathOverride();
};
