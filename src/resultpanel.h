#pragma once
#include <QImage>
#include <QPoint>
#include <QWidget>

#include "appsettings.h"
#include "ocr.h" // OcrLine：保存识别框供版式/表格导出

class QComboBox;
class QKeyEvent;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTimer;
class Translator;
class VocabStore;

// 截图后的「OCR 识别结果」面板：只负责文字提取，不含任何翻译控件
class OcrResultPanel : public QWidget
{
    Q_OBJECT
public:
    OcrResultPanel(const QImage& image, const QPoint& atGlobal, QWidget* parent = nullptr);
    // 生词本（总控持有）：注入后识别文本区双击/右键可划词查词并收藏
    void setVocabStore(VocabStore* store, const AppSettings* settings);

protected:
    void keyPressEvent(QKeyEvent* e) override;

private slots:
    void copyText();
    void exportText();

private:
    void startOcr();
    void setStatus(const QString& text, bool error = false);

    QImage m_image;
    QList<OcrLine> m_lines; // 最近一次 OCR 的识别框（版式/表格导出的数据源；
                            // 手动编辑文本不回写框，导出菜单中已注明）
    QPlainTextEdit* m_text = nullptr;
    QLabel* m_count = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_copyBtn = nullptr;
    QPushButton* m_exportBtn = nullptr; // 「导出…」菜单：TXT/Markdown/坐标/表格MD/CSV
    bool m_busy = false;
    bool m_userEdited = false; // 识别中用户已编辑，结果不覆盖
};

// 截图后的「截图翻译」面板：识别原文 + 目标语言 + 译文
class TranslateResultPanel : public QWidget
{
    Q_OBJECT
public:
    TranslateResultPanel(const QImage& image, const AppSettings* settings,
                         const QPoint& atGlobal, QWidget* parent = nullptr);
    void setVocabStore(VocabStore* store); // 原文/译文区划词查词

protected:
    void keyPressEvent(QKeyEvent* e) override;

private slots:
    void retranslate();
    void copyOriginal();
    void copyTranslated();

private:
    void startOcr();
    void cancelTranslate();
    void setBusy(bool busy);
    void setStatus(const QString& text, bool error = false);

    QImage m_image;
    QList<OcrLine> m_lines; // 最近一次 OCR 的识别框（导出原文版式/表格用）
    AppSettings m_settings;   // 配置快照
    Translator* m_translator = nullptr;
    QComboBox* m_target = nullptr;
    QPushButton* m_reBtn = nullptr;
    QPlainTextEdit* m_orig = nullptr;
    QPlainTextEdit* m_trans = nullptr;
    QPushButton* m_copyOrigBtn = nullptr;
    QPushButton* m_copyTransBtn = nullptr;
    QPushButton* m_exportBtn = nullptr; // 「导出原文…」菜单（同 OCR 面板五种格式）
    QLabel* m_srcCount = nullptr;
    QLabel* m_dstCount = nullptr;
    QLabel* m_status = nullptr;
    QString m_ocrLang;
    bool m_ocrBusy = false;
    bool m_transBusy = false;
    bool m_pendingRetranslate = false; // 翻译中切换目标语言，完成后自动重译
    bool m_settingText = false;        // 程序写入原文时抑制 textChanged
    QTimer* m_debounce = nullptr;      // 改原文防抖自动重译
    QString m_requestText;             // 在途翻译的原文
    QString m_requestTarget;           // 在途翻译的目标语言（状态行以请求时为准）
    QString m_requestFallback;
};
