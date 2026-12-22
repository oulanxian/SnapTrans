#pragma once
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTimer;
class Translator;
class AppSettings;

// 独立“文字翻译”窗口（只负责“文字 → 译文”，不包含 OCR / 图片功能）：
// 支持自动检测源语言、交换语言、自动翻译（防抖）、复制译文
class TextTranslateDialog : public QWidget
{
    Q_OBJECT
public:
    explicit TextTranslateDialog(const AppSettings* settings, QWidget* parent = nullptr);

    void prefillFromClipboard();   // 输入框为空时用剪贴板中的文字填充
    void setSourceText(const QString& text, bool translateNow = true);
    void focusInput();

private:
    void translateNow();
    void onTranslated(const QString& src, const QString& text);
    void onFailed(const QString& err);
    void swapLanguages();
    void copyResult();
    void pasteClipboard();
    void clearAll();
    void ensureTranslator();
    void clearOutput();
    void updateCount();
    void setBusy(bool busy);
    void setStatus(const QString& text, bool error = false);

    const AppSettings* m_settings = nullptr;
    Translator* m_translator = nullptr;
    QString m_translatorSig;       // 设置指纹：变化时重建 translator
    QString m_lastDetectedSrc;

    QComboBox* m_srcLang = nullptr;
    QComboBox* m_dstLang = nullptr;
    QPlainTextEdit* m_input = nullptr;
    QPlainTextEdit* m_output = nullptr;
    QPushButton* m_translateBtn = nullptr;
    QPushButton* m_copyBtn = nullptr;
    QCheckBox* m_auto = nullptr;
    QLabel* m_engineBadge = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_inputCount = nullptr;
    QLabel* m_outputCount = nullptr;
    QTimer* m_debounce = nullptr;
};
