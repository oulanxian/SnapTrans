#pragma once
#include <QObject>
#include <QPointer>
#include <QStringList>

#include "appsettings.h"

class CaptureHistory;
class CaptureOverlay;
class DesktopSprite;
class Glossary;
class HistoryPanel;
class PinWindow;
class SyncEngine;
class VocabPanel;
class VocabStore;
class HotkeyManager;
class OcrToolWindow;
class QAction;
class QEvent;
class QImage;
class QLabel;
class QObject;
class QPoint;
class QSystemTrayIcon;
class QTimer;
class QScreen;
class QTranslator;
class SettingsDialog;
class TextTranslateDialog;
class QWidget;

// 应用总控：托盘、热键分发、截图流程、文字翻译 / OCR 提取窗口
class AppController : public QObject
{
    Q_OBJECT
public:
    explicit AppController(QObject* parent = nullptr);
    ~AppController() override;
    void start();
    // 第二实例唤起 / 托盘外入口：打开精灵小窗（精灵被关闭时先启用）
    void showMainWindow();

    // 截图后动作链执行入口（供集成调用）：截图流程拿到最终图后调用一次，
    // 按设置 captureActionCopy/Ocr/Pin/Save 依次执行自动复制 / OCR（优先进
    // 精灵聊天气泡，气泡不可用时弹 OCR 结果面板）/ 贴图（鼠标位置）/ 存文件
    // （resolvedSaveDir，Snap_时间戳.png，托盘提示结果）。四项默认全关，
    // 未开启时本函数为 no-op，不改变原有截图行为。
    // CaptureOverlay 完成点经 captureCompleted 信号调用（带 source 跳过
    // 已手动执行的同项）；静默/长截图内部已调用，勿再叠加。
    void applyCaptureActions(const QImage& image);

signals:
    // 精灵轮盘「历史」：总控已直接打开截图历史窗口，本信号仅作通知保留。
    void historyRequested();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // 倒计时浮层 Esc/点击取消

private slots:
    void snipRequested();          // 按设置分发：延时倒计时 / 静默存文件 / 框选截图
    void silentCaptureRequested(); // 托盘入口：延时（若设置）后静默全屏存文件
    void pinClipboardRequested();
    void textTranslateRequested();
    void ocrClipboardRequested();
    void setSpriteEnabled(bool on);
    void reloadSettings();
    void applyReload(bool silent); // silent=设置自动保存触发：不弹成功托盘、自启未变不重复 apply
    void openSettings();
    void editConfig();
    void openSaveDir();
    void disablePenetration();
    void closeAllPins();
    void openHistory();
    void openVocab(bool startReview = false);
    void colorPickRequested();
    void syncNowRequested();
    void quitApp();
    // 精灵气泡「打开面板」入口（气泡不可用/用户要完整面板时）：原 OCR/翻译
    // 结果面板不删，气泡侧发 bubblePanelRequested(QImage,bool) 即接到这里。
    void openResultPanel(const QImage& image, bool thenTranslate);

private:
    static QString withHotkey(const QString& text, const QString& key);
    QStringList registerHotkeys();
    // 按当前热键与注册失败列表刷新托盘菜单标注
    void updateTrayHotkeyLabels(const QStringList& failed);
    void applyLanguage();  // 应用 Qt 内置对话框翻译
    void applyProxy();     // 全局系统代理
    void showTextDialog(); // 创建（如有需要）并显示文字翻译窗口
    void showOcrDialog();  // 创建（如有需要）并显示 OCR 提取窗口
    void startSnipOverlay(const QString& pendingAction = QString()); // 立即框选；pendingAction 为精灵外环动作，选区成立后自动执行
    void silentCaptureNow();   // 立即静默全屏截图存文件 + 托盘提示 + 动作链（跳过存文件）
    void beginCapture(bool silent, const QString& pendingAction = QString()); // 延时设置 >0 时先倒计时浮层，否则直接执行
    void startCountdown(bool silent, const QString& pendingAction = QString());
    void cancelCountdown();
    void finishCountdown();
    // 存 PNG 到目录（Snap_yyyyMMdd_HHmmss_zzz.png），成功返回完整路径，失败返回空并填 error
    QString saveCaptureImage(const QImage& image, const QString& dir, QString* error);
    // source: copy/save/pin/ocr/translate/long/silent，跳过动作链同项防重复
    void applyCaptureActionsImpl(const QImage& image, const QImage& ocrImage,
                                 const QPoint& at, const QString& source);
    void onCaptureCompleted(const QImage& image, const QImage& ocrImage,
                            const QString& source, const QPoint& at);
    void handleOcrImage(const QImage& image, const QPoint& at);
    void handleTranslateImage(const QImage& image, const QPoint& at);
    // 截图 OCR/翻译优先进精灵聊天气泡：精灵启用时动态调用其
    // Q_INVOKABLE bool recognizeImageInBubble(const QImage&, bool)
    // （thenTranslate=false 只 OCR、true OCR 后翻译，结果出在气泡里、
    // 不展开小窗；返回 false=气泡不可用/未接单）。接口尚不存在、精灵
    // 未启用或返回 false 时返回 false，调用方回退原结果面板。
    bool trySpriteBubble(const QImage& image, bool thenTranslate);
    void openResultPanelAt(const QImage& image, bool thenTranslate,
                           const QPoint& at);
    PinWindow* pinAndWire(const QImage& image, const QPoint& at);
    void startLongCapture(const QRect& selectionGlobal, QScreen* screen);
    void startGifRecord(const QRect& selectionGlobal, QScreen* screen);
    void showLongCaptureResult(const QImage& image, const QPoint& at);
    void runCloudSync(const CloudSyncSettings& settings);
    void refreshAutoSync();
    void reloadSyncedData(bool configSynced);
    void updateVocabTrayLabel();
    QString dataDir() const; // vocab/glossary/history 所在目录（AppData）

    AppSettings m_settings;
    CaptureHistory* m_history = nullptr;
    VocabStore* m_vocab = nullptr;
    Glossary* m_glossary = nullptr;
    SyncEngine* m_syncEngine = nullptr;
    HotkeyManager* m_hotkeys = nullptr;
    QSystemTrayIcon* m_tray = nullptr;
    QAction* m_spriteAction = nullptr;
    QAction* m_snipAction = nullptr;
    QAction* m_textAction = nullptr;
    QAction* m_ocrAction = nullptr;
    QAction* m_pinAction = nullptr;
    QAction* m_vocabAction = nullptr;
    QAction* m_syncAction = nullptr;
    DesktopSprite* m_sprite = nullptr;
    CaptureOverlay* m_overlay = nullptr;
    SettingsDialog* m_settingsDlg = nullptr;
    QTranslator* m_qtTranslator = nullptr;
    QPointer<TextTranslateDialog> m_textDlg;
    QPointer<OcrToolWindow> m_ocrDlg;
    QPointer<QWidget> m_historyWin;
    QPointer<QWidget> m_vocabWin;
    QPointer<QWidget> m_longSession; // LongCaptureSession（自毁）
    VocabPanel* m_vocabPanel = nullptr; // m_vocabWin 的子控件，随其销毁

    // 延时截图倒计时浮层
    QPointer<QWidget> m_countdown;
    QLabel* m_countdownLabel = nullptr; // m_countdown 的子控件，随其销毁
    QTimer* m_countdownTimer = nullptr;
    int m_countdownLeft = 0;
    bool m_countdownSilent = false;     // 倒计时结束后走静默还是框选
    QString m_countdownPending;         // 倒计时后框选的待执行动作（ocr/translate 等）
};
