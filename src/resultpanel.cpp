#include "resultpanel.h"

#include "ocr.h"
#include "translator.h"
#include "uistyle.h"

#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFont>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QSplitter>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace {

constexpr int kMaxTranslateChars = 5000;

// 把窗口放在 atGlobal 附近，并保证含标题栏/边框完整落在屏幕可用区域内；
// 小屏下先把窗口（及最小尺寸）钳制到可用区域内
void placeOnScreen(QWidget* w, const QPoint& atGlobal)
{
    QScreen* sc = QGuiApplication::screenAt(atGlobal);
    if (!sc)
        sc = QGuiApplication::primaryScreen();
    if (!sc)
        return;
    const QRect avail = sc->availableGeometry();
    const int frameW = w->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, nullptr, w);
    const int titleH = w->style()->pixelMetric(QStyle::PM_TitleBarHeight, nullptr, w);
    const int maxW = qMax(280, avail.width() - frameW * 2);
    const int maxH = qMax(240, avail.height() - titleH - frameW);
    w->setMinimumSize(qMin(w->minimumWidth(), maxW), qMin(w->minimumHeight(), maxH));
    w->resize(qMin(w->width(), maxW), qMin(w->height(), maxH));
    QPoint pos = atGlobal;
    pos.setX(qBound(avail.left() + frameW, pos.x(),
                    qMax(avail.left() + frameW, avail.right() + 1 - frameW - w->width())));
    pos.setY(qBound(avail.top() + titleH, pos.y(),
                    qMax(avail.top() + titleH, avail.bottom() + 1 - frameW - w->height())));
    w->move(pos);
}

QString lineCharStats(const QString& t)
{
    if (t.isEmpty())
        return QStringLiteral("0 行 · 0 字");
    return QStringLiteral("%1 行 · %2 字").arg(t.count(QLatin1Char('\n')) + 1).arg(t.size());
}

} // namespace

// ================================================================ OCR 识别结果面板（纯 OCR）

OcrResultPanel::OcrResultPanel(const QImage& image, const QPoint& atGlobal, QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::WindowStaysOnTopHint)
    , m_image(image)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setProperty("appWindow", true);
    setWindowIcon(UiStyle::appIcon());
    setWindowTitle(QStringLiteral("SnapTrans · OCR 文字提取"));
    resize(580, 520);
    setMinimumSize(460, 360);
    placeOnScreen(this, atGlobal);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(12);

    // ---------------- 标题区 ----------------
    auto* head = new QHBoxLayout;
    head->setSpacing(10);
    auto* titles = new QVBoxLayout;
    titles->setSpacing(2);
    titles->addWidget(UiStyle::title(QStringLiteral("OCR 识别结果"), this));
    titles->addWidget(UiStyle::subtitle(
        QStringLiteral("%1 · 识别出的文字可直接编辑后复制或导出").arg(OcrEngine::modelDisplayName()),
        this));
    head->addLayout(titles);
    head->addStretch(1);
    head->addWidget(UiStyle::badge(QStringLiteral("OCR · 本地离线"), this), 0, Qt::AlignVCenter);
    root->addLayout(head);

    // ---------------- 文字区 ----------------
    auto* card = UiStyle::card(this);
    auto* cl = new QVBoxLayout(card);
    cl->setContentsMargins(12, 10, 12, 12);
    cl->setSpacing(8);
    auto* ch = new QHBoxLayout;
    ch->setSpacing(8);
    ch->addWidget(UiStyle::section(QStringLiteral("识别文字"), card));
    ch->addStretch(1);
    m_count = UiStyle::muted(QStringLiteral("0 行 · 0 字"), card);
    ch->addWidget(m_count);
    cl->addLayout(ch);

    m_text = new QPlainTextEdit(card);
    m_text->setPlaceholderText(QStringLiteral("识别出的文字会显示在这里，可直接编辑…"));
    m_text->setTabChangesFocus(true);
    QFont f = m_text->font();
    f.setPointSizeF(f.pointSizeF() + 1.0);
    m_text->setFont(f);
    cl->addWidget(m_text, 1);
    root->addWidget(card, 1);

    // ---------------- 按钮 ----------------
    auto* btnRow = new QHBoxLayout;
    btnRow->setSpacing(8);
    m_copyBtn = UiStyle::primaryButton(QStringLiteral("复制文字"), this);
    m_copyBtn->setToolTip(QStringLiteral("把识别结果复制到剪贴板"));
    m_copyBtn->setEnabled(false);
    m_exportBtn = new QPushButton(QStringLiteral("导出 TXT…"), this);
    m_exportBtn->setToolTip(QStringLiteral("把识别结果保存为 UTF-8 文本文件（Ctrl+S）"));
    m_exportBtn->setEnabled(false);
    auto* closeBtn = UiStyle::ghostButton(QStringLiteral("关闭"), this);
    btnRow->addWidget(m_copyBtn);
    btnRow->addWidget(m_exportBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(closeBtn);
    root->addLayout(btnRow);

    // ---------------- 状态行 ----------------
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_status);

    // ---------------- 信号 ----------------
    connect(m_copyBtn, &QPushButton::clicked, this, &OcrResultPanel::copyText);
    connect(m_exportBtn, &QPushButton::clicked, this, &OcrResultPanel::exportText);
    connect(closeBtn, &QPushButton::clicked, this, &QWidget::close);
    connect(m_text, &QPlainTextEdit::textChanged, this, [this] {
        if (m_busy)
            m_userEdited = true; // 识别中手动编辑/清空，结果回来不覆盖
        const QString t = m_text->toPlainText();
        const bool has = !t.trimmed().isEmpty();
        m_copyBtn->setEnabled(has);
        m_exportBtn->setEnabled(has);
        m_count->setText(lineCharStats(t));
    });
    auto* scSave = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_S), this);
    scSave->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scSave, &QShortcut::activated, this, &OcrResultPanel::exportText);

    startOcr();
}

void OcrResultPanel::startOcr()
{
    if (m_busy)
        return;
    m_busy = true;
    setStatus(QStringLiteral("正在识别文字…"));

    auto* watcher = new QFutureWatcher<OcrResult>(this);
    connect(watcher, &QFutureWatcher<OcrResult>::finished, this, [this, watcher] {
        watcher->deleteLater();
        m_busy = false;
        const OcrResult r = watcher->result();
        if (!r.ok) {
            setStatus(QStringLiteral("OCR 失败：%1").arg(r.error), true);
            return;
        }
        if (m_userEdited) {
            setStatus(QStringLiteral("识别完成，但你已编辑文本，未覆盖你的修改"));
            return;
        }
        m_text->setPlainText(r.joined());
        const QString tip = OcrEngine::accuracyTip();
        m_status->setToolTip(tip);
        const QString tipLine = tip.isEmpty() ? QString() : QStringLiteral("\n") + tip;
        if (r.lines.isEmpty()) {
            setStatus(QStringLiteral("没有识别到文字（识别语言：%1）%2").arg(r.lang, tipLine));
            return;
        }
        setStatus(QStringLiteral("识别完成 · 语言：%1 · %2 行 · %3 字%4")
                      .arg(r.lang).arg(r.lines.size()).arg(r.joined().size()).arg(tipLine));
    });
    watcher->setFuture(QtConcurrent::run(&OcrEngine::recognize, m_image));
}

void OcrResultPanel::copyText()
{
    const QString text = m_text->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("没有可复制的文字"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(text);
    setStatus(QStringLiteral("已复制 %1 字到剪贴板").arg(text.size()));
}

void OcrResultPanel::exportText()
{
    const QString text = m_text->toPlainText();
    if (text.trimmed().isEmpty()) { // Ctrl+S 绕过按钮禁用时也不导出空文件
        setStatus(QStringLiteral("没有可导出的文字"), true);
        return;
    }
    const QString name = QStringLiteral("OCR_%1.txt")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    QString err;
    const QString path = UiStyle::exportText(this, text, name, &err);
    if (!path.isEmpty())
        setStatus(QStringLiteral("已导出到：%1").arg(QDir::toNativeSeparators(path)));
    else if (!err.isEmpty())
        setStatus(QStringLiteral("导出失败：%1").arg(err), true);
}

void OcrResultPanel::setStatus(const QString& text, bool error)
{
    UiStyle::setStatus(m_status, text, error);
}

void OcrResultPanel::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape) {
        close();
        return;
    }
    QWidget::keyPressEvent(e);
}

// ================================================================ 截图翻译结果面板

TranslateResultPanel::TranslateResultPanel(const QImage& image, const AppSettings* settings,
                                           const QPoint& atGlobal, QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::WindowStaysOnTopHint)
    , m_image(image)
    , m_settings(settings ? *settings : AppSettings()) // settings 判空：用默认配置兜底
{
    setAttribute(Qt::WA_DeleteOnClose);
    setProperty("appWindow", true);
    setWindowIcon(UiStyle::appIcon());
    setWindowTitle(QStringLiteral("SnapTrans · 截图翻译"));
    resize(620, 600);
    setMinimumSize(500, 420);
    placeOnScreen(this, atGlobal);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(12);

    // ---------------- 标题区 ----------------
    auto* head = new QHBoxLayout;
    head->setSpacing(10);
    auto* titles = new QVBoxLayout;
    titles->setSpacing(2);
    titles->addWidget(UiStyle::title(QStringLiteral("截图翻译"), this));
    titles->addWidget(UiStyle::subtitle(
        QStringLiteral("识别图片中的文字并翻译；可先修改原文，再重新翻译"), this));
    head->addLayout(titles);
    head->addStretch(1);
    head->addWidget(UiStyle::badge(
                        QStringLiteral("引擎 · %1").arg(Translator::displayName(m_settings.translator)),
                        this),
                    0, Qt::AlignVCenter);
    root->addLayout(head);

    // ---------------- 控制条：目标语言 + 重新翻译 ----------------
    auto* ctrlCard = UiStyle::card(this);
    auto* ctrl = new QHBoxLayout(ctrlCard);
    ctrl->setContentsMargins(12, 8, 12, 8);
    ctrl->setSpacing(8);
    ctrl->addWidget(UiStyle::section(QStringLiteral("目标语言"), ctrlCard));
    m_target = new QComboBox(ctrlCard);
    for (const auto& [name, code] : Translator::languages())
        m_target->addItem(name, code);
    if (const int idx = m_target->findData(m_settings.targetLang); idx >= 0)
        m_target->setCurrentIndex(idx);
    m_target->setMinimumWidth(150);
    ctrl->addWidget(m_target);
    ctrl->addStretch(1);
    m_reBtn = UiStyle::primaryButton(QStringLiteral("重新翻译"), ctrlCard);
    m_reBtn->setToolTip(QStringLiteral("翻译原文（可先直接修改原文再点此按钮）"));
    ctrl->addWidget(m_reBtn);
    root->addWidget(ctrlCard);

    // ---------------- 原文 / 译文 ----------------
    auto* split = new QSplitter(Qt::Vertical, this);
    split->setChildrenCollapsible(false);
    split->setHandleWidth(10);

    auto* srcCard = UiStyle::card(split);
    auto* srcLay = new QVBoxLayout(srcCard);
    srcLay->setContentsMargins(12, 10, 12, 12);
    srcLay->setSpacing(8);
    auto* srcHead = new QHBoxLayout;
    srcHead->setSpacing(8);
    srcHead->addWidget(UiStyle::section(QStringLiteral("原文（可修改）"), srcCard));
    srcHead->addStretch(1);
    m_srcCount = UiStyle::muted(QStringLiteral("0 行 · 0 字"), srcCard);
    srcHead->addWidget(m_srcCount);
    srcLay->addLayout(srcHead);
    m_orig = new QPlainTextEdit(srcCard);
    m_orig->setPlaceholderText(QStringLiteral("识别出的文字会显示在这里，可直接编辑后重新翻译…"));
    m_orig->setTabChangesFocus(true);
    srcLay->addWidget(m_orig, 1);

    auto* dstCard = UiStyle::card(split);
    auto* dstLay = new QVBoxLayout(dstCard);
    dstLay->setContentsMargins(12, 10, 12, 12);
    dstLay->setSpacing(8);
    auto* dstHead = new QHBoxLayout;
    dstHead->setSpacing(8);
    dstHead->addWidget(UiStyle::section(QStringLiteral("译文"), dstCard));
    dstHead->addStretch(1);
    m_dstCount = UiStyle::muted(QStringLiteral("0 字"), dstCard);
    dstHead->addWidget(m_dstCount);
    dstLay->addLayout(dstHead);
    m_trans = new QPlainTextEdit(dstCard);
    m_trans->setReadOnly(true);
    m_trans->setPlaceholderText(QStringLiteral("翻译完成后，译文会显示在这里…"));
    dstLay->addWidget(m_trans, 1);

    QFont editFont = m_orig->font();
    editFont.setPointSizeF(editFont.pointSizeF() + 1.0);
    m_orig->setFont(editFont);
    m_trans->setFont(editFont);

    split->addWidget(srcCard);
    split->addWidget(dstCard);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    split->setSizes({190, 260});
    root->addWidget(split, 1);

    // ---------------- 按钮行 ----------------
    auto* btnRow = new QHBoxLayout;
    btnRow->setSpacing(8);
    m_copyOrigBtn = new QPushButton(QStringLiteral("复制原文"), this);
    m_copyOrigBtn->setEnabled(false);
    m_copyTransBtn = new QPushButton(QStringLiteral("复制译文"), this);
    m_copyTransBtn->setEnabled(false);
    auto* closeBtn = UiStyle::ghostButton(QStringLiteral("关闭"), this);
    btnRow->addWidget(m_copyOrigBtn);
    btnRow->addWidget(m_copyTransBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(closeBtn);
    root->addLayout(btnRow);

    // ---------------- 状态行 ----------------
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_status);
    setStatus(QStringLiteral("正在识别文字…"));

    // ---------------- 信号 ----------------
    connect(m_reBtn, &QPushButton::clicked, this, &TranslateResultPanel::retranslate);
    connect(m_copyOrigBtn, &QPushButton::clicked, this, &TranslateResultPanel::copyOriginal);
    connect(m_copyTransBtn, &QPushButton::clicked, this, &TranslateResultPanel::copyTranslated);
    connect(closeBtn, &QPushButton::clicked, this, &QWidget::close);
    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(700);
    connect(m_debounce, &QTimer::timeout, this, [this] {
        if (!m_ocrBusy && !m_orig->toPlainText().trimmed().isEmpty())
            retranslate();
    });
    connect(m_target, &QComboBox::currentIndexChanged, this, [this] {
        if (m_ocrBusy || m_orig->toPlainText().trimmed().isEmpty())
            return;
        if (m_transBusy) {
            m_pendingRetranslate = true; // 不吞切换：完成后按新目标语言重译
            setStatus(QStringLiteral("目标语言已切换为 %1，当前翻译完成后自动重译")
                          .arg(Translator::langDisplayName(m_target->currentData().toString())));
            return;
        }
        retranslate();
    });
    connect(m_orig, &QPlainTextEdit::textChanged, this, [this] {
        const QString t = m_orig->toPlainText();
        m_copyOrigBtn->setEnabled(!t.trimmed().isEmpty());
        m_srcCount->setText(lineCharStats(t));
        if (m_settingText)
            return;
        m_ocrLang.clear(); // 编辑原文后不再沿用旧 OCR 语言作源语言
        if (t.trimmed().isEmpty()) {
            cancelTranslate();
            m_trans->clear();
            m_dstCount->setText(QStringLiteral("0 字"));
            m_copyTransBtn->setEnabled(false);
            return;
        }
        if (!m_ocrBusy)
            m_debounce->start(); // 改原文防抖自动重译
    });
    for (const Qt::Key key : {Qt::Key_Return, Qt::Key_Enter}) { // 含小键盘 Enter
        auto* sc = new QShortcut(QKeySequence(Qt::CTRL | key), this);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, &TranslateResultPanel::retranslate);
    }

    m_translator = new Translator(m_settings.translator, m_settings.deeplKey,
                                  m_settings.baiduAppId, m_settings.baiduKey,
                                  m_settings.localModelPath, m_settings.localThreads, this);
    m_translator->setProxy(m_settings.proxyMode, m_settings.proxyHost, m_settings.proxyPort);
    connect(m_translator, &Translator::translated, this,
            [this](const QString& src, const QString& text) {
                if (!m_transBusy)
                    return; // 已取消的旧请求
                if (m_orig->toPlainText().trimmed() != m_requestText) {
                    setBusy(false); // 输入已变化，丢弃旧结果（防抖会重译）
                    m_pendingRetranslate = false;
                    return;
                }
                setBusy(false);
                m_trans->setPlainText(text);
                m_dstCount->setText(QStringLiteral("%1 字").arg(text.size()));
                m_copyTransBtn->setEnabled(!text.isEmpty());
                QString dst = m_requestTarget; // 状态行用请求时目标语言
                if (Translator::normalizeLang(src) == Translator::normalizeLang(dst))
                    dst = m_requestFallback;
                setStatus(QStringLiteral("已翻译：%1 → %2 · 引擎：%3 · 译文 %4 字")
                              .arg(Translator::langDisplayName(src),
                                   Translator::langDisplayName(dst),
                                   Translator::displayName(m_settings.translator))
                              .arg(text.size()));
                if (m_pendingRetranslate) {
                    m_pendingRetranslate = false;
                    if (!m_orig->toPlainText().trimmed().isEmpty())
                        retranslate();
                }
            });
    connect(m_translator, &Translator::failed, this, [this](const QString& err) {
        if (!m_transBusy)
            return;
        setBusy(false);
        m_copyTransBtn->setEnabled(false);
        if (m_pendingRetranslate) {
            m_pendingRetranslate = false;
            if (!m_orig->toPlainText().trimmed().isEmpty()) {
                retranslate();
                return;
            }
        }
        setStatus(err, true);
    });

    startOcr();
}

void TranslateResultPanel::startOcr()
{
    if (m_ocrBusy)
        return;
    m_ocrBusy = true;
    setStatus(QStringLiteral("正在识别文字…"));

    auto* watcher = new QFutureWatcher<OcrResult>(this);
    connect(watcher, &QFutureWatcher<OcrResult>::finished, this, [this, watcher] {
        watcher->deleteLater();
        m_ocrBusy = false;
        const OcrResult r = watcher->result();
        if (!r.ok) {
            setStatus(QStringLiteral("OCR 失败：%1").arg(r.error), true);
            return;
        }
        m_ocrLang = r.lang;
        m_settingText = true;
        m_orig->setPlainText(r.joined());
        m_settingText = false;
        const QString tip = OcrEngine::accuracyTip();
        m_status->setToolTip(tip);
        const QString tipLine = tip.isEmpty() ? QString() : QStringLiteral("\n") + tip;
        if (r.lines.isEmpty()) {
            m_trans->clear();
            m_dstCount->setText(QStringLiteral("0 字"));
            m_copyTransBtn->setEnabled(false);
            setStatus(QStringLiteral("没有识别到文字（识别语言：%1）%2").arg(r.lang, tipLine));
            return;
        }
        retranslate();
    });
    watcher->setFuture(QtConcurrent::run(&OcrEngine::recognize, m_image));
}

void TranslateResultPanel::setBusy(bool busy)
{
    m_transBusy = busy;
    m_reBtn->setEnabled(!busy);
    m_reBtn->setText(busy ? QStringLiteral("翻译中…") : QStringLiteral("重新翻译"));
    if (busy)
        m_copyTransBtn->setEnabled(false);
}

void TranslateResultPanel::cancelTranslate()
{
    if (m_debounce)
        m_debounce->stop();
    m_pendingRetranslate = false;
    if (m_translator)
        m_translator->cancel();
    setBusy(false);
}

void TranslateResultPanel::retranslate()
{
    const QString text = m_orig->toPlainText().trimmed();
    if (text.isEmpty()) {
        cancelTranslate();
        m_trans->clear(); // 清空原文时旧译文一并清掉
        m_dstCount->setText(QStringLiteral("0 字"));
        m_copyTransBtn->setEnabled(false);
        if (!m_ocrBusy)
            setStatus(QStringLiteral("没有可翻译的文字"), true);
        return;
    }
    if (text.size() > kMaxTranslateChars) { // 面板同样受 5000 字上限约束
        cancelTranslate();
        m_trans->clear();
        m_dstCount->setText(QStringLiteral("0 字"));
        m_copyTransBtn->setEnabled(false);
        setStatus(QStringLiteral("文字过长（%1 字），单次翻译请控制在 %2 字以内")
                      .arg(text.size()).arg(kMaxTranslateChars), true);
        return;
    }
    if (m_transBusy)
        cancelTranslate(); // 最新请求优先，先取消在途
    if (m_debounce)
        m_debounce->stop();
    QString target = m_target->currentData().toString();
    // 识别语言与目标相同 → 用备用目标
    if (!m_ocrLang.isEmpty()
        && Translator::normalizeLang(m_ocrLang) == Translator::normalizeLang(target)) {
        target = m_settings.fallbackLang;
    }
    m_requestText = text;
    m_requestTarget = target;
    m_requestFallback = m_settings.fallbackLang;
    m_trans->clear();
    m_dstCount->setText(QStringLiteral("0 字"));
    m_copyTransBtn->setEnabled(false);
    setBusy(true);
    setStatus(QStringLiteral("翻译中（引擎：%1）…")
                  .arg(Translator::displayName(m_settings.translator)));
    m_translator->translate(text, m_ocrLang, target, m_settings.fallbackLang);
}

void TranslateResultPanel::copyOriginal()
{
    const QString text = m_orig->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("原文为空"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(text);
    setStatus(QStringLiteral("原文已复制到剪贴板（%1 字）").arg(text.size()));
}

void TranslateResultPanel::copyTranslated()
{
    const QString text = m_trans->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("还没有译文可复制"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(text);
    setStatus(QStringLiteral("译文已复制到剪贴板（%1 字）").arg(text.size()));
}

void TranslateResultPanel::setStatus(const QString& text, bool error)
{
    UiStyle::setStatus(m_status, text, error);
}

void TranslateResultPanel::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape) {
        close();
        return;
    }
    QWidget::keyPressEvent(e);
}
