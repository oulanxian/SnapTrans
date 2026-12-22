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

// 桌面精灵：常驻屏幕右下角的悬浮小助手（定版 Q 版精灵图，可在屏幕内拖动）。
// 左键单击精灵展开 / 收起小窗；小窗内可直接 OCR 剪贴板图片、输入或粘贴文字翻译；
// 截图工具栏的 OCR 与截图翻译结果也会直接送到精灵小窗里显示。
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

    void recognizeClipboard();                 // OCR 剪贴板图片，结果直接显示在小窗 OCR 页
    void recognizeImage(const QImage& image, bool thenTranslate); // 截图 OCR / 截图翻译 → 小窗

signals:
    void screenshotRequested();
    void ocrClipboardRequested();
    void textWindowRequested();
    void settingsRequested();
    void hideRequested();
    void quitRequested();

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

    void buildPanel();
    QWidget* buildOcrPage();
    QWidget* buildTranslatePage();
    void placeDefault();
    void ensureOnScreen();
    void positionPanel();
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
    QPixmap m_sprite;                          // 定版精灵图（内嵌资源）

    // 小窗
    QFrame* m_panel = nullptr;
    QStackedWidget* m_stack = nullptr;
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
    QPoint m_pressGlobal;
    QPoint m_dragOffset;
    QPoint m_panelOffset;
    QTimer* m_animTimer = nullptr;
    QTimer* m_feedbackTimer = nullptr;
    int m_frames = 0;
    int m_feedbackKind = 0;     // 0 无 / 1 完成 / 2 出错
    QString m_feedbackText;
};
