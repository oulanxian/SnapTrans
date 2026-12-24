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
class QMenu;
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
    void refreshSettings();                    // 设置重载后刷新模型标识、引擎与目标语言
    // 生词本（总控持有）：注入后小窗文本区双击/右键可划词查词并收藏
    void setVocabStore(VocabStore* store);

    void recognizeClipboard();                 // OCR 剪贴板图片，结果直接显示在小窗 OCR 页
    void recognizeImage(const QImage& image, bool thenTranslate); // 截图 OCR / 截图翻译 → 小窗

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
    // 注意：轮盘只发本信号，不再叠加发上面的旧信号，避免总控双重触发；
    // 旧信号保留给其他入口（如后续菜单）使用。
    void actionRequested(const QString& action);

protected:
    void paintEvent(QPaintEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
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
