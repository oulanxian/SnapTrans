#include "desktopsprite.h"

#include "appsettings.h"
#include "ocr.h"
#include "translator.h"
#include "uistyle.h"

#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDir>
#include <QEnterEvent>
#include <QFont>
#include <QFrame>
#include <QFutureWatcher>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadialGradient>
#include <QScreen>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTextCursor>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <cmath>

namespace {

constexpr int kFaceSize = 104;
constexpr int kPanelWidth = 408;
constexpr int kPanelHeight = 568;
constexpr int kMaxTranslateChars = 5000;

QString lineCharStats(const QString& t)
{
    if (t.isEmpty())
        return QStringLiteral("0 行 · 0 字");
    return QStringLiteral("%1 行 · %2 字").arg(t.count(QLatin1Char('\n')) + 1).arg(t.size());
}

QString charStats(const QString& t)
{
    return QStringLiteral("%1 字").arg(t.size());
}

QImage imageFromClipboard()
{
    const QMimeData* md = QGuiApplication::clipboard()->mimeData();
    if (!md)
        return {};
    if (md->hasImage()) {
        const QImage img = qvariant_cast<QImage>(md->imageData());
        if (!img.isNull())
            return img;
    }
    if (md->hasUrls()) {
        for (const QUrl& u : md->urls()) {
            const QString lf = u.toLocalFile();
            if (lf.isEmpty())
                continue;
            QImage img;
            if (img.load(lf))
                return img;
        }
    }
    return {};
}

} // namespace

DesktopSprite::DesktopSprite(const AppSettings* settings, QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
    , m_settings(settings)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setWindowTitle(QStringLiteral("SnapTrans 桌面精灵"));
    setAccessibleName(QStringLiteral("SnapTrans 桌面精灵"));
    setToolTip(QStringLiteral("SnapTrans 精灵\n左键单击打开 / 收起小窗，拖动可移动位置，右键更多操作"));
    setCursor(Qt::PointingHandCursor);
    setFixedSize(kFaceSize, kFaceSize);

    buildPanel();
    refreshSettings();
    updateOcrStats();
    updateTranslateCounts();
    updateBusyUi();
    showMode(Mode::Ocr);

    m_animTimer = new QTimer(this);
    m_animTimer->setInterval(50);
    connect(m_animTimer, &QTimer::timeout, this, [this] {
        ++m_frames;
        update();
    });
    m_animTimer->start();

    placeDefault();
}

DesktopSprite::~DesktopSprite() = default;

// ================================================================ 小窗构建

void DesktopSprite::buildPanel()
{
    m_panel = new QFrame(this, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    m_panel->setAttribute(Qt::WA_TranslucentBackground);
    m_panel->setWindowTitle(QStringLiteral("SnapTrans 精灵小窗"));
    m_panel->setAccessibleName(QStringLiteral("SnapTrans 精灵小窗"));
    m_panel->setFixedSize(kPanelWidth, kPanelHeight);

    auto* outer = new QVBoxLayout(m_panel);
    outer->setContentsMargins(12, 10, 12, 14);
    outer->setSpacing(0);

    auto* card = new QFrame(m_panel);
    card->setObjectName(QStringLiteral("spritePanel"));
    auto* shadow = new QGraphicsDropShadowEffect(card);
    shadow->setBlurRadius(26);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(22, 46, 90, 70));
    card->setGraphicsEffect(shadow);
    outer->addWidget(card);

    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(14, 12, 14, 12);
    lay->setSpacing(8);

    // ---------------- 标题区 ----------------
    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    auto* title = new QLabel(QStringLiteral("SnapTrans 精灵"), card);
    title->setProperty("role", "panelTitle");
    head->addWidget(title);
    head->addStretch(1);
    auto* settingsBtn = UiStyle::ghostButton(QStringLiteral("设置"), card);
    settingsBtn->setToolTip(QStringLiteral("打开 SnapTrans 设置（OCR 模型、翻译引擎、桌面精灵开关等）"));
    auto* collapseBtn = UiStyle::ghostButton(QStringLiteral("收起"), card);
    collapseBtn->setToolTip(QStringLiteral("收起小窗，精灵仍留在桌面（Esc）"));
    head->addWidget(settingsBtn);
    head->addWidget(collapseBtn);
    lay->addLayout(head);

    // ---------------- 模式切换 ----------------
    auto* segRow = new QHBoxLayout;
    segRow->setSpacing(6);
    m_ocrTabBtn = new QPushButton(QStringLiteral("OCR 文字提取"), card);
    m_ocrTabBtn->setProperty("segment", true);
    m_ocrTabBtn->setCheckable(true);
    m_ocrTabBtn->setCursor(Qt::PointingHandCursor);
    m_ocrTabBtn->setToolTip(QStringLiteral("识别图片文字，结果直接显示在精灵小窗里"));
    m_transTabBtn = new QPushButton(QStringLiteral("翻译"), card);
    m_transTabBtn->setProperty("segment", true);
    m_transTabBtn->setCheckable(true);
    m_transTabBtn->setCursor(Qt::PointingHandCursor);
    m_transTabBtn->setToolTip(QStringLiteral("输入、粘贴或截图识别后翻译"));
    segRow->addWidget(m_ocrTabBtn, 1);
    segRow->addWidget(m_transTabBtn, 1);
    lay->addLayout(segRow);

    // ---------------- 内容页 ----------------
    m_stack = new QStackedWidget(card);
    m_stack->addWidget(buildOcrPage());
    m_stack->addWidget(buildTranslatePage());
    lay->addWidget(m_stack, 1);

    // ---------------- 状态行 ----------------
    m_status = new QLabel(card);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_status->setMinimumHeight(32);
    m_status->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    lay->addWidget(m_status);
    UiStyle::setStatus(m_status, QStringLiteral("点击精灵可收起小窗；拖动精灵可移动位置"));

    // ---------------- 信号 ----------------
    connect(m_ocrTabBtn, &QPushButton::clicked, this, [this] { showMode(Mode::Ocr); });
    connect(m_transTabBtn, &QPushButton::clicked, this, [this] { showMode(Mode::Translate); });
    connect(settingsBtn, &QPushButton::clicked, this, &DesktopSprite::settingsRequested);
    connect(collapseBtn, &QPushButton::clicked, this, &DesktopSprite::collapsePanel);

    auto* scEsc = new QShortcut(QKeySequence(Qt::Key_Escape), m_panel);
    scEsc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scEsc, &QShortcut::activated, this, &DesktopSprite::collapsePanel);

    auto* scGo = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), m_panel);
    scGo->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scGo, &QShortcut::activated, this, [this] {
        if (m_stack->currentIndex() == 1)
            startTranslate();
    });

    m_panel->hide();
}

QWidget* DesktopSprite::buildOcrPage()
{
    auto* page = new QWidget(m_stack);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 2, 0, 0);
    lay->setSpacing(8);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(8);
    auto* pasteBtn = UiStyle::primaryButton(QStringLiteral("识别剪贴板"), page);
    pasteBtn->setToolTip(QStringLiteral("识别剪贴板中的图片文字（复制图片或截图后点这里）"));
    m_ocrShotBtn = new QPushButton(QStringLiteral("截图 OCR"), page);
    m_ocrShotBtn->setToolTip(QStringLiteral("开始截图；框选后点击工具栏的 OCR，识别结果会显示在这里"));
    m_modelBadge = UiStyle::badge(OcrEngine::modelDisplayName(), page);
    m_modelBadge->setToolTip(QStringLiteral("当前 OCR 模型等级；可在「设置 → OCR」切换 Tiny / Small / Medium"));
    actions->addWidget(pasteBtn);
    actions->addWidget(m_ocrShotBtn);
    actions->addStretch(1);
    actions->addWidget(m_modelBadge, 0, Qt::AlignVCenter);
    lay->addLayout(actions);

    auto* textHead = new QHBoxLayout;
    textHead->setSpacing(8);
    textHead->addWidget(UiStyle::section(QStringLiteral("识别文字"), page));
    textHead->addStretch(1);
    m_ocrCount = UiStyle::muted(QStringLiteral("0 行 · 0 字"), page);
    textHead->addWidget(m_ocrCount);
    lay->addLayout(textHead);

    m_ocrText = new QPlainTextEdit(page);
    m_ocrText->setPlaceholderText(QStringLiteral("识别出的文字会显示在这里，可直接编辑后复制或导出…"));
    m_ocrText->setTabChangesFocus(true);
    m_ocrText->setMinimumHeight(150);
    QFont editFont = m_ocrText->font();
    editFont.setPointSizeF(editFont.pointSizeF() + 0.5);
    m_ocrText->setFont(editFont);
    lay->addWidget(m_ocrText, 1);

    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(8);
    m_ocrCopyBtn = new QPushButton(QStringLiteral("复制文字"), page);
    m_ocrCopyBtn->setToolTip(QStringLiteral("把识别结果复制到剪贴板"));
    m_ocrExportBtn = new QPushButton(QStringLiteral("导出 TXT"), page);
    m_ocrExportBtn->setToolTip(QStringLiteral("把识别结果保存为 UTF-8 文本文件"));
    auto* clearBtn = UiStyle::ghostButton(QStringLiteral("清空"), page);
    clearBtn->setToolTip(QStringLiteral("清空识别结果"));
    bottom->addWidget(m_ocrCopyBtn);
    bottom->addWidget(m_ocrExportBtn);
    bottom->addStretch(1);
    bottom->addWidget(clearBtn);
    lay->addLayout(bottom);

    connect(pasteBtn, &QPushButton::clicked, this, &DesktopSprite::recognizeClipboard);
    connect(m_ocrShotBtn, &QPushButton::clicked, this, &DesktopSprite::screenshotRequested);
    connect(m_ocrText, &QPlainTextEdit::textChanged, this, &DesktopSprite::updateOcrStats);
    connect(m_ocrCopyBtn, &QPushButton::clicked, this, &DesktopSprite::copyOcrText);
    connect(m_ocrExportBtn, &QPushButton::clicked, this, &DesktopSprite::exportOcrText);
    connect(clearBtn, &QPushButton::clicked, this, &DesktopSprite::clearOcr);
    return page;
}

QWidget* DesktopSprite::buildTranslatePage()
{
    auto* page = new QWidget(m_stack);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 2, 0, 0);
    lay->setSpacing(6);

    auto* top = new QHBoxLayout;
    top->setSpacing(8);
    top->addWidget(UiStyle::section(QStringLiteral("目标语言"), page));
    m_target = new QComboBox(page);
    for (const auto& [name, code] : Translator::languages())
        m_target->addItem(name, code);
    if (m_settings) {
        if (const int idx = m_target->findData(m_settings->targetLang); idx >= 0)
            m_target->setCurrentIndex(idx);
    }
    m_target->setMinimumWidth(118);
    m_target->setToolTip(QStringLiteral("识别语言与目标语言相同时，自动改用备用目标语言（设置 → 翻译）"));
    top->addWidget(m_target);
    top->addStretch(1);
    m_transShotBtn = new QPushButton(QStringLiteral("截图翻译"), page);
    m_transShotBtn->setToolTip(QStringLiteral("开始截图；框选后点击工具栏的翻译，原文与译文会显示在这里"));
    top->addWidget(m_transShotBtn);
    lay->addLayout(top);

    auto* srcHead = new QHBoxLayout;
    srcHead->setSpacing(8);
    srcHead->addWidget(UiStyle::section(QStringLiteral("原文（可修改）"), page));
    srcHead->addStretch(1);
    m_srcCount = UiStyle::muted(QStringLiteral("0 行 · 0 字"), page);
    srcHead->addWidget(m_srcCount);
    lay->addLayout(srcHead);

    m_src = new QPlainTextEdit(page);
    m_src->setPlaceholderText(QStringLiteral("输入或粘贴要翻译的文字；也可以点「截图翻译」…"));
    m_src->setTabChangesFocus(true);
    m_src->setMinimumHeight(84);
    QFont editFont = m_src->font();
    editFont.setPointSizeF(editFont.pointSizeF() + 0.5);
    m_src->setFont(editFont);
    lay->addWidget(m_src, 1);

    auto* mid = new QHBoxLayout;
    mid->setSpacing(8);
    m_translateBtn = UiStyle::primaryButton(QStringLiteral("翻译"), page);
    m_translateBtn->setToolTip(QStringLiteral("翻译原文（Ctrl+Enter）"));
    m_pasteBtn = new QPushButton(QStringLiteral("粘贴"), page);
    m_pasteBtn->setToolTip(QStringLiteral("把剪贴板中的文字填入原文并立即翻译"));
    auto* clearBtn = UiStyle::ghostButton(QStringLiteral("清空"), page);
    clearBtn->setToolTip(QStringLiteral("清空原文与译文"));
    mid->addWidget(m_translateBtn);
    mid->addWidget(m_pasteBtn);
    mid->addStretch(1);
    mid->addWidget(clearBtn);
    lay->addLayout(mid);

    auto* dstHead = new QHBoxLayout;
    dstHead->setSpacing(8);
    dstHead->addWidget(UiStyle::section(QStringLiteral("译文"), page));
    dstHead->addStretch(1);
    m_dstCount = UiStyle::muted(QStringLiteral("0 字"), page);
    dstHead->addWidget(m_dstCount);
    lay->addLayout(dstHead);

    m_dst = new QPlainTextEdit(page);
    m_dst->setReadOnly(true);
    m_dst->setPlaceholderText(QStringLiteral("翻译完成后，译文会显示在这里…"));
    m_dst->setMinimumHeight(84);
    m_dst->setFont(editFont);
    lay->addWidget(m_dst, 1);

    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(8);
    m_copySrcBtn = new QPushButton(QStringLiteral("复制原文"), page);
    m_copySrcBtn->setToolTip(QStringLiteral("复制原文到剪贴板"));
    m_copyDstBtn = new QPushButton(QStringLiteral("复制译文"), page);
    m_copyDstBtn->setToolTip(QStringLiteral("复制译文到剪贴板"));
    bottom->addWidget(m_copySrcBtn);
    bottom->addWidget(m_copyDstBtn);
    bottom->addStretch(1);
    lay->addLayout(bottom);

    connect(m_transShotBtn, &QPushButton::clicked, this, &DesktopSprite::screenshotRequested);
    connect(m_target, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_transBusy && !m_src->toPlainText().trimmed().isEmpty())
            startTranslate();
    });
    connect(m_src, &QPlainTextEdit::textChanged, this, [this] {
        if (!m_settingText)
            m_ocrLang.clear();
        updateTranslateCounts();
    });
    connect(m_translateBtn, &QPushButton::clicked, this, &DesktopSprite::startTranslate);
    connect(m_pasteBtn, &QPushButton::clicked, this, &DesktopSprite::pasteClipboard);
    connect(clearBtn, &QPushButton::clicked, this, &DesktopSprite::clearTranslate);
    connect(m_copySrcBtn, &QPushButton::clicked, this, &DesktopSprite::copyOriginal);
    connect(m_copyDstBtn, &QPushButton::clicked, this, &DesktopSprite::copyTranslated);
    return page;
}

// ================================================================ 位置与显示

void DesktopSprite::placeDefault()
{
    QScreen* sc = QGuiApplication::primaryScreen();
    if (!sc) {
        move(40, 40);
        return;
    }
    const QRect avail = sc->availableGeometry();
    move(avail.x() + avail.width() - width() - 16,
         avail.y() + avail.height() - height() - 18);
}

void DesktopSprite::ensureOnScreen()
{
    QScreen* sc = QGuiApplication::screenAt(geometry().center());
    if (!sc)
        sc = QGuiApplication::primaryScreen();
    if (!sc)
        return;
    const QRect avail = sc->availableGeometry();
    const QPoint cur = frameGeometry().topLeft();
    const int x = qBound(avail.left(), cur.x(), avail.right() - width() + 1);
    const int y = qBound(avail.top(), cur.y(), avail.bottom() - height() + 1);
    if (QPoint(x, y) != cur)
        move(x, y);
}

void DesktopSprite::positionPanel()
{
    if (!m_panel)
        return;
    QScreen* sc = QGuiApplication::screenAt(geometry().center());
    if (!sc)
        sc = QGuiApplication::primaryScreen();
    const QRect avail = sc ? sc->availableGeometry() : QRect(0, 0, 1920, 1080);
    QPoint pos = frameGeometry().topLeft() + m_panelOffset;
    pos.setX(qBound(avail.left() + 6, pos.x(), avail.right() - m_panel->width() - 5));
    pos.setY(qBound(avail.top() + 6, pos.y(), avail.bottom() - m_panel->height() - 5));
    m_panel->move(pos);
}

void DesktopSprite::showSprite()
{
    ensureOnScreen();
    show();
    raise();
    update();
}

void DesktopSprite::openPanel()
{
    if (!m_panel)
        return;
    if (!m_panelOpen) {
        // 默认贴在小精灵左侧，底部与小精灵大致对齐
        m_panelOffset = QPoint(-m_panel->width() - 6, height() - m_panel->height() + 4);
    }
    m_panelOpen = true;
    positionPanel();
    m_panel->show();
    m_panel->raise();
    m_panel->activateWindow();
    update();
}

void DesktopSprite::collapsePanel()
{
    if (m_panel)
        m_panel->hide();
    m_panelOpen = false;
    update();
}

bool DesktopSprite::isPanelOpen() const
{
    return m_panelOpen && m_panel && m_panel->isVisible();
}

void DesktopSprite::setPanelOpen(bool open)
{
    if (open)
        openPanel();
    else
        collapsePanel();
}

void DesktopSprite::showMode(Mode mode)
{
    if (!m_stack)
        return;
    const bool ocr = (mode == Mode::Ocr);
    m_stack->setCurrentIndex(ocr ? 0 : 1);
    m_ocrTabBtn->setChecked(ocr);
    m_transTabBtn->setChecked(!ocr);
    if (!ocr && m_src && m_src->toPlainText().trimmed().isEmpty())
        m_src->setFocus(Qt::OtherFocusReason);
}

// ================================================================ 设置同步

void DesktopSprite::recreateTranslator()
{
    if (m_translator) {
        m_translator->disconnect(this);
        m_translator->deleteLater();
        m_translator = nullptr;
    }
    if (!m_settings)
        return;
    m_translator = new Translator(m_settings->translator, m_settings->deeplKey,
                                  m_settings->baiduAppId, m_settings->baiduKey,
                                  m_settings->localModelPath, m_settings->localThreads, this);
    m_translator->setProxy(m_settings->proxyMode, m_settings->proxyHost, m_settings->proxyPort);

    connect(m_translator, &Translator::translated, this,
            [this](const QString& src, const QString& text) {
                m_transBusy = false;
                m_dst->setPlainText(text);
                updateTranslateCounts();
                updateBusyUi();
                QString dst = m_target->currentData().toString();
                if (Translator::normalizeLang(src) == Translator::normalizeLang(dst))
                    dst = m_settings->fallbackLang;
                setStatus(QStringLiteral("已翻译：%1 → %2 · 引擎：%3 · 译文 %4 字")
                              .arg(Translator::langDisplayName(src),
                                   Translator::langDisplayName(dst),
                                   Translator::displayName(m_settings->translator))
                              .arg(text.size()));
            });
    connect(m_translator, &Translator::failed, this, [this](const QString& err) {
        m_transBusy = false;
        updateBusyUi();
        setStatus(QStringLiteral("翻译失败：%1").arg(err), true);
    });
}

void DesktopSprite::refreshSettings()
{
    if (!m_settings || !m_panel)
        return;
    recreateTranslator();
    m_transBusy = false;
    {
        const QSignalBlocker blocker(m_target);
        if (const int idx = m_target->findData(m_settings->targetLang); idx >= 0)
            m_target->setCurrentIndex(idx);
    }
    if (OcrEngine::accuracyTip().isEmpty()) {
        m_modelBadge->setText(OcrEngine::modelDisplayName());
        m_modelBadge->setToolTip(QStringLiteral("当前 OCR 模型等级；可在「设置 → OCR」切换 Tiny / Small / Medium"));
    } else {
        m_modelBadge->setText(QStringLiteral("模型缺失"));
        m_modelBadge->setToolTip(OcrEngine::accuracyTip());
    }
    m_translateBtn->setToolTip(QStringLiteral("翻译原文（Ctrl+Enter）· 当前引擎：%1")
                                   .arg(Translator::displayName(m_settings->translator)));
    updateBusyUi();
}

// ================================================================ OCR

void DesktopSprite::recognizeClipboard()
{
    openPanel();
    showMode(Mode::Ocr);
    const QImage img = imageFromClipboard();
    if (img.isNull()) {
        setStatus(QStringLiteral("剪贴板中没有图片：先截图或复制一张图片，再点「识别剪贴板」"), true);
        return;
    }
    recognizeImage(img, false);
}

void DesktopSprite::recognizeImage(const QImage& image, bool thenTranslate)
{
    if (image.isNull())
        return;
    ++m_ocrSeq;
    m_ocrBusy = true;
    m_ocrLang.clear();

    openPanel();
    showMode(thenTranslate ? Mode::Translate : Mode::Ocr);
    if (thenTranslate) {
        m_settingText = true;
        m_src->clear();
        m_settingText = false;
        m_dst->clear();
        updateTranslateCounts();
    } else {
        m_ocrText->clear();
    }
    updateBusyUi();
    setStatus(QStringLiteral("正在识别文字（%1）…").arg(OcrEngine::modelDisplayName()));

    const int seq = m_ocrSeq;
    auto* watcher = new QFutureWatcher<OcrResult>(this);
    connect(watcher, &QFutureWatcher<OcrResult>::finished, this,
            [this, watcher, seq, thenTranslate] {
                watcher->deleteLater();
                if (seq != m_ocrSeq)
                    return; // 已有更新的一次识别请求
                m_ocrBusy = false;
                updateBusyUi();
                const OcrResult r = watcher->result();
                if (!r.ok) {
                    setStatus(QStringLiteral("OCR 失败：%1").arg(r.error), true);
                    return;
                }
                const QString text = r.joined();
                m_ocrLang = r.lang;
                const QString tip = OcrEngine::accuracyTip();
                m_status->setToolTip(tip);
                if (r.lines.isEmpty()) {
                    setStatus(QStringLiteral("没有识别到文字（识别语言：%1）").arg(r.lang));
                    return;
                }
                if (thenTranslate) {
                    m_settingText = true;
                    m_src->setPlainText(text);
                    m_settingText = false;
                    updateTranslateCounts();
                    startTranslate();
                } else {
                    m_ocrText->setPlainText(text);
                    setStatus(QStringLiteral("识别完成 · 语言：%1 · %2 行 · %3 字 · 模型：%4")
                                  .arg(r.lang)
                                  .arg(r.lines.size())
                                  .arg(text.size())
                                  .arg(OcrEngine::modelDisplayName()));
                }
            });
    watcher->setFuture(QtConcurrent::run(&OcrEngine::recognize, image));
}

void DesktopSprite::clearOcr()
{
    if (m_ocrBusy) {
        ++m_ocrSeq; // 丢弃正在进行的识别结果
        m_ocrBusy = false;
        updateBusyUi();
    }
    m_ocrText->clear();
    setStatus(QStringLiteral("已清空识别结果"));
}

void DesktopSprite::copyOcrText()
{
    const QString text = m_ocrText->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("没有可复制的文字"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(text);
    setStatus(QStringLiteral("已复制 %1 字到剪贴板").arg(text.size()));
}

void DesktopSprite::exportOcrText()
{
    const QString text = m_ocrText->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("没有可导出的文字"), true);
        return;
    }
    const QString name = QStringLiteral("OCR_%1.txt")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    QString err;
    const QString path = UiStyle::exportText(m_panel, text, name, &err);
    if (!path.isEmpty())
        setStatus(QStringLiteral("已导出到：%1").arg(QDir::toNativeSeparators(path)));
    else if (!err.isEmpty())
        setStatus(QStringLiteral("导出失败：%1").arg(err), true);
}

// ================================================================ 翻译

void DesktopSprite::startTranslate()
{
    if (!m_panel || !m_translator)
        return;
    if (m_transBusy) {
        setStatus(QStringLiteral("正在翻译中，请稍候…"));
        return;
    }
    const QString text = m_src->toPlainText().trimmed();
    if (text.isEmpty()) {
        setStatus(QStringLiteral("请输入或粘贴要翻译的文字，也可以点「截图翻译」"), true);
        return;
    }
    if (text.size() > kMaxTranslateChars) {
        setStatus(QStringLiteral("文字过长（%1 字），单次翻译请控制在 %2 字以内")
                      .arg(text.size())
                      .arg(kMaxTranslateChars),
                  true);
        return;
    }
    QString target = m_target->currentData().toString();
    if (!m_ocrLang.isEmpty()
        && Translator::normalizeLang(m_ocrLang) == Translator::normalizeLang(target)) {
        target = m_settings->fallbackLang;
    }
    m_dst->clear();
    m_transBusy = true;
    updateBusyUi();
    setStatus(QStringLiteral("翻译中（引擎：%1）…")
                  .arg(Translator::displayName(m_settings->translator)));
    m_translator->translate(text, m_ocrLang, target, m_settings->fallbackLang);
}

void DesktopSprite::pasteClipboard()
{
    if (m_transBusy) {
        setStatus(QStringLiteral("正在翻译中，请稍候…"));
        return;
    }
    const QString text = QGuiApplication::clipboard()->text();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("剪贴板中没有文字"), true);
        return;
    }
    showMode(Mode::Translate);
    m_src->setPlainText(text);
    m_ocrLang.clear(); // 手动粘贴的文字按自动检测处理
    m_src->moveCursor(QTextCursor::End);
    startTranslate();
}

void DesktopSprite::clearTranslate()
{
    if (!m_src || !m_dst)
        return;
    // 若旧翻译请求仍在进行，先取消，避免返回后覆盖已清空的译文区
    if (m_transBusy) {
        if (m_translator)
            m_translator->cancel();
        m_transBusy = false;
        updateBusyUi();
    }
    m_src->clear();
    m_dst->clear();
    m_ocrLang.clear();
    updateTranslateCounts();
    setStatus(QStringLiteral("已清空原文与译文"));
}

void DesktopSprite::copyOriginal()
{
    const QString text = m_src->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("原文为空"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(text);
    setStatus(QStringLiteral("原文已复制到剪贴板（%1 字）").arg(text.size()));
}

void DesktopSprite::copyTranslated()
{
    const QString text = m_dst->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("还没有译文可复制"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(text);
    setStatus(QStringLiteral("译文已复制到剪贴板（%1 字）").arg(text.size()));
}

// ================================================================ 状态刷新

void DesktopSprite::updateOcrStats()
{
    if (!m_ocrText)
        return;
    const QString t = m_ocrText->toPlainText();
    const bool has = !t.trimmed().isEmpty();
    m_ocrCount->setText(lineCharStats(t));
    m_ocrCopyBtn->setEnabled(has);
    m_ocrExportBtn->setEnabled(has);
}

void DesktopSprite::updateTranslateCounts()
{
    if (!m_src || !m_dst)
        return;
    const QString src = m_src->toPlainText();
    const QString dst = m_dst->toPlainText();
    m_srcCount->setText(lineCharStats(src));
    m_dstCount->setText(charStats(dst));
    m_copySrcBtn->setEnabled(!src.trimmed().isEmpty());
    m_copyDstBtn->setEnabled(!dst.trimmed().isEmpty());
}

void DesktopSprite::updateBusyUi()
{
    if (!m_panel)
        return;
    if (m_translateBtn) {
        m_translateBtn->setEnabled(!m_transBusy);
        m_translateBtn->setText(m_transBusy ? QStringLiteral("翻译中…") : QStringLiteral("翻译"));
    }
    if (m_pasteBtn)
        m_pasteBtn->setEnabled(!m_transBusy);
    if (m_ocrShotBtn)
        m_ocrShotBtn->setEnabled(!m_ocrBusy);
    if (m_transShotBtn)
        m_transShotBtn->setEnabled(!m_ocrBusy);
    if (m_ocrTabBtn)
        m_ocrTabBtn->setText(m_ocrBusy ? QStringLiteral("OCR 识别中…") : QStringLiteral("OCR 文字提取"));
}

void DesktopSprite::setStatus(const QString& text, bool error)
{
    UiStyle::setStatus(m_status, text, error);
}

// ================================================================ 外观与交互

void DesktopSprite::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // 识别时停止上下漂浮，保持专注；其余时间轻轻浮动
    const qreal phase = m_frames * 0.105;
    const qreal bob = m_ocrBusy ? 0.0 : std::sin(phase) * 1.6;
    p.translate(0, bob);

    // 底部柔和投影
    {
        QRadialGradient sh(QPointF(width() / 2.0, height() - 8), 31);
        sh.setColorAt(0.0, QColor(22, 52, 108, 80));
        sh.setColorAt(1.0, QColor(22, 52, 108, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(sh);
        p.drawEllipse(QPointF(width() / 2.0, height() - 9), 31, 7);
    }

    // 悬停 / 小窗展开时的高亮光环
    if (m_hover || m_panelOpen) {
        p.setPen(QPen(QColor(45, 136, 255, m_panelOpen ? 105 : 70), 2.4));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(13, 12, 78, 80), 30, 30);
    }

    // 两侧小耳
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x1F, 0x70, 0xE6));
    p.drawRoundedRect(QRectF(10, 42, 10, 21), 5, 5);
    p.drawRoundedRect(QRectF(84, 42, 10, 21), 5, 5);

    // 头顶天线
    p.setPen(QPen(QColor(0x2D, 0x88, 0xFF), 3.2, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(52, 18), QPointF(52, 9));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0xFF, 0xD3, 0x66));
    p.drawEllipse(QPointF(52, 7), 5.2, 5.2);
    p.setBrush(QColor(255, 255, 255, 180));
    p.drawEllipse(QPointF(50.5, 5.4), 1.6, 1.6);

    // 身体（蓝白渐变圆角造型）
    const QRectF body(17, 16, 70, 72);
    QLinearGradient bg(body.topLeft(), body.bottomRight());
    bg.setColorAt(0.0, QColor(0x6B, 0xB6, 0xFF));
    bg.setColorAt(0.55, QColor(0x33, 0x8E, 0xFF));
    bg.setColorAt(1.0, QColor(0x1E, 0x6D, 0xE6));
    p.setBrush(bg);
    p.setPen(QPen(QColor(255, 255, 255, 205), 1.6));
    p.drawRoundedRect(body, 25, 25);

    // 机身左上角高光
    QLinearGradient gloss(24, 18, 46, 54);
    gloss.setColorAt(0.0, QColor(255, 255, 255, 110));
    gloss.setColorAt(1.0, QColor(255, 255, 255, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(gloss);
    p.drawRoundedRect(QRectF(24, 19, 30, 26), 13, 13);

    // 面罩
    const QRectF visor(27, 29, 50, 39);
    QLinearGradient vg(visor.topLeft(), visor.bottomLeft());
    vg.setColorAt(0.0, QColor(0x12, 0x21, 0x3A));
    vg.setColorAt(1.0, QColor(0x1C, 0x33, 0x58));
    p.setBrush(vg);
    p.setPen(QPen(QColor(255, 255, 255, 65), 1.3));
    p.drawRoundedRect(visor, 15, 15);

    // 眼睛：识别中来回扫描，平时偶尔眨眼
    p.setPen(Qt::NoPen);
    if (m_ocrBusy) {
        const qreal scan = std::sin(m_frames * 0.28) * 3.4;
        const QColor eye(0x9C, 0xE8, 0xFF);
        p.setBrush(eye);
        p.drawRoundedRect(QRectF(38.5 + scan, 44.5, 9, 4.2), 2.1, 2.1);
        p.drawRoundedRect(QRectF(56.5 + scan, 44.5, 9, 4.2), 2.1, 2.1);
        p.setBrush(QColor(255, 255, 255, 190));
        p.drawEllipse(QPointF(34 + scan, 46.6), 1.5, 1.5);
        p.drawEllipse(QPointF(68 + scan, 46.6), 1.5, 1.5);
    } else {
        const bool blinking = (m_frames % 92) >= 89;
        const qreal eyeH = blinking ? 1.6 : 11.0;
        for (int i = 0; i < 2; ++i) {
            const qreal cx = i == 0 ? 43.0 : 61.0;
            QLinearGradient eg(cx, 45.0 - eyeH / 2, cx, 45.0 + eyeH / 2);
            eg.setColorAt(0.0, QColor(0xE8, 0xFA, 0xFF));
            eg.setColorAt(1.0, QColor(0x8F, 0xE2, 0xFF));
            p.setBrush(eg);
            p.drawRoundedRect(QRectF(cx - 3.6, 45.0 - eyeH / 2, 7.2, eyeH), 3.4, 3.4);
            if (!blinking) {
                p.setBrush(QColor(255, 255, 255, 215));
                p.drawEllipse(QPointF(cx - 1.1, 42.6), 1.5, 1.5);
            }
        }
    }

    // 腮红
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0xFF, 0x8F, 0xB6, 115));
    p.drawEllipse(QPointF(33.4, 59.5), 3.4, 2.1);
    p.drawEllipse(QPointF(70.6, 59.5), 3.4, 2.1);

    // 微笑
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0xC3, 0xE7, 0xFF), 1.8, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(QRectF(46, 53, 12, 8), 200 * 16, 140 * 16);

    // 胸前小徽章（白色小相机，呼应 SnapTrans）
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 255, 255, 230));
    p.drawRoundedRect(QRectF(43, 72, 18, 10), 3.5, 3.5);
    p.setBrush(QColor(0x2D, 0x88, 0xFF));
    p.drawEllipse(QPointF(52, 77), 2.5, 2.5);
    p.setBrush(QColor(255, 255, 255, 230));
    p.drawEllipse(QPointF(52, 77), 0.9, 0.9);
}

void DesktopSprite::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) {
        m_pressed = true;
        m_dragging = false;
        m_pressGlobal = e->globalPosition().toPoint();
        m_dragOffset = m_pressGlobal - frameGeometry().topLeft();
        e->accept();
        return;
    }
    QWidget::mousePressEvent(e);
}

void DesktopSprite::mouseMoveEvent(QMouseEvent* e)
{
    if (m_pressed && (e->buttons() & Qt::LeftButton)) {
        const QPoint g = e->globalPosition().toPoint();
        if (!m_dragging && (g - m_pressGlobal).manhattanLength() >= 5)
            m_dragging = true;
        if (m_dragging) {
            move(g - m_dragOffset);
            if (m_panel && m_panel->isVisible())
                positionPanel();
        }
        e->accept();
        return;
    }
    QWidget::mouseMoveEvent(e);
}

void DesktopSprite::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton && m_pressed) {
        const bool wasDrag = m_dragging;
        m_pressed = false;
        m_dragging = false;
        if (wasDrag) {
            ensureOnScreen();
        } else {
            setPanelOpen(!m_panelOpen);
        }
        e->accept();
        return;
    }
    QWidget::mouseReleaseEvent(e);
}

void DesktopSprite::contextMenuEvent(QContextMenuEvent* e)
{
    QMenu menu(this);
    QAction* shotAct = menu.addAction(QStringLiteral("截图"));
    connect(shotAct, &QAction::triggered, this, &DesktopSprite::screenshotRequested);
    QAction* ocrAct = menu.addAction(QStringLiteral("OCR 剪贴板图片"));
    connect(ocrAct, &QAction::triggered, this, &DesktopSprite::ocrClipboardRequested);
    QAction* textAct = menu.addAction(QStringLiteral("文字翻译窗口"));
    connect(textAct, &QAction::triggered, this, &DesktopSprite::textWindowRequested);
    menu.addSeparator();
    QAction* panelAct = menu.addAction(m_panelOpen ? QStringLiteral("收起精灵小窗")
                                                   : QStringLiteral("打开精灵小窗"));
    connect(panelAct, &QAction::triggered, this, [this] { setPanelOpen(!m_panelOpen); });
    QAction* hideAct = menu.addAction(QStringLiteral("隐藏桌面精灵"));
    connect(hideAct, &QAction::triggered, this, &DesktopSprite::hideRequested);
    menu.addSeparator();
    QAction* settingsAct = menu.addAction(QStringLiteral("设置…"));
    connect(settingsAct, &QAction::triggered, this, &DesktopSprite::settingsRequested);
    QAction* quitAct = menu.addAction(QStringLiteral("退出"));
    connect(quitAct, &QAction::triggered, this, &DesktopSprite::quitRequested);
    menu.exec(e->globalPos());
}

void DesktopSprite::enterEvent(QEnterEvent* e)
{
    m_hover = true;
    update();
    QWidget::enterEvent(e);
}

void DesktopSprite::leaveEvent(QEvent* e)
{
    m_hover = false;
    update();
    QWidget::leaveEvent(e);
}

void DesktopSprite::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape && m_panelOpen) {
        collapsePanel();
        return;
    }
    QWidget::keyPressEvent(e);
}
