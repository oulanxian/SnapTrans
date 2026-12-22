#include "texttranslatedialog.h"

#include "appsettings.h"
#include "translator.h"
#include "uistyle.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFont>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QScreen>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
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
    resize(1000, 650);
    setMinimumSize(760, 500);
    if (QScreen* sc = QGuiApplication::primaryScreen()) { // 小屏钳制
        const QRect avail = sc->availableGeometry();
        setMinimumSize(qMin(760, avail.width()), qMin(500, avail.height()));
        resize(qMin(1000, avail.width()), qMin(650, avail.height()));
    }

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(12);

    // ---------------- 标题区 ----------------
    auto* head = new QHBoxLayout;
    head->setSpacing(10);
    auto* titles = new QVBoxLayout;
    titles->setSpacing(2);
    titles->addWidget(UiStyle::title(QStringLiteral("文字翻译"), this));
    titles->addWidget(UiStyle::subtitle(
        QStringLiteral("输入、粘贴或编辑文字后自动翻译；译文可一键复制"), this));
    head->addLayout(titles);
    head->addStretch(1);
    m_engineBadge = UiStyle::badge(QString(), this);
    m_engineBadge->setToolTip(QStringLiteral("在托盘菜单「设置 → 翻译」中可切换翻译引擎与本地模型"));
    head->addWidget(m_engineBadge, 0, Qt::AlignVCenter);
    root->addLayout(head);

    // ---------------- 语言栏 ----------------
    auto* langCard = UiStyle::card(this);
    auto* langRow = new QHBoxLayout(langCard);
    langRow->setContentsMargins(12, 8, 12, 8);
    langRow->setSpacing(8);

    langRow->addWidget(UiStyle::section(QStringLiteral("源语言"), langCard));
    m_srcLang = new QComboBox(langCard);
    m_srcLang->addItem(QStringLiteral("自动检测"), QStringLiteral("auto"));
    for (const auto& [name, code] : Translator::languages())
        m_srcLang->addItem(name, code);
    m_srcLang->setMinimumWidth(140);
    langRow->addWidget(m_srcLang);

    auto* swapBtn = new QPushButton(QStringLiteral("⇄ 交换"), langCard);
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
    root->addWidget(langCard);

    // ---------------- 原文 / 译文 ----------------
    auto* split = new QSplitter(Qt::Horizontal, this);
    split->setChildrenCollapsible(false);
    split->setHandleWidth(10);

    auto* left = UiStyle::card(split);
    auto* leftLay = new QVBoxLayout(left);
    leftLay->setContentsMargins(12, 10, 12, 12);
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
    rightLay->setContentsMargins(12, 10, 12, 12);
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
    split->setSizes({440, 440});
    root->addWidget(split, 1);

    // 编辑区字号稍大一点，阅读更轻松
    QFont editFont = m_input->font();
    editFont.setPointSizeF(editFont.pointSizeF() + 1.0);
    m_input->setFont(editFont);
    m_output->setFont(editFont);

    // ---------------- 按钮行 ----------------
    auto* btnRow = new QHBoxLayout;
    btnRow->setSpacing(8);
    m_translateBtn = UiStyle::primaryButton(QStringLiteral("翻译  Ctrl+Enter"), this);
    m_copyBtn = new QPushButton(QStringLiteral("复制译文"), this);
    m_copyBtn->setToolTip(QStringLiteral("把译文复制到剪贴板"));
    m_copyBtn->setEnabled(false);
    auto* pasteBtn = new QPushButton(QStringLiteral("粘贴"), this);
    pasteBtn->setToolTip(QStringLiteral("把剪贴板中的文字填入原文"));
    auto* clearBtn = UiStyle::ghostButton(QStringLiteral("清空"), this);
    clearBtn->setToolTip(QStringLiteral("清空原文与译文"));

    btnRow->addWidget(m_translateBtn);
    btnRow->addWidget(m_copyBtn);
    btnRow->addWidget(pasteBtn);
    btnRow->addWidget(clearBtn);
    btnRow->addStretch(1);
    root->addLayout(btnRow);

    // ---------------- 状态行 ----------------
    m_status = new QLabel(this);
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
    connect(swapBtn, &QPushButton::clicked, this, &TextTranslateDialog::swapLanguages);
    connect(pasteBtn, &QPushButton::clicked, this, &TextTranslateDialog::pasteClipboard);
    connect(clearBtn, &QPushButton::clicked, this, &TextTranslateDialog::clearAll);

    auto* scRet = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
    scRet->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scRet, &QShortcut::activated, this, &TextTranslateDialog::translateNow);
    auto* scEnter = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Enter), this);
    scEnter->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scEnter, &QShortcut::activated, this, &TextTranslateDialog::translateNow);

    ensureTranslator();
    clearOutput();
    updateCount();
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
    const QString sig = m_settings->translator + sep + m_settings->deeplKey + sep
                        + m_settings->baiduAppId + sep + m_settings->baiduKey + sep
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
    m_translator = new Translator(m_settings->translator, m_settings->deeplKey,
                                  m_settings->baiduAppId, m_settings->baiduKey,
                                  m_settings->localModelPath, m_settings->localThreads, this);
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
    m_lastDetectedSrc.clear();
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
    setBusy(true);
    setStatus(QStringLiteral("翻译中（引擎：%1）…")
                  .arg(Translator::displayName(m_settings->translator)));
    m_translator->translate(text, src == QLatin1String("auto") ? QString() : src,
                           dst, m_settings->fallbackLang);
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
    m_output->setPlainText(text);
    m_outputCount->setText(QStringLiteral("%1 字").arg(text.size()));
    m_copyBtn->setEnabled(!text.isEmpty());

    // 状态行用请求时的目标语言/引擎（自动检测源=目标时 Translator 改用备用目标）
    QString dst = m_requestDst;
    if (Translator::normalizeLang(src) == Translator::normalizeLang(dst))
        dst = m_settings->fallbackLang;

    setStatus(QStringLiteral("已翻译：%1 → %2 · 引擎：%3 · 译文 %4 字")
                  .arg(Translator::langDisplayName(src), Translator::langDisplayName(dst),
                       Translator::displayName(m_requestEngine))
                  .arg(text.size()));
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
