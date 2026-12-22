#pragma once
#include <QImage>
#include <QPoint>
#include <QWidget>

class AppSettings;
class QComboBox;
class QEnterEvent;
class QFrame;
class QLabel;
class QMenu;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTimer;
class Translator;

// 桌面精灵：常驻屏幕右下角的悬浮小助手（原创蓝白小精灵形象，可在屏幕内拖动）。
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

    void startTranslate();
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

    const AppSettings* m_settings = nullptr;

    // 小窗
    QFrame* m_panel = nullptr;
    QStackedWidget* m_stack = nullptr;
    QPushButton* m_ocrTabBtn = nullptr;
    QPushButton* m_transTabBtn = nullptr;

    // OCR 页
    QLabel* m_modelBadge = nullptr;
    QPushButton* m_ocrShotBtn = nullptr;
    QPlainTextEdit* m_ocrText = nullptr;
    QLabel* m_ocrCount = nullptr;
    QPushButton* m_ocrCopyBtn = nullptr;
    QPushButton* m_ocrExportBtn = nullptr;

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

    // 共用
    QLabel* m_status = nullptr;
    Translator* m_translator = nullptr;

    // 状态
    bool m_panelOpen = false;
    bool m_ocrBusy = false;
    bool m_transBusy = false;
    int m_ocrSeq = 0;
    QString m_ocrLang;          // 最近一次 OCR 检测到的语言；用户手动改动原文后清空
    bool m_settingText = false; // 程序写入原文时抑制 textChanged

    // 拖拽 / 动画
    bool m_pressed = false;
    bool m_dragging = false;
    bool m_hover = false;
    QPoint m_pressGlobal;
    QPoint m_dragOffset;
    QPoint m_panelOffset;
    QTimer* m_animTimer = nullptr;
    int m_frames = 0;
};
