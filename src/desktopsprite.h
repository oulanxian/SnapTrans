#pragma once
#include <QImage>
#include <QPair>
#include <QPixmap>
#include <QPoint>
#include <QStringList>
#include <QWidget>

class AppSettings;
class QComboBox;
class QEnterEvent;
class QFrame;
class QLabel;
class QListWidget;
class QMouseEvent;
class QMoveEvent;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTimer;
class Translator;
class VocabStore;

// 桌面精灵：常驻屏幕右下角的悬浮小助手（定版 Q 版精灵图，可在屏幕内拖动）。
// 左键单击精灵展开 / 收起小窗；小窗内可直接 OCR 剪贴板图片、输入或粘贴文字翻译；
// 截图工具栏的 OCR 与截图翻译结果也会直接送到精灵小窗里显示。
// 拖到屏幕边缘松手自动贴边半隐藏，悬停探出；右键或左键长按打开快捷动作轮盘
// （截图 / OCR / 翻译 / 历史 / 设置，经 actionRequested 发出，见信号注释）。
// 闲置时有呼吸缩放、眨眼缩放与偶尔探头小动作（复用可见时才运行的动画定时器）。
class DesktopSprite : public QWidget
{
    Q_OBJECT
public:
    explicit DesktopSprite(const AppSettings* settings, QWidget* parent = nullptr);
    ~DesktopSprite() override;

    void showSprite();                         // 显示精灵并保证在屏幕可用区域内
    void openPanel();
    void collapsePanel();
    bool isPanelOpen() const;

    // ---- 聊天气泡结果窗（截图选区 OCR / 翻译直达气泡，不必打开完整面板）----
    // 截图流程接口：kind 取 Ocr / Translate / Info / Error，或字符串
    // "ocr" / "translate" / "info" / "error"（未知值按 Info）。
    // title 为空时按 kind 给默认标题；text 可选中复制、长文本滚动/展开；
    // 气泡跟随精灵、贴边自动翻转不超屏。原结果面板入口保留不变，
    // 气泡内「完整面板」即打开小窗并定位到对应页。
    enum class BubbleKind { Ocr, Translate, Info, Error };
    void showBubbleResult(const QString& title, const QString& text,
                          BubbleKind kind = BubbleKind::Info);
    void showBubbleResult(const QString& title, const QString& text,
                          const QString& kind);
    void hideBubble();
    bool isBubbleVisible() const;
    void refreshSettings();                    // 设置重载后刷新模型标识、引擎与目标语言
    // 生词本（总控持有）：注入后小窗文本区双击/右键可划词查词并收藏
    void setVocabStore(VocabStore* store);

    void recognizeClipboard();                 // OCR 剪贴板图片，结果直接显示在小窗 OCR 页
    void recognizeImage(const QImage& image, bool thenTranslate); // 截图 OCR / 截图翻译 → 小窗

    // 截图选区 → 聊天气泡（不展开小窗）：thenTranslate=false 只 OCR 出气泡；
    // true 为 OCR 后翻译，气泡出原文 + 译文。返回 true = 已接单（气泡先出
    // 「识别中…」再出结果）；false = 不可用（图片为空 / 精灵未显示 / 正在
    // 识别 / 翻译引擎未配置），且保证没有启动任何识别，调用方可回退面板。
    Q_INVOKABLE bool recognizeImageInBubble(const QImage& image, bool thenTranslate);

signals:
    void screenshotRequested();
    void ocrClipboardRequested();
    void textWindowRequested();
    void settingsRequested();
    void hideRequested();
    void quitRequested();
    // 快捷动作轮盘选中项（右键 / 长按打开）。action 取值：
    //   "capture"   截图
    //   "ocr"       OCR（剪贴板图片）
    //   "translate" 翻译（文字翻译窗口）
    //   "history"   历史（由总控/集成方接历史窗口；精灵自身不打开）
    //   "settings"  设置
    //   "ocr-shot" / "translate-shot"  小窗截图识别/截图翻译：框选松手直接执行
    // 注意：轮盘只发本信号，不再叠加发上面的旧信号，避免总控双重触发；
    // 旧信号保留给其他入口（如后续菜单）使用。
    void actionRequested(const QString& action);
    // 气泡内「完整面板」：携带本次截图与模式，请总控打开完整结果面板；
    // 无连接时精灵自行打开小窗对应页（结果已同步填入小窗）。
    void bubblePanelRequested(const QImage& image, bool thenTranslate);

protected:
    void paintEvent(QPaintEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void moveEvent(QMoveEvent* e) override; // 气泡跟随精灵位置
    void contextMenuEvent(QContextMenuEvent* e) override;
    void enterEvent(QEnterEvent* e) override;
    void leaveEvent(QEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;

private:
    enum class Mode { Ocr, Translate };
    enum class DockEdge { None, Left, Right, Top, Bottom };

    void buildPanel();
    void buildBubble();
    void positionBubble();
    void updateBubble(const QString& title, const QString& text, BubbleKind kind);
    void setBubbleBusy(bool busy);
    void recognizeImageInternal(const QImage& image, bool thenTranslate, bool inBubble);
    void hidePanelNow();
    QWidget* buildOcrPage();
    QWidget* buildTranslatePage();
    void placeDefault();
    void ensureOnScreen();
    void positionPanel();
    // 贴边吸附：拖拽松手时若靠近可用区域边缘则吸附并半隐藏；悬停探出、离开缩回。
    void tryDockToEdge();
    QPoint dockedPosition(bool hidden) const; // 当前吸附边下探出/半隐藏的目标位置
    void slideTo(const QPoint& target);      // 平滑滑动到目标位置（16ms 步进）
    void openActionWheel();                  // 右键 / 长按快捷动作轮盘
    int historyLimit() const;                // 设置里的历史上限（钳制 5~500）
    void setPanelOpen(bool open);
    void showMode(Mode mode);
    void updateHeaderStatus();
    void showFeedback(bool ok, const QString& text);

    void startTranslate();
    void cancelTranslate();                    // 取消在途 + 排队（防抖/待重译）的翻译
    void pasteClipboard();
    void copyOcrText();
    void exportOcrText();
    void copyOriginal();
    void copyTranslated();
    void clearOcr();
    void clearTranslate();
    void updateOcrStats();
    void updateTranslateCounts();
    void updateBusyUi();
    void setStatus(const QString& text, bool error = false);
    void recreateTranslator();
    void refreshHistoryLists();

    const AppSettings* m_settings = nullptr;
    VocabStore* m_vocabStore = nullptr;
    QPixmap m_sprite;                          // 定版精灵图（内嵌资源）

    // 小窗
    QFrame* m_panel = nullptr;
    QStackedWidget* m_stack = nullptr;
    QWidget* m_segTrack = nullptr;             // 自绘分段轨道（滑块动画）
    QPushButton* m_ocrTabBtn = nullptr;
    QPushButton* m_transTabBtn = nullptr;
    QLabel* m_headerStatus = nullptr;          // 顶部状态行：引擎 · 模型 · 目标语言

    // OCR 页
    QLabel* m_modelBadge = nullptr;
    QPushButton* m_ocrPasteBtn = nullptr;
    QPushButton* m_ocrShotBtn = nullptr;
    QPlainTextEdit* m_ocrText = nullptr;
    QLabel* m_ocrCount = nullptr;
    QPushButton* m_ocrCopyBtn = nullptr;
    QPushButton* m_ocrExportBtn = nullptr;
    QListWidget* m_ocrHistory = nullptr;

    // 翻译页
    QComboBox* m_target = nullptr;
    QPushButton* m_transShotBtn = nullptr;
    QPlainTextEdit* m_src = nullptr;
    QPlainTextEdit* m_dst = nullptr;
    QLabel* m_srcCount = nullptr;
    QLabel* m_dstCount = nullptr;
    QPushButton* m_translateBtn = nullptr;
    QPushButton* m_pasteBtn = nullptr;
    QPushButton* m_copySrcBtn = nullptr;
    QPushButton* m_copyDstBtn = nullptr;
    QListWidget* m_transHistory = nullptr;

    // 共用
    QLabel* m_status = nullptr;
    QLabel* m_statusDot = nullptr;             // 状态条左侧色点（错误变红）

    // 聊天气泡结果窗（懒构建，见 showBubbleResult）
    QWidget* m_bubble = nullptr;
    QWidget* m_bubbleCard = nullptr;
    bool m_bubbleAnimating = false;
    QLabel* m_bubbleTitle = nullptr;
    QLabel* m_bubbleBadge = nullptr;
    QLabel* m_bubbleHint = nullptr;
    QPlainTextEdit* m_bubbleText = nullptr;
    QPushButton* m_bubbleExpandBtn = nullptr;
    BubbleKind m_bubbleKind = BubbleKind::Info;
    bool m_bubbleOpen = false;
    bool m_bubbleExpanded = false;
    QImage m_bubbleImage;                      // 本次气泡截图（完整面板入口用）
    bool m_bubbleThenTranslate = false;
    bool m_bubbleAwaitingOcr = false;
    bool m_bubbleAwaitingTranslate = false;
    QString m_bubbleOriginal;                  // 翻译气泡的原文（拼原文+译文）
    QPushButton* m_bubbleCopyBtn = nullptr;
    QPushButton* m_bubbleCollectBtn = nullptr;
    Translator* m_translator = nullptr;
    QTimer* m_debounce = nullptr;              // 改原文后防抖自动重译

    // 历史（仅内存，最新在前）
    QStringList m_ocrHistoryData;
    QList<QPair<QString, QString>> m_transHistoryData; // {原文, 译文}

    // 状态
    bool m_panelOpen = false;
    bool m_ocrBusy = false;
    bool m_transBusy = false;
    bool m_pendingRetranslate = false;         // 翻译中切换目标语言，完成后自动重译
    int m_ocrSeq = 0;
    int m_transSeq = 0;                        // 本地翻译序号：丢弃已取消/过期的回调
    QString m_ocrLang;          // 最近一次 OCR 检测到的语言；用户手动改动原文后清空
    bool m_settingText = false; // 程序写入原文时抑制 textChanged
    QString m_requestText;      // 在途翻译的原文（输入变化时丢弃旧结果）
    QString m_requestTarget;    // 在途翻译的目标语言（状态行以请求时为准）
    QString m_requestEngine;    // 在途翻译的引擎标识（状态行以请求时为准）
    QString m_requestFallback;  // 在途翻译的备用目标语言

    // 拖拽 / 动画 / 状态提示
    bool m_pressed = false;
    bool m_dragging = false;
    bool m_hover = false;
    bool m_suppressClick = false; // 长按已开轮盘 / 半隐藏时首击只探出，不切换小窗
    QPoint m_pressGlobal;
    QPoint m_dragOffset;
    QPoint m_panelOffset;
    QTimer* m_animTimer = nullptr;
    QTimer* m_feedbackTimer = nullptr;
    QTimer* m_longPressTimer = nullptr; // 左键长按 550ms 打开轮盘
    QTimer* m_slideTimer = nullptr;     // 贴边探出/缩回滑动
    QTimer* m_dockHideTimer = nullptr;  // 离开后延迟缩回（防边缘抖动）
    QPoint m_slideTarget;
    DockEdge m_dockEdge = DockEdge::None;
    bool m_dockHidden = false;          // 已贴边且处于半隐藏位置
    QWidget* m_wheel = nullptr;         // 动作轮盘（.cpp 内实现类，无 Q_OBJECT）
    int m_frames = 0;
    int m_feedbackKind = 0;     // 0 无 / 1 完成 / 2 出错
    QString m_feedbackText;
};
