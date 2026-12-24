#include "texttranslatedialog.h"

#include "appsettings.h"
#include "translator.h"
#include "vocabui.h"
#include "uistyle.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFont>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QRegularExpression>
#include <QScreen>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace {
constexpr int kMaxChars = 5000; // 单次翻译上限，避免超出各引擎长度限制
}

TextTranslateDialog::TextTranslateDialog(const AppSettings* settings, QWidget* parent)
    : QWidget(parent)
    , m_settings(settings ? settings : &m_fallbackSettings) // settings 判空兜底
{
    setProperty("appWindow", true);
    setWindowTitle(QStringLiteral("SnapTrans · 文字翻译"));
    resize(1120, 740); // 原文/译文框加大：窗口同步放大
    setMinimumSize(820, 560);
    if (QScreen* sc = QGuiApplication::primaryScreen()) { // 小屏钳制
        const QRect avail = sc->availableGeometry();
        setMinimumSize(qMin(820, avail.width()), qMin(560, avail.height()));
        resize(qMin(1120, avail.width()), qMin(740, avail.height()));
    }

    // ---------------- 无边框圆角外壳：标题栏承载标题/说明/引擎徽标 ----------------
    auto* shell = new UiStyle::WindowShell(
        this, QStringLiteral("文字翻译"),
        QStringLiteral("输入、粘贴或编辑文字后自动翻译 · 译文可一键复制"));
    m_engineBadge = UiStyle::badge(QString(), shell);
    m_engineBadge->setToolTip(QStringLiteral("在托盘菜单「设置 → 翻译」中可切换翻译引擎与本地模型"));
    shell->addHeaderWidget(m_engineBadge);

    auto* content = new QWidget(shell);
    content->setObjectName(QStringLiteral("windowContent"));
    shell->body()->addWidget(content);
    auto* root = new QVBoxLayout(content);
    root->setContentsMargins(16, 8, 16, 16);
    root->setSpacing(12);

    // ---------------- 语言栏 ----------------
    auto* langCard = UiStyle::card(content);
    auto* langRow = new QHBoxLayout(langCard);
    langRow->setContentsMargins(16, 8, 16, 8);
    langRow->setSpacing(8);

    langRow->addWidget(UiStyle::section(QStringLiteral("源语言"), langCard));
    m_srcLang = new QComboBox(langCard);
    m_srcLang->addItem(QStringLiteral("自动检测"), QStringLiteral("auto"));
    for (const auto& [name, code] : Translator::languages())
        m_srcLang->addItem(name, code);
    m_srcLang->setMinimumWidth(140);
    langRow->addWidget(m_srcLang);

    auto* swapBtn = UiStyle::iconButton(QStringLiteral("sync"), QStringLiteral("交换"), QStringLiteral("交换源语言与目标语言"), langCard);
    swapBtn->setToolTip(QStringLiteral("交换源语言与目标语言，并把译文放回原文框"));
    langRow->addWidget(swapBtn);

    langRow->addWidget(UiStyle::section(QStringLiteral("目标语言"), langCard));
    m_dstLang = new QComboBox(langCard);
    for (const auto& [name, code] : Translator::languages())
        m_dstLang->addItem(name, code);
    if (int i = m_dstLang->findData(m_settings->targetLang); i >= 0)
        m_dstLang->setCurrentIndex(i);
    m_dstLang->setMinimumWidth(140);
    langRow->addWidget(m_dstLang);

    langRow->addStretch(1);
    m_auto = new QCheckBox(QStringLiteral("自动翻译"), langCard);
    m_auto->setChecked(true);
    m_auto->setToolTip(QStringLiteral("输入停顿约 0.7 秒或粘贴后自动翻译；关闭后需点击「翻译」或按 Ctrl+Enter"));
    langRow->addWidget(m_auto);
    m_compareBtn = new QPushButton(QStringLiteral("对照双栏"), langCard);
    m_compareBtn->setCheckable(true);
    m_compareBtn->setToolTip(QStringLiteral(
        "切换到对照模式：原文与译文逐段对齐显示、同步滚动；"
        "对照表为只读，再点一次回到编辑模式"));
    langRow->addWidget(m_compareBtn);
    m_glossaryBtn = new QPushButton(QStringLiteral("术语表"), langCard);
    m_glossaryBtn->setToolTip(QStringLiteral(
        "维护源术语 → 目标译法；译文中残留的源术语会被强制替换"));
    langRow->addWidget(m_glossaryBtn);
    root->addWidget(langCard);

    // ---------------- 原文 / 译文 ----------------
    auto* split = new QSplitter(Qt::Horizontal, content);
    split->setChildrenCollapsible(false);
    split->setHandleWidth(12);

    auto* left = UiStyle::card(split);
    auto* leftLay = new QVBoxLayout(left);
    leftLay->setContentsMargins(16, 12, 16, 16);
    leftLay->setSpacing(8);
    auto* leftHead = new QHBoxLayout;
    leftHead->setSpacing(8);
    leftHead->addWidget(UiStyle::section(QStringLiteral("原文"), left));
    leftHead->addStretch(1);
    m_inputCount = UiStyle::muted(QStringLiteral("0 字"), left);
    leftHead->addWidget(m_inputCount);
    leftLay->addLayout(leftHead);
    m_input = new QPlainTextEdit(left);
    m_input->setPlaceholderText(QStringLiteral("在这里输入或粘贴要翻译的文字…\nCtrl+Enter 立即翻译"));
    m_input->setTabChangesFocus(true);
    leftLay->addWidget(m_input, 1);

    auto* right = UiStyle::card(split);
    auto* rightLay = new QVBoxLayout(right);
    rightLay->setContentsMargins(16, 12, 16, 16);
    rightLay->setSpacing(8);
    auto* rightHead = new QHBoxLayout;
    rightHead->setSpacing(8);
    rightHead->addWidget(UiStyle::section(QStringLiteral("译文"), right));
    rightHead->addStretch(1);
    m_outputCount = UiStyle::muted(QStringLiteral("0 字"), right);
    rightHead->addWidget(m_outputCount);
    rightLay->addLayout(rightHead);
    m_output = new QPlainTextEdit(right);
    m_output->setReadOnly(true);
    m_output->setPlaceholderText(QStringLiteral("翻译完成后，译文会显示在这里…"));
    rightLay->addWidget(m_output, 1);

    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);
    split->setSizes({520, 520}); // 双栏输入/输出加宽

    // 对照双栏页：每行一段原文/译文，行高按较长一段自适应，
    // 单滚动条天然同步（不会出现两栏滚动错位）
    auto* compareCard = UiStyle::card(content);
    auto* compareLay = new QVBoxLayout(compareCard);
    compareLay->setContentsMargins(16, 12, 16, 16);
    compareLay->setSpacing(8);
    auto* compareHead = new QHBoxLayout;
    compareHead->setSpacing(8);
    compareHead->addWidget(UiStyle::section(QStringLiteral("对照（逐段对齐 · 只读）"),
                                            compareCard));
    compareHead->addStretch(1);
    compareHead->addWidget(UiStyle::muted(
        QStringLiteral("再点「对照双栏」回到编辑模式"), compareCard));
    compareLay->addLayout(compareHead);
    m_compare = new QTableWidget(0, 2, compareCard);
    m_compare->setHorizontalHeaderLabels({QStringLiteral("原文"),
                                          QStringLiteral("译文")});
    m_compare->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_compare->verticalHeader()->setVisible(false);
    m_compare->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_compare->setSelectionMode(QAbstractItemView::NoSelection);
    m_compare->setWordWrap(true);
    m_compare->setShowGrid(false);
    m_compare->setAlternatingRowColors(true);
    m_compare->setStyleSheet(QStringLiteral(
        "QTableWidget{background:#FFFFFF;alternate-background-color:#F6F7F9;"
        "border:1px solid #E5E8EE;border-radius:8px;color:#1F2430;outline:0;}"
        "QTableWidget::item{padding:8px;border:none;}"
        "QTableWidget::item:selected{background:#E8F1FE;color:#1F2430;}"
        "QHeaderView::section{background:#F6F7F9;color:#68707D;border:none;"
        "border-bottom:1px solid #E5E8EE;padding:8px;font-weight:600;}"));
    compareLay->addWidget(m_compare, 1);

    m_stack = new QStackedWidget(content);
    m_stack->addWidget(split);       // 页 0：编辑双栏（原有）
    m_stack->addWidget(compareCard); // 页 1：对照双栏
    root->addWidget(m_stack, 1);

    // 编辑区字号稍大一点，阅读更轻松
    QFont editFont = m_input->font();
    editFont.setPointSizeF(editFont.pointSizeF() + 1.0);
    m_input->setFont(editFont);
    m_output->setFont(editFont);

    // ---------------- 按钮行 ----------------
    auto* btnRow = new QHBoxLayout;
    btnRow->setSpacing(8);
    m_translateBtn = UiStyle::primaryButton(QStringLiteral("翻译  Ctrl+Enter"), content);
    m_translateBtn->setIcon(UiStyle::lineIcon(QStringLiteral("translate"),
                                              Qt::white, 20));
    m_translateBtn->setIconSize(QSize(16, 16));
    m_copyBtn = new QPushButton(QStringLiteral("复制译文"), content);
    m_copyBtn->setIcon(UiStyle::lineIcon(QStringLiteral("copy"),
                                         QColor(0x3D, 0x44, 0x52), 20));
    m_copyBtn->setIconSize(QSize(16, 16));
    m_copyBtn->setToolTip(QStringLiteral("把译文复制到剪贴板"));
    m_copyBtn->setEnabled(false);
    m_copyCompareBtn = new QPushButton(QStringLiteral("复制对照"), content);
    m_copyCompareBtn->setToolTip(QStringLiteral("把原文与译文逐段交替复制到剪贴板"));
    m_copyCompareBtn->setEnabled(false);
    auto* pasteBtn = new QPushButton(QStringLiteral("粘贴"), content);
    pasteBtn->setToolTip(QStringLiteral("把剪贴板中的文字填入原文"));
    auto* clearBtn = UiStyle::ghostButton(QStringLiteral("清空"), content);
    clearBtn->setToolTip(QStringLiteral("清空原文与译文"));

    for (QPushButton* b : {m_translateBtn, m_copyBtn, m_copyCompareBtn,
                           pasteBtn, clearBtn})
        b->setMinimumHeight(40);
    btnRow->addWidget(m_translateBtn);
    btnRow->addWidget(m_copyBtn);
    btnRow->addWidget(m_copyCompareBtn);
    btnRow->addWidget(pasteBtn);
    btnRow->addWidget(clearBtn);
    btnRow->addStretch(1);
    root->addLayout(btnRow);

    // ---------------- 状态行 ----------------
    m_status = new QLabel(content);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_status);

    // ---------------- 信号 ----------------
    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(700);

    connect(m_debounce, &QTimer::timeout, this, [this] {
        if (!m_input->toPlainText().trimmed().isEmpty())
            translateNow();
    });
    connect(m_input, &QPlainTextEdit::textChanged, this, [this] {
        updateCount();
        if (m_stack && m_stack->currentIndex() == 1)
            refreshCompare(); // 对照模式下原文变化同步刷新左栏
        if (m_settingText)
            return;
        if (m_busy && m_input->toPlainText().trimmed() != m_requestText) {
            // 输入已变化（自动翻译关时同样）：取消在途旧请求并清旧译文，
            // 避免旧结果按新输入呈现
            cancelTranslate();
            clearOutput();
            if (!m_auto->isChecked()
                && !m_input->toPlainText().trimmed().isEmpty())
                setStatus(QStringLiteral("原文已修改，旧译文已清除，点击「翻译」或按 Ctrl+Enter 重新翻译"));
        }
        if (m_input->toPlainText().trimmed().isEmpty()) {
            cancelTranslate();
            clearOutput();
            return;
        }
        if (m_auto->isChecked())
            m_debounce->start();
    });
    connect(m_auto, &QCheckBox::toggled, this, [this](bool on) {
        if (!on) {
            m_debounce->stop();
            return;
        }
        if (!m_input->toPlainText().trimmed().isEmpty())
            translateNow();
    });
    const auto onLangChanged = [this] {
        if (!m_auto->isChecked() || m_input->toPlainText().trimmed().isEmpty())
            return;
        if (m_busy) {
            m_pendingRetranslate = true; // 不吞切换：完成后按新语言重译
            setStatus(QStringLiteral("语言已切换，当前翻译完成后自动重译"));
            return;
        }
        translateNow();
    };
    connect(m_srcLang, &QComboBox::currentIndexChanged, this, onLangChanged);
    connect(m_dstLang, &QComboBox::currentIndexChanged, this, onLangChanged);
    connect(m_translateBtn, &QPushButton::clicked, this, &TextTranslateDialog::translateNow);
    connect(m_copyBtn, &QPushButton::clicked, this, &TextTranslateDialog::copyResult);
    connect(m_copyCompareBtn, &QPushButton::clicked, this, &TextTranslateDialog::copyCompare);
    connect(m_compareBtn, &QPushButton::toggled, this, &TextTranslateDialog::setCompareMode);
    connect(m_glossaryBtn, &QPushButton::clicked, this, &TextTranslateDialog::openGlossary);
    connect(swapBtn, &QPushButton::clicked, this, &TextTranslateDialog::swapLanguages);
    connect(pasteBtn, &QPushButton::clicked, this, &TextTranslateDialog::pasteClipboard);
    connect(clearBtn, &QPushButton::clicked, this, &TextTranslateDialog::clearAll);

    auto* scRet = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
    scRet->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scRet, &QShortcut::activated, this, &TextTranslateDialog::translateNow);
    auto* scEnter = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Enter), this);
    scEnter->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scEnter, &QShortcut::activated, this, &TextTranslateDialog::translateNow);

    QString glossaryErr;
    m_glossary.load(QString(), &glossaryErr); // 损坏不阻断翻译，状态行说明
    updateGlossaryButton();
    ensureTranslator();
    clearOutput();
    updateCount();
    if (!glossaryErr.isEmpty())
        setStatus(glossaryErr, true);
    else
        setStatus(QStringLiteral("就绪 · 引擎：%1 · 输入或粘贴文字后自动翻译")
                      .arg(Translator::displayName(m_settings->translator)));
}

QString TextTranslateDialog::truncateWithNotice(const QString& text)
{
    if (text.size() <= kMaxChars)
        return text;
    setStatus(QStringLiteral("文本过长（%1 字），已截取前 %2 字翻译，其余部分未处理")
                  .arg(text.size()).arg(kMaxChars), true);
    return text.left(kMaxChars);
}

void TextTranslateDialog::prefillFromClipboard()
{
    if (!m_input->toPlainText().trimmed().isEmpty())
        return;
    const QString t = QGuiApplication::clipboard()->text();
    if (t.trimmed().isEmpty())
        return;
    const QString clipped = truncateWithNotice(t);
    m_settingText = true;
    m_input->setPlainText(clipped);
    m_settingText = false;
    updateCount();
    if (m_auto->isChecked())
        m_debounce->start();
}

void TextTranslateDialog::setSourceText(const QString& text, bool translateNow)
{
    cancelTranslate(); // 新原文先取消在途/排队翻译
    const QString clipped = truncateWithNotice(text);
    {
        const QSignalBlocker blocker(m_input);
        m_input->setPlainText(clipped);
    }
    updateCount();
    clearOutput();

    if (!text.trimmed().isEmpty()) {
        if (translateNow)
            this->translateNow();
        else if (m_auto->isChecked())
            m_debounce->start();
    }
    focusInput();
}

void TextTranslateDialog::focusInput()
{
    if (isMinimized())
        showNormal();
    raise();
    activateWindow();
    m_input->setFocus(Qt::OtherFocusReason);
}

void TextTranslateDialog::ensureTranslator()
{
    const QChar sep(0x1f);
    const QString sig = m_settings->translator + sep + m_settings->aiProtocol + sep
                        + m_settings->aiBaseUrl + sep + m_settings->aiApiKey + sep
                        + m_settings->aiModel + sep
                        + m_settings->localModelPath + sep
                        + QString::number(m_settings->localThreads) + sep
                        + m_settings->proxyMode + sep + m_settings->proxyHost + sep
                        + QString::number(m_settings->proxyPort);
    if (m_translator && sig == m_translatorSig)
        return;
    if (m_translator) {
        m_translator->cancel();
        m_translator->disconnect(this);
        m_translator->deleteLater();
        m_translator = nullptr;
        setBusy(false); // 设置重载不卡「翻译中」
        m_pendingRetranslate = false;
    }
    m_translator = new Translator(m_settings->translator, m_settings->aiProtocol,
                                  m_settings->aiBaseUrl, m_settings->aiApiKey,
                                  m_settings->aiModel, m_settings->localModelPath,
                                  m_settings->localThreads, this);
    m_translator->setProxy(m_settings->proxyMode, m_settings->proxyHost, m_settings->proxyPort);
    m_translatorSig = sig;
    m_engineBadge->setText(QStringLiteral("引擎 · %1")
                               .arg(Translator::displayName(m_settings->translator)));
    connect(m_translator, &Translator::translated, this, &TextTranslateDialog::onTranslated);
    connect(m_translator, &Translator::failed, this, &TextTranslateDialog::onFailed);
}

void TextTranslateDialog::clearOutput()
{
    m_output->clear();
    m_outputCount->setText(QStringLiteral("0 字"));
    m_copyBtn->setEnabled(false);
    if (m_copyCompareBtn)
        m_copyCompareBtn->setEnabled(false);
    m_lastDetectedSrc.clear();
    refreshCompare(); // 对照表右栏同步清空（构造期 m_compare 未建时内部判空）
}

void TextTranslateDialog::setBusy(bool busy)
{
    m_busy = busy;
    m_translateBtn->setEnabled(!busy);
    m_translateBtn->setText(busy ? QStringLiteral("翻译中…")
                                 : QStringLiteral("翻译  Ctrl+Enter"));
}

void TextTranslateDialog::cancelTranslate()
{
    if (m_debounce)
        m_debounce->stop();
    m_pendingRetranslate = false;
    if (m_translator)
        m_translator->cancel();
    setBusy(false);
}

void TextTranslateDialog::setVocabStore(VocabStore* store)
{
    m_vocabStore = store;
    installDictionaryLookup(m_input, m_settings, m_vocabStore);
    installDictionaryLookup(m_output, m_settings, m_vocabStore);
}

void TextTranslateDialog::reloadGlossary()
{
    QString err;
    if (!m_glossary.load(QString(), &err))
        setStatus(err, true);
    updateGlossaryButton();
    if (m_glossaryEditor)
        m_glossaryEditor->reload();
}

void TextTranslateDialog::translateNow()
{
    m_debounce->stop();
    const QString text = m_input->toPlainText().trimmed();
    if (text.isEmpty()) {
        cancelTranslate();
        clearOutput(); // 清空原文时旧译文一并清掉
        setStatus(QStringLiteral("请输入或粘贴要翻译的文字"), true);
        return;
    }
    if (text.size() > kMaxChars) {
        cancelTranslate();
        clearOutput(); // 超长时清旧译文，不留错配
        setStatus(QStringLiteral("文本过长（%1 字），请分两段翻译（单次最多 %2 字）")
                      .arg(text.size()).arg(kMaxChars), true);
        return;
    }
    if (m_busy)
        cancelTranslate(); // 最新请求优先

    ensureTranslator();
    clearOutput();
    const QString src = m_srcLang->currentData().toString();
    const QString dst = m_dstLang->currentData().toString();
    m_requestText = text;
    m_requestDst = dst;
    m_requestEngine = m_settings->translator;
    // 术语表（设置 glossaryEnabled 开才生效）：applyBefore 清单注入 AI/
    // 本地提示，译文后 applyAfter 强制修正；命中数在状态行回显
    const bool glossaryOn = m_settings->glossaryEnabled;
    m_glossaryHits = glossaryOn ? int(m_glossary.matchedEntries(text).size()) : 0;
    setBusy(true);
    setStatus(QStringLiteral("翻译中（引擎：%1）…")
                  .arg(Translator::displayName(m_settings->translator)));
    m_translator->translate(text, src == QLatin1String("auto") ? QString() : src,
                           dst, m_settings->fallbackLang,
                           glossaryOn ? m_glossary.applyBefore(text) : QString());
}

void TextTranslateDialog::onTranslated(const QString& src, const QString& text)
{
    if (!m_busy)
        return; // 已取消的旧请求
    if (m_input->toPlainText().trimmed() != m_requestText) {
        setBusy(false); // 输入已变化，丢弃旧结果
        m_pendingRetranslate = false;
        return;
    }
    setBusy(false);
    m_lastDetectedSrc = src;
    int glossaryReplaced = 0;
    const QString fixed = m_settings->glossaryEnabled
                              ? m_glossary.applyAfter(text, &glossaryReplaced)
                              : text;
    m_output->setPlainText(fixed);
    UiStyle::fadeInWidget(m_output, 180); // 译文出现轻淡入
    m_outputCount->setText(QStringLiteral("%1 字").arg(fixed.size()));
    m_copyBtn->setEnabled(!fixed.isEmpty());
    m_copyCompareBtn->setEnabled(!fixed.isEmpty()
                                 && !m_input->toPlainText().trimmed().isEmpty());
    refreshCompare();

    // 状态行用请求时的目标语言/引擎（自动检测源=目标时 Translator 改用备用目标）
    QString dst = m_requestDst;
    if (Translator::normalizeLang(src) == Translator::normalizeLang(dst))
        dst = m_settings->fallbackLang;

    QString status = QStringLiteral("已翻译：%1 → %2 · 引擎：%3 · 译文 %4 字")
                         .arg(Translator::langDisplayName(src),
                              Translator::langDisplayName(dst),
                              Translator::displayName(m_requestEngine))
                         .arg(fixed.size());
    if (m_glossaryHits > 0)
        status += QStringLiteral(" · 术语表命中 %1 条，译文已强制修正 %2 处")
                      .arg(m_glossaryHits).arg(glossaryReplaced);
    setStatus(status);
    if (m_pendingRetranslate) {
        m_pendingRetranslate = false;
        if (!m_input->toPlainText().trimmed().isEmpty())
            translateNow();
    }
}

void TextTranslateDialog::onFailed(const QString& err)
{
    if (!m_busy)
        return;
    setBusy(false);
    if (m_pendingRetranslate) {
        m_pendingRetranslate = false;
        if (!m_input->toPlainText().trimmed().isEmpty()) {
            translateNow();
            return;
        }
    }
    setStatus(err, true);
    m_copyBtn->setEnabled(!m_output->toPlainText().isEmpty());
}

void TextTranslateDialog::swapLanguages()
{
    cancelTranslate();
    const QString oldSrc = m_srcLang->currentData().toString();
    const QString oldDst = m_dstLang->currentData().toString();
    QString newSrc, newDst;
    if (oldSrc == QLatin1String("auto")) {
        // 自动检测：新源语言 = 原目标语言；新目标语言 = 上次检测到的源语言
        newSrc = oldDst;
        QString d = Translator::normalizeLang(m_lastDetectedSrc);
        if (d.isEmpty() || d == oldDst)
            d = Translator::normalizeLang(m_settings->fallbackLang);
        if (d.isEmpty() || d == oldDst)
            d = oldDst == QLatin1String("en") ? QStringLiteral("zh") : QStringLiteral("en");
        newDst = d;
    } else {
        newSrc = oldDst;
        newDst = oldSrc;
    }

    {
        const QSignalBlocker b1(m_srcLang);
        const QSignalBlocker b2(m_dstLang);
        if (const int si = m_srcLang->findData(newSrc); si >= 0)
            m_srcLang->setCurrentIndex(si);
        if (const int di = m_dstLang->findData(newDst); di >= 0)
            m_dstLang->setCurrentIndex(di);
    }

    const QString out = m_output->toPlainText();
    if (!out.trimmed().isEmpty()) {
        const QSignalBlocker b(m_input);
        m_input->setPlainText(truncateWithNotice(out));
        updateCount();
    }
    clearOutput();

    if (m_auto->isChecked() && !m_input->toPlainText().trimmed().isEmpty())
        translateNow();
    else
        setStatus(QStringLiteral("已交换语言（引擎：%1）")
                      .arg(Translator::displayName(m_settings->translator)));
}

void TextTranslateDialog::copyResult()
{
    const QString out = m_output->toPlainText();
    if (out.isEmpty()) {
        setStatus(QStringLiteral("还没有译文可复制"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(out);
    setStatus(QStringLiteral("译文已复制到剪贴板（%1 字）").arg(out.size()));
}

void TextTranslateDialog::pasteClipboard()
{
    const QString t = QGuiApplication::clipboard()->text();
    if (t.trimmed().isEmpty()) {
        setStatus(QStringLiteral("剪贴板中没有文字"), true);
        return;
    }
    cancelTranslate();
    {
        const QSignalBlocker b(m_input);
        m_input->setPlainText(truncateWithNotice(t));
    }
    updateCount();
    clearOutput();
    if (m_auto->isChecked())
        translateNow();
    else
        setStatus(QStringLiteral("已粘贴 %1 字，点击「翻译」或按 Ctrl+Enter")
                      .arg(m_input->toPlainText().size()));
    m_input->setFocus(Qt::OtherFocusReason);
}

void TextTranslateDialog::clearAll()
{
    cancelTranslate(); // 清空取消在途翻译，结果不会自己回来
    {
        const QSignalBlocker b(m_input);
        m_input->clear();
    }
    clearOutput();
    updateCount();
    setBusy(false);
    setStatus(QStringLiteral("就绪 · 引擎：%1 · 输入或粘贴文字后自动翻译")
                  .arg(Translator::displayName(m_settings->translator)));
    m_input->setFocus(Qt::OtherFocusReason);
}

void TextTranslateDialog::setStatus(const QString& text, bool error)
{
    UiStyle::setStatus(m_status, text, error);
}

void TextTranslateDialog::updateCount()
{
    const int n = m_input->toPlainText().size();
    m_inputCount->setText(QStringLiteral("%1 字").arg(n));
    if (m_output->toPlainText().isEmpty())
        m_outputCount->setText(QStringLiteral("0 字"));
}

// ================================================================ 对照双栏

QList<QPair<QString, QString>> TextTranslateDialog::alignParagraphs(const QString& src,
                                                                    const QString& dst)
{
    auto splitParas = [](const QString& t) {
        QStringList out;
        const QString norm = QString(t).replace(QStringLiteral("\r\n"),
                                                QStringLiteral("\n"));
        for (const QString& p : norm.split(QRegularExpression(QStringLiteral("\n\\s*\n"))))
            if (!p.trimmed().isEmpty())
                out.push_back(p.trimmed());
        return out;
    };
    auto splitLines = [](const QString& t) {
        QStringList out;
        const QString norm = QString(t).replace(QStringLiteral("\r\n"),
                                                QStringLiteral("\n"));
        for (const QString& p : norm.split(QLatin1Char('\n')))
            if (!p.trimmed().isEmpty())
                out.push_back(p.trimmed());
        return out;
    };
    QStringList a = splitParas(src);
    QStringList b = splitParas(dst);
    const QStringList la = splitLines(src);
    const QStringList lb = splitLines(dst);
    if (a.size() != b.size()) {
        // 段数不一致（如引擎合并/拆分段落）时改按单行切分，取更接近的一组
        if (qAbs(la.size() - lb.size()) < qAbs(a.size() - b.size())) {
            a = la;
            b = lb;
        }
    } else if (a.size() <= 1 && (la.size() > 1 || lb.size() > 1)) {
        // 双方都是单段但有多行：按行对齐才有对照意义
        a = la;
        b = lb;
    }
    QList<QPair<QString, QString>> out;
    const qsizetype n = qMax(a.size(), b.size());
    for (qsizetype i = 0; i < n; ++i)
        out.push_back({i < a.size() ? a[i] : QString(),
                       i < b.size() ? b[i] : QString()});
    return out;
}

void TextTranslateDialog::setCompareMode(bool on)
{
    if (!m_stack)
        return;
    m_stack->setCurrentIndex(on ? 1 : 0);
    if (QWidget* page = m_stack->currentWidget())
        UiStyle::fadeInWidget(page, 180); // 切换编辑/对照时淡入
    if (on) {
        refreshCompare();
        if (m_output->toPlainText().trimmed().isEmpty())
            setStatus(QStringLiteral("对照模式：尚无译文，翻译完成后逐段对齐显示"));
    } else {
        m_input->setFocus(Qt::OtherFocusReason);
    }
}

void TextTranslateDialog::refreshCompare()
{
    if (!m_compare || !m_input || !m_output)
        return;
    const auto pairs = alignParagraphs(m_input->toPlainText(),
                                       m_output->toPlainText());
    m_compare->setRowCount(0);
    for (const auto& [src, dst] : pairs) {
        const int r = m_compare->rowCount();
        m_compare->insertRow(r);
        auto* srcItem = new QTableWidgetItem(src);
        srcItem->setTextAlignment(Qt::AlignLeft | Qt::AlignTop);
        auto* dstItem = new QTableWidgetItem(dst);
        dstItem->setTextAlignment(Qt::AlignLeft | Qt::AlignTop);
        m_compare->setItem(r, 0, srcItem);
        m_compare->setItem(r, 1, dstItem);
    }
    m_compare->resizeRowsToContents();
}

void TextTranslateDialog::copyCompare()
{
    const auto pairs = alignParagraphs(m_input->toPlainText(),
                                       m_output->toPlainText());
    if (pairs.isEmpty()) {
        setStatus(QStringLiteral("还没有可复制的对照内容"), true);
        return;
    }
    QStringList blocks;
    for (const auto& [src, dst] : pairs) {
        QString block;
        if (!src.isEmpty())
            block += src;
        if (!dst.isEmpty())
            block += (block.isEmpty() ? QString() : QStringLiteral("\n")) + dst;
        if (!block.isEmpty())
            blocks.push_back(block);
    }
    QGuiApplication::clipboard()->setText(blocks.join(QStringLiteral("\n\n")));
    setStatus(QStringLiteral("对照文本已复制到剪贴板（%1 段）").arg(pairs.size()));
}

// ================================================================ 术语表

void TextTranslateDialog::updateGlossaryButton()
{
    if (m_glossaryBtn)
        m_glossaryBtn->setText(m_glossary.count() > 0
                                   ? QStringLiteral("术语表（%1）").arg(m_glossary.count())
                                   : QStringLiteral("术语表"));
}

void TextTranslateDialog::openGlossary()
{
    if (!m_glossaryEditor) {
        m_glossaryEditor = new GlossaryEditor(this);
        connect(m_glossaryEditor, &GlossaryEditor::saved, this, [this] {
            QString err;
            if (!m_glossary.load(QString(), &err)) {
                setStatus(err, true);
                return;
            }
            updateGlossaryButton();
            // 术语变了：自动翻译开且有原文时立即按新术语重译
            if (m_auto->isChecked() && !m_input->toPlainText().trimmed().isEmpty()
                && !m_busy)
                translateNow();
        });
    } else {
        m_glossaryEditor->reload();
    }
    m_glossaryEditor->show();
    m_glossaryEditor->raise();
    m_glossaryEditor->activateWindow();
}
