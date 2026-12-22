#pragma once
#include <QImage>
#include <QPoint>
#include <QWidget>

#include "appsettings.h"

class QComboBox;
class QKeyEvent;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTimer;
class Translator;

// 截图后的「OCR 识别结果」面板：只负责文字提取，不含任何翻译控件
class OcrResultPanel : public QWidget
{
    Q_OBJECT
public:
    OcrResultPanel(const QImage& image, const QPoint& atGlobal, QWidget* parent = nullptr);

protected:
    void keyPressEvent(QKeyEvent* e) override;

private slots:
    void copyText();
    void exportText();

private:
    void startOcr();
    void setStatus(const QString& text, bool error = false);

    QImage m_image;
    QPlainTextEdit* m_text = nullptr;
    QLabel* m_count = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_copyBtn = nullptr;
    QPushButton* m_exportBtn = nullptr;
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
    AppSettings m_settings;   // 配置快照
    Translator* m_translator = nullptr;
    QComboBox* m_target = nullptr;
    QPushButton* m_reBtn = nullptr;
    QPlainTextEdit* m_orig = nullptr;
    QPlainTextEdit* m_trans = nullptr;
    QPushButton* m_copyOrigBtn = nullptr;
    QPushButton* m_copyTransBtn = nullptr;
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
