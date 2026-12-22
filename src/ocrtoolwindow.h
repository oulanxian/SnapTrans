#pragma once
#include <QImage>
#include <QWidget>

class QLabel;
class QMimeData;
class QPlainTextEdit;
class QPushButton;
class AppSettings;
class VocabStore;

// 独立 OCR 文字提取窗口（只负责“图片 → 文字”，不包含翻译功能）：
// 支持剪贴板图片（Ctrl+V / 热键）、打开图片文件、拖放图片；结果可编辑后复制或导出 TXT
class OcrToolWindow : public QWidget
{
    Q_OBJECT
public:
    explicit OcrToolWindow(QWidget* parent = nullptr);

    void recognizeClipboard();               // 从剪贴板取图并识别
    bool loadImageFile(const QString& path); // 打开图片文件
    bool loadImage(const QImage& image, const QString& sourceLabel);
    void refreshModelInfo();                 // 刷新标题区显示的 OCR 模型等级
    void setVocabStore(VocabStore* store, const AppSettings* settings); // 划词查词

protected:
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void startOcr(bool force = false); // force：新图片替换时允许 supersede 在途识别
    void updateBusyUi();
    void openFileDialog();
    void copyText();
    void exportText();
    void clearAll();
    void refreshPreview();
    void updateStats();
    void setStatus(const QString& text, bool error = false);
    static QImage imageFromMime(const QMimeData* md);

    QImage m_image;
    QImage m_previewImage;   // 降采样预览图（大图 resize 不再全图缩放）
    QSize m_previewSize;     // 上次预览缩放尺寸，避免重复缩放
    QString m_sourceLabel;
    QLabel* m_subtitle = nullptr;
    QLabel* m_badge = nullptr;
    QLabel* m_preview = nullptr;
    QLabel* m_sourceInfo = nullptr;
    QLabel* m_countLabel = nullptr;
    QPlainTextEdit* m_text = nullptr;
    QPushButton* m_copyBtn = nullptr;
    QPushButton* m_exportBtn = nullptr;
    QPushButton* m_reOcrBtn = nullptr;
    QPushButton* m_pasteBtn = nullptr;
    QPushButton* m_openBtn = nullptr;
    QPushButton* m_clearBtn = nullptr;
    bool m_busy = false;
    QLabel* m_status = nullptr;
    int m_requestId = 0;   // 只接受最新一次识别请求的结果
};
