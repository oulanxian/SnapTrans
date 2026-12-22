#pragma once
#include <QString>

// 全局配置：优先便携模式（exe 同目录 config.ini），否则 %APPDATA%/SnapTrans/config.ini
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
    QString autoStart = QStringLiteral("off");          // off | user（注册表）| admin（计划任务，免UAC）
    bool autoBackupConfig = true;                       // 退出时自动备份配置

    // 网络代理
    QString proxyMode = QStringLiteral("none");         // none | system | socks5 | http
    QString proxyHost = QStringLiteral("127.0.0.1");    // 本地 v2ray/xray 常见端口 10808
    int proxyPort = 10808;

    void load();                 // 读取（文件不存在时用默认值）
    void sync() const;           // 把当前值写回文件
    void ensureDefaultFile() const; // 首次运行生成带注释的模板
    QString configPath() const;
    QString logPath() const;
    QString resolvedSaveDir() const;
};
