#pragma once
#include <QList>
#include <QPair>
#include <QString>
#include <QWidget>

#include "appsettings.h"
#include "glossary.h" // Glossary：术语表（applyAfter 修正译文）

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QTimer;
class Translator;
class VocabStore;

// 独立“文字翻译”窗口（只负责“文字 → 译文”，不包含 OCR / 图片功能）：
// 支持自动检测源语言、交换语言、自动翻译（防抖）、复制译文；
// 另有对照双栏模式（原文/译文逐段对齐、单滚动条同步滚动）与术语表入口
// （译文后按术语表强制替换残留源术语，见 glossary.h）。
class TextTranslateDialog : public QWidget
{
    Q_OBJECT
public:
    explicit TextTranslateDialog(const AppSettings* settings, QWidget* parent = nullptr);

    // 生词本（总控持有）：注入后原文/译文区双击/右键可划词查词并收藏
    void setVocabStore(VocabStore* store);
    void reloadGlossary();         // 云同步/外部编辑后重读术语表并刷新按钮
    void prefillFromClipboard();   // 输入框为空时用剪贴板中的文字填充
    void setSourceText(const QString& text, bool translateNow = true);
    void focusInput();

    // 对照分段（纯函数，可单测）：先按空行分段，段数不一致时改按单行
    // 切分取更接近的一组，再按顺序逐段配对；多余段落与空串配对单独成行。
    static QList<QPair<QString, QString>> alignParagraphs(const QString& src,
                                                          const QString& dst);

private:
    void translateNow();
    void onTranslated(const QString& src, const QString& text);
    void onFailed(const QString& err);
    void swapLanguages();
    void copyResult();
    void pasteClipboard();
    void clearAll();
    void ensureTranslator();
    void cancelTranslate();
    QString truncateWithNotice(const QString& text); // 超长截取并在状态行提示
    void clearOutput();
    void updateCount();
    void setCompareMode(bool on);   // 对照双栏开关（编辑区 <-> 逐段对照表）
    void refreshCompare();          // 按当前原文/译文重建对照表
    void copyCompare();             // 复制对照文本（原文段/译文段交替）
    void openGlossary();            // 打开术语表编辑器（懒创建、复用同一窗口）
    void updateGlossaryButton();    // 术语表按钮文案带词条数
    void setBusy(bool busy);
    void setStatus(const QString& text, bool error = false);

    AppSettings m_fallbackSettings;        // settings 为空时的默认配置兜底
    const AppSettings* m_settings = nullptr;
    Translator* m_translator = nullptr;
    QString m_translatorSig;       // 设置指纹：变化时重建 translator
    QString m_lastDetectedSrc;

    Glossary m_glossary;                  // 术语表（构造时从 AppData 加载）
    VocabStore* m_vocabStore = nullptr;
    GlossaryEditor* m_glossaryEditor = nullptr;
    int m_glossaryHits = 0;               // 在途请求命中的术语数（状态行用）

    QComboBox* m_srcLang = nullptr;
    QComboBox* m_dstLang = nullptr;
    QStackedWidget* m_stack = nullptr;    // 页0 编辑双栏 / 页1 对照双栏
    QTableWidget* m_compare = nullptr;    // 对照表：每行一段原文/译文
    QPlainTextEdit* m_input = nullptr;
    QPlainTextEdit* m_output = nullptr;
    QPushButton* m_translateBtn = nullptr;
    QPushButton* m_copyBtn = nullptr;
    QPushButton* m_copyCompareBtn = nullptr;
    QPushButton* m_compareBtn = nullptr;  // 对照模式开关（checkable）
    QPushButton* m_glossaryBtn = nullptr;
    QCheckBox* m_auto = nullptr;
    QLabel* m_engineBadge = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_inputCount = nullptr;
    QLabel* m_outputCount = nullptr;
    QTimer* m_debounce = nullptr;
    bool m_busy = false;
    bool m_pendingRetranslate = false; // 翻译中切换语言（自动翻译开），完成后重译
    bool m_settingText = false;        // 程序写入输入时抑制 textChanged
    QString m_requestText;             // 在途翻译的原文
    QString m_requestDst;              // 在途翻译的目标语言（状态行以请求时为准）
    QString m_requestEngine;           // 在途翻译的引擎标识
};
