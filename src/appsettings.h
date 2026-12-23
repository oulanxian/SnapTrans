#pragma once
#include <QString>

#include "cloudsync.h" // CloudSyncSettings：WebDAV 云同步设置（[CloudSync] 段）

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
    QString translator = QStringLiteral("local");   // local | ai | google_free | mymemory
    QString targetLang = QStringLiteral("zh");
    QString fallbackLang = QStringLiteral("en");
    // AI 模型引擎（translator=ai 时生效）：协议决定请求格式，base/key/model 由用户填写
    QString aiProtocol = QStringLiteral("openai");      // openai | anthropic | gemini
    QString aiBaseUrl = QStringLiteral("https://api.openai.com"); // 接口地址（带不带 /v1、末尾斜杠均可）
    QString aiApiKey;                                   // AI 服务 API 密钥（明文存配置，勿分享）
    QString aiModel;                                    // 模型名，如 gpt-4o-mini / claude-... / gemini-...
    // 运行时字段（不落盘）：load 时旧引擎 deepl/baidu 已迁移为 ai，
    // 这里记录原引擎显示名（"DeepL" / "百度翻译"）供 UI 提示用户补填 AI 配置；
    // 未发生迁移时为空。每次 load 先重置，不会残留。
    QString legacyEngineMigrated;
    QString localModelPath = QStringLiteral("models/Hy-MT3-1.8B-Q4_K_M.gguf"); // 本地 Hy-MT3 GGUF（相对路径基于程序目录）
    int localThreads = 0;                               // 本地推理线程数；0 = 自动（CPU 逻辑线程的一半，4~12）

    // 常规
    QString language = QStringLiteral("system");        // system | zh | en
    bool desktopSprite = true;                          // 显示桌面精灵（右下角悬浮小助手）
    QString accent = QStringLiteral("teal");            // 强调色主题：teal|indigo|violet|green|graphite
    bool hideWindowsOnCapture = false;                  // 截图时自动隐藏桌面精灵与贴图
    // off | user（当前用户自启）| admin（Windows 计划任务，免 UAC）。
    // 非法值原样保留（不归一化为 off），由 SystemOptions::applyAutoStart
    // 报错且不触碰现有自启项，避免写错就删掉自启。
    QString autoStart = QStringLiteral("off");
    bool autoBackupConfig = true;                       // 退出时自动备份配置

    // 网络代理
    QString proxyMode = QStringLiteral("none");         // none | system | socks5 | http
    QString proxyHost = QStringLiteral("127.0.0.1");    // 本地 v2ray/xray 常见端口 10808
    int proxyPort = 10808;

    // 截图（[Capture] 段）
    int captureDelaySec = 0;                            // 延时截图秒数：0（立即）| 3 | 5 | 10，非法值归一化为 0
    bool silentCapture = false;                         // 静默截图：触发即全屏截图存文件，不打开框选界面
    QString silentCaptureDir;                           // 静默截图目录；空 = 跟随 saveDir（resolvedSaveDir）
    // 截图后动作链（多选，默认全关不改变原有行为；由 AppController::applyCaptureActions 执行）
    bool captureActionCopy = false;                     // 自动复制到剪贴板
    bool captureActionOcr = false;                      // 自动 OCR（结果进精灵小窗/结果面板）
    bool captureActionPin = false;                      // 自动贴图到桌面
    bool captureActionSave = false;                     // 自动存文件到保存目录
    int historyLimit = 50;                              // 历史上限（精灵 OCR/翻译历史等），范围 5~500
    bool glossaryEnabled = false;                       // 术语表开关：开启后翻译注入术语清单（AI 提示）并在译文后强制替换
    CloudSyncSettings cloudSync;                        // WebDAV 云同步（[CloudSync] 段，密码明文存配置勿分享）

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
    // 静默截图实际目录：silentCaptureDir 非空用它，否则跟随 resolvedSaveDir；不存在自动创建。
    QString resolvedSilentCaptureDir() const;

    // 锁定配置路径（selftest 隔离配置用）；应在首次 load/configPath 前调用。
    static void setConfigPathOverride(const QString& path);
    static QString configPathOverride();
};
