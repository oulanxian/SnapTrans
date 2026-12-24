#include "ocrtoolwindow.h"

#include "ocr.h"
#include "vocabui.h"
#include "uistyle.h"

#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QImageReader>
#include <QScreen>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QShortcut>
#include <QSplitter>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace {
constexpr char kPreviewEmpty[] = "把图片拖到这里\n或点击「粘贴图片 / 打开图片」";
// B 浅色：预览空态 #F6F7F9 底 + 发丝虚线；拖入高亮浅蓝底 + 强调蓝虚线
QString previewEmptyStyle()
{
    return QStringLiteral(
        "QLabel{background:#F6F7F9;border:1px dashed #D3D9E4;"
        "border-radius:14px;color:#8A93A3;}");
}
QString previewDragStyle()
{
    return QStringLiteral(
        "QLabel{background:#E8F1FE;border:2px dashed #2F7CF6;"
        "border-radius:14px;color:#1F66D6;}");
}
constexpr int kPreviewMaxSide = 1600; // 预览降采样上限

bool looksLikeImageFile(const QString& path)
{
    static const QStringList exts = {QStringLiteral("png"), QStringLiteral("jpg"),
                                     QStringLiteral("jpeg"), QStringLiteral("bmp"),
                                     QStringLiteral("webp"), QStringLiteral("gif"),
                                     QStringLiteral("tif"), QStringLiteral("tiff")};
    return exts.contains(QFileInfo(path).suffix().toLower());
}
}

OcrToolWindow::OcrToolWindow(QWidget* parent)
    : QWidget(parent)
{
    setProperty("appWindow", true);
    setWindowTitle(QStringLiteral("SnapTrans · OCR 文字提取"));
    resize(1120, 740); // 预览与识别文本区加大：窗口同步放大
    setMinimumSize(820, 560);
    if (QScreen* sc = QGuiApplication::primaryScreen()) { // 小屏钳制
        const QRect avail = sc->availableGeometry();
        setMinimumSize(qMin(820, avail.width()), qMin(560, avail.height()));
        resize(qMin(1120, avail.width()), qMin(740, avail.height()));
    }
    setAcceptDrops(true);

    // ---------------- 无边框圆角外壳：标题栏承载标题/模型说明/徽标 ----------------
    auto* shell = new UiStyle::WindowShell(this, QStringLiteral("OCR 文字提取"));
    m_subtitle = UiStyle::subtitle(QString(), shell);
    shell->addHeaderWidget(m_subtitle);
    m_badge = UiStyle::badge(QString(), shell);
    shell->addHeaderWidget(m_badge);
    refreshModelInfo();

    auto* content = new QWidget(shell);
    content->setObjectName(QStringLiteral("windowContent"));
    shell->body()->addWidget(content);
    auto* root = new QVBoxLayout(content);
    root->setContentsMargins(16, 8, 16, 16);
    root->setSpacing(12);

    // ---------------- 工具栏 ----------------
    auto* barCard = UiStyle::card(content);
    auto* bar = new QHBoxLayout(barCard);
    bar->setContentsMargins(16, 8, 16, 8);
    bar->setSpacing(8);

    m_pasteBtn = UiStyle::primaryButton(QStringLiteral("粘贴图片  Ctrl+V"), barCard);
    m_pasteBtn->setToolTip(QStringLiteral("识别剪贴板中的图片（截图后可直接粘贴）"));
    m_openBtn = new QPushButton(QStringLiteral("打开图片…"), barCard);
    m_openBtn->setToolTip(QStringLiteral("选择本地图片文件进行 OCR（Ctrl+O）"));
    m_reOcrBtn = new QPushButton(QStringLiteral("重新识别"), barCard);
    m_reOcrBtn->setToolTip(QStringLiteral("对当前图片重新执行 OCR"));
    m_reOcrBtn->setEnabled(false);

    m_copyBtn = new QPushButton(QStringLiteral("复制文字"), barCard);
    m_copyBtn->setToolTip(QStringLiteral("把识别结果复制到剪贴板"));
    m_copyBtn->setEnabled(false);
    m_exportBtn = new QPushButton(QStringLiteral("导出 TXT…"), barCard);
    m_exportBtn->setToolTip(QStringLiteral("把识别结果保存为 UTF-8 文本文件（Ctrl+S）"));
    m_exportBtn->setEnabled(false);
    m_clearBtn = UiStyle::ghostButton(QStringLiteral("清空"), barCard);
    m_clearBtn->setToolTip(QStringLiteral("清空当前图片和识别结果"));

    m_pasteBtn->setIcon(UiStyle::lineIcon(QStringLiteral("clipboard"),
                                          Qt::white, 20));
    m_openBtn->setIcon(UiStyle::lineIcon(QStringLiteral("folder"),
                                         QColor(0x3D, 0x44, 0x52), 20));
    m_reOcrBtn->setIcon(UiStyle::lineIcon(QStringLiteral("refresh"),
                                          QColor(0x3D, 0x44, 0x52), 20));
    m_copyBtn->setIcon(UiStyle::lineIcon(QStringLiteral("copy"),
                                         QColor(0x3D, 0x44, 0x52), 20));
    m_exportBtn->setIcon(UiStyle::lineIcon(QStringLiteral("download"),
                                           QColor(0x3D, 0x44, 0x52), 20));
    for (QPushButton* b : {m_pasteBtn, m_openBtn, m_reOcrBtn, m_copyBtn,
                           m_exportBtn, m_clearBtn}) {
        b->setIconSize(QSize(16, 16));
        b->setMinimumHeight(40);
    }
    bar->addWidget(m_pasteBtn);
    bar->addWidget(m_openBtn);
    bar->addWidget(m_reOcrBtn);
    bar->addStretch(1);
    bar->addWidget(m_copyBtn);
    bar->addWidget(m_exportBtn);
    bar->addWidget(m_clearBtn);
    root->addWidget(barCard);

    // ---------------- 预览 + 结果 ----------------
    auto* split = new QSplitter(Qt::Horizontal, content);
    split->setChildrenCollapsible(false);
    split->setHandleWidth(12);

    auto* previewCard = UiStyle::card(split);
    auto* pl = new QVBoxLayout(previewCard);
    pl->setContentsMargins(16, 12, 16, 16);
    pl->setSpacing(8);
    auto* ph = new QHBoxLayout;
    ph->setSpacing(8);
    ph->addWidget(UiStyle::section(QStringLiteral("图片预览"), previewCard));
    ph->addStretch(1);
    m_sourceInfo = UiStyle::muted(QStringLiteral("尚未选择图片"), previewCard);
    ph->addWidget(m_sourceInfo);
    pl->addLayout(ph);

    m_preview = new QLabel(previewCard);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setMinimumWidth(320);
    m_preview->setMinimumHeight(280);
    m_preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_preview->setStyleSheet(previewEmptyStyle());
    m_preview->setText(QString::fromUtf8(kPreviewEmpty));
    pl->addWidget(m_preview, 1);

    auto* textCard = UiStyle::card(split);
    auto* tl = new QVBoxLayout(textCard);
    tl->setContentsMargins(16, 12, 16, 16);
    tl->setSpacing(8);
    auto* th = new QHBoxLayout;
    th->setSpacing(8);
    th->addWidget(UiStyle::section(QStringLiteral("识别结果"), textCard));
    th->addStretch(1);
    m_countLabel = UiStyle::muted(QStringLiteral("0 行 · 0 字"), textCard);
    th->addWidget(m_countLabel);
    tl->addLayout(th);

    m_text = new QPlainTextEdit(textCard);
    m_text->setPlaceholderText(QStringLiteral("识别出的文字会显示在这里，可直接编辑，然后复制或导出…"));
    m_text->setTabChangesFocus(true);
    QFont f = m_text->font();
    f.setPointSizeF(f.pointSizeF() + 1.0);
    m_text->setFont(f);
    tl->addWidget(m_text, 1);

    split->addWidget(previewCard);
    split->addWidget(textCard);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    split->setSizes({460, 620}); // 预览/文本区加宽
    root->addWidget(split, 1);

    // ---------------- 底部状态行 ----------------
    auto* foot = new QHBoxLayout;
    foot->setSpacing(8);
    m_status = new QLabel(content);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* keyHint = UiStyle::muted(QStringLiteral("Ctrl+O 打开图片 · Ctrl+S 导出文本"), content);
    foot->addWidget(m_status, 1);
    foot->addWidget(keyHint, 0, Qt::AlignRight | Qt::AlignVCenter);
    root->addLayout(foot);

    // ---------------- 信号 ----------------
    connect(m_pasteBtn, &QPushButton::clicked, this, &OcrToolWindow::recognizeClipboard);
    connect(m_openBtn, &QPushButton::clicked, this, &OcrToolWindow::openFileDialog);
    connect(m_reOcrBtn, &QPushButton::clicked, this, [this] { startOcr(); });
    connect(m_copyBtn, &QPushButton::clicked, this, &OcrToolWindow::copyText);
    connect(m_exportBtn, &QPushButton::clicked, this, &OcrToolWindow::exportText);
    connect(m_clearBtn, &QPushButton::clicked, this, &OcrToolWindow::clearAll);
    connect(m_text, &QPlainTextEdit::textChanged, this, &OcrToolWindow::updateStats);

    auto* scOpen = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_O), this);
    scOpen->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scOpen, &QShortcut::activated, this, &OcrToolWindow::openFileDialog);
    auto* scSave = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_S), this);
    scSave->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scSave, &QShortcut::activated, this, &OcrToolWindow::exportText);

    setStatus(QStringLiteral("粘贴图片（Ctrl+V）、打开图片或把图片拖入窗口即可开始识别"));
}

QImage OcrToolWindow::imageFromMime(const QMimeData* md)
{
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

void OcrToolWindow::recognizeClipboard()
{
    const QMimeData* md = QGuiApplication::clipboard()->mimeData();
    if (!md) {
        setStatus(QStringLiteral("剪贴板中没有图片：先截图或复制一张图片，也可点击「打开图片…」或把图片拖进本窗口"), true);
        return;
    }
    // 标签与实际加载来源一致：图片数据 →「剪贴板图片」；文件 URL → 真正加载成功的文件名
    if (md->hasImage()) {
        const QImage img = qvariant_cast<QImage>(md->imageData());
        if (!img.isNull()) {
            loadImage(img, QStringLiteral("剪贴板图片"));
            return;
        }
    }
    if (md->hasUrls()) {
        for (const QUrl& u : md->urls()) {
            const QString lf = u.toLocalFile();
            if (lf.isEmpty() || !QFileInfo(lf).isFile())
                continue;
            QImage img;
            if (img.load(lf)) {
                loadImage(img, QFileInfo(lf).fileName());
                return;
            }
        }
    }
    setStatus(QStringLiteral("剪贴板中没有图片：先截图或复制一张图片，也可点击「打开图片…」或把图片拖进本窗口"), true);
}

bool OcrToolWindow::loadImageFile(const QString& path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QImage img = reader.read();
    if (img.isNull()) {
        setStatus(QStringLiteral("无法打开图片：%1").arg(QDir::toNativeSeparators(path)), true);
        return false;
    }
    return loadImage(img, QFileInfo(path).fileName());
}

bool OcrToolWindow::loadImage(const QImage& image, const QString& sourceLabel)
{
    if (image.isNull()) {
        setStatus(QStringLiteral("图片为空，无法识别"), true);
        return false;
    }
    m_image = image;
    m_previewImage = (image.width() > kPreviewMaxSide || image.height() > kPreviewMaxSide)
                         ? image.scaled(kPreviewMaxSide, kPreviewMaxSide,
                                        Qt::KeepAspectRatio, Qt::FastTransformation)
                         : image;
    m_previewSize = QSize();
    m_sourceLabel = sourceLabel;
    m_sourceInfo->setText(QStringLiteral("%1 · %2×%3")
                              .arg(sourceLabel).arg(image.width()).arg(image.height()));
    m_reOcrBtn->setEnabled(true);
    m_text->clear(); // 同时会把复制/导出按钮置灰
    refreshPreview();
    startOcr(true); // 新图片 supersede 在途识别
    return true;
}

void OcrToolWindow::refreshModelInfo()
{
    const QString name = OcrEngine::modelDisplayName();
    if (m_subtitle)
        m_subtitle->setText(
            QStringLiteral("离线 %1 · 图片不上传 · 结果可编辑后复制或导出").arg(name));
    if (m_badge)
        m_badge->setText(QStringLiteral("本地离线 · %1").arg(name));
}

void OcrToolWindow::updateBusyUi()
{
    // OCR 并发入口禁用（清空仍可用，用于取消在途识别）
    if (m_pasteBtn)
        m_pasteBtn->setEnabled(!m_busy);
    if (m_openBtn)
        m_openBtn->setEnabled(!m_busy);
    if (m_reOcrBtn)
        m_reOcrBtn->setEnabled(!m_busy && !m_image.isNull());
}

void OcrToolWindow::startOcr(bool force)
{
    refreshModelInfo();
    if (m_image.isNull()) {
        setStatus(QStringLiteral("还没有图片：请粘贴（Ctrl+V）、打开或拖入一张图片"), true);
        return;
    }
    if (m_busy && !force) {
        setStatus(QStringLiteral("正在识别中，请稍候…"));
        return;
    }
    const int id = ++m_requestId;
    const QImage img = m_image;
    m_busy = true;
    updateBusyUi();
    setStatus(QStringLiteral("正在识别文字…（%1×%2 像素）").arg(img.width()).arg(img.height()));

    const qint64 startMs = QDateTime::currentMSecsSinceEpoch();
    auto* watcher = new QFutureWatcher<OcrResult>(this);
    connect(watcher, &QFutureWatcher<OcrResult>::finished, this, [this, watcher, id, startMs] {
        watcher->deleteLater();
        if (id != m_requestId)
            return; // 已清空或已有更新的识别请求，丢弃旧结果
        m_busy = false;
        updateBusyUi();
        const double secs = (QDateTime::currentMSecsSinceEpoch() - startMs) / 1000.0;
        const OcrResult r = watcher->result();
        if (!r.ok) {
            setStatus(QStringLiteral("OCR 失败：%1").arg(r.error), true);
            return;
        }
        const QString text = r.joined();
        m_text->setPlainText(text);
        UiStyle::fadeInWidget(m_text, 180); // 识别结果出现轻淡入
        const QString tip = OcrEngine::accuracyTip();
        if (r.lines.isEmpty()) {
            setStatus(QStringLiteral("没有识别到文字（语言：%1）。可尝试「重新识别」或换一张更清晰的图片。%2")
                          .arg(r.lang, tip.isEmpty() ? QString() : QStringLiteral("\n") + tip));
            return;
        }
        setStatus(QStringLiteral("识别完成 · 语言：%1 · %2 行 · %3 字 · 来源：%4 · 耗时 %5 秒%6")
                      .arg(r.lang).arg(r.lines.size()).arg(text.size()).arg(m_sourceLabel)
                      .arg(secs, 0, 'f', 1)
                      .arg(tip.isEmpty() ? QString() : QStringLiteral("\n") + tip));
    });
    watcher->setFuture(QtConcurrent::run(&OcrEngine::recognize, img));
}

void OcrToolWindow::openFileDialog()
{
    const QString startDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择要识别文字的图片"), startDir,
        QStringLiteral("图片文件 (*.png *.jpg *.jpeg *.bmp *.webp *.gif *.tif *.tiff);;所有文件 (*.*)"));
    if (!path.isEmpty())
        loadImageFile(path);
}

void OcrToolWindow::copyText()
{
    const QString t = m_text->toPlainText();
    if (t.trimmed().isEmpty()) {
        setStatus(QStringLiteral("没有可复制的文字"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(t);
    setStatus(QStringLiteral("已复制 %1 字到剪贴板").arg(t.size()));
    m_text->setFocus(Qt::OtherFocusReason);
}

void OcrToolWindow::exportText()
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

void OcrToolWindow::clearAll()
{
    ++m_requestId; // 使进行中的识别结果失效，清空后不被覆盖
    m_busy = false;
    m_image = QImage();
    m_previewImage = QImage();
    m_previewSize = QSize();
    m_sourceLabel.clear();
    m_sourceInfo->setText(QStringLiteral("尚未选择图片"));
    updateBusyUi();
    m_text->clear();
    refreshPreview();
    setStatus(QStringLiteral("已清空。粘贴图片（Ctrl+V）、打开图片或拖入图片即可开始识别"));
}

void OcrToolWindow::refreshPreview()
{
    if (!m_preview)
        return;
    if (m_image.isNull()) {
        m_preview->setPixmap(QPixmap());
        m_preview->setText(QString::fromUtf8(kPreviewEmpty));
        return;
    }
    const QSize avail = m_preview->contentsRect().size() - QSize(20, 20);
    if (avail.width() <= 0 || avail.height() <= 0 || avail == m_previewSize)
        return; // 尺寸未变不重复缩放（resize 高频触发时不卡）
    m_previewSize = avail;
    const QImage& src = m_previewImage.isNull() ? m_image : m_previewImage;
    const QPixmap pm = QPixmap::fromImage(src).scaled(avail, Qt::KeepAspectRatio,
                                                      Qt::SmoothTransformation);
    m_preview->setText(QString());
    m_preview->setPixmap(pm);
}

void OcrToolWindow::updateStats()
{
    const QString t = m_text->toPlainText();
    const bool has = !t.trimmed().isEmpty();
    m_copyBtn->setEnabled(has);
    m_exportBtn->setEnabled(has);
    const int lines = t.isEmpty() ? 0 : t.count(QLatin1Char('\n')) + 1;
    m_countLabel->setText(QStringLiteral("%1 行 · %2 字").arg(lines).arg(t.size()));
}

void OcrToolWindow::setStatus(const QString& text, bool error)
{
    UiStyle::setStatus(m_status, text, error);
}

void OcrToolWindow::dragEnterEvent(QDragEnterEvent* e)
{
    const QMimeData* md = e->mimeData();
    bool ok = md && md->hasImage();
    if (!ok && md && md->hasUrls()) {
        for (const QUrl& u : md->urls()) {
            const QString lf = u.toLocalFile();
            if (!lf.isEmpty() && QFileInfo(lf).isFile() && looksLikeImageFile(lf)) {
                ok = true;
                break;
            }
        }
    }
    if (ok) {
        e->acceptProposedAction();
        m_preview->setStyleSheet(previewDragStyle()); // 拖放视觉反馈
        setStatus(QStringLiteral("松开鼠标即可识别这张图片"));
    } else {
        e->ignore();
        setStatus(QStringLiteral("拖入的内容不是图片文件，无法识别"), true);
    }
}

void OcrToolWindow::dragLeaveEvent(QDragLeaveEvent* e)
{
    m_preview->setStyleSheet(previewEmptyStyle());
    QWidget::dragLeaveEvent(e);
}

void OcrToolWindow::dropEvent(QDropEvent* e)
{
    m_preview->setStyleSheet(previewEmptyStyle());
    const QMimeData* md = e->mimeData();
    if (!md)
        return;
    if (md->hasUrls()) {
        for (const QUrl& u : md->urls()) {
            const QString lf = u.toLocalFile();
            if (!lf.isEmpty() && QFileInfo(lf).isFile() && loadImageFile(lf)) {
                e->acceptProposedAction();
                return;
            }
        }
    }
    const QImage img = imageFromMime(md);
    if (!img.isNull()) {
        loadImage(img, QStringLiteral("拖入的图片"));
        e->acceptProposedAction();
        return;
    }
    e->ignore();
    setStatus(QStringLiteral("拖入的内容无法打开为图片，请换一张图片文件"), true);
}

void OcrToolWindow::keyPressEvent(QKeyEvent* e)
{
    if (e->matches(QKeySequence::Paste)) {
        const QMimeData* md = QGuiApplication::clipboard()->mimeData();
        // 焦点在结果编辑框且剪贴板有文字时，按普通文本粘贴处理，不整图替换
        const bool editingText = m_text && m_text->hasFocus();
        if (md && (md->hasImage() || md->hasUrls())
            && !(editingText && md->hasText() && !md->text().isEmpty())) {
            recognizeClipboard();
            e->accept();
            return;
        }
    }
    QWidget::keyPressEvent(e);
}

void OcrToolWindow::resizeEvent(QResizeEvent* e)
{
    QWidget::resizeEvent(e);
    refreshPreview();
}

void OcrToolWindow::setVocabStore(VocabStore* store, const AppSettings* settings)
{
    installDictionaryLookup(m_text, settings, store);
}
