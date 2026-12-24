#include "resultpanel.h"

#include "glossary.h"
#include "ocr.h"
#include "ocrlayout.h"
#include "translator.h"
#include "vocabui.h"
#include "uistyle.h"

#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QStandardPaths>
#include <QShortcut>
#include <QSplitter>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <functional>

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

// 带正确扩展名/过滤器的文本导出（UiStyle::exportText 写死 .txt，
// Markdown/CSV 需自备）；返回保存路径，取消返回空串且 error 为空
QString exportAs(QWidget* parent, const QString& content, const QString& suggestedName,
                 const QString& filter, const QString& suffix, QString* error,
                 bool utf8Bom = false)
{
    if (error)
        error->clear();
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    QString path = QFileDialog::getSaveFileName(
        parent, QStringLiteral("导出文件"), QDir(dir).filePath(suggestedName), filter);
    if (path.isEmpty())
        return {}; // 用户取消
    if (QFileInfo(path).suffix().isEmpty())
        path += suffix;
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = QStringLiteral("无法写入 %1").arg(QDir::toNativeSeparators(path));
        return {};
    }
    QByteArray data = content.toUtf8();
    if (utf8Bom) // Excel 打开中文 CSV 需要 BOM 才能正确识别 UTF-8
        data.prepend("\xEF\xBB\xBF");
    if (f.write(data) != data.size() || !f.commit()) {
        if (error)
            *error = QStringLiteral("写入失败：%1").arg(QDir::toNativeSeparators(path));
        return {};
    }
    return path;
}

enum class ExportKind { Txt, Markdown, Coordinate, TableMarkdown, Csv };

// 给导出按钮挂五种格式的菜单（每次展开时按当前数据重建启用状态）：
// TXT 用编辑框当前文本；其余四种基于 OCR 识别框，无框数据时禁用并注明原因。
void attachExportMenu(QPushButton* btn, QWidget* owner,
                      std::function<QList<OcrLine>()> linesFn,
                      std::function<QString()> txtFn,
                      std::function<void(const QString&, bool)> statusFn)
{
    auto* menu = new QMenu(btn);
    btn->setMenu(menu);
    QObject::connect(menu, &QMenu::aboutToShow, menu,
                     [menu, owner, linesFn, txtFn, statusFn] {
        menu->clear();
        const QList<OcrLine> lines = linesFn();
        const bool hasBoxes = !lines.isEmpty();
        const QString stamp = QDateTime::currentDateTime().toString(
            QStringLiteral("yyyyMMdd_HHmmss"));
        struct Item {
            ExportKind kind;
            QString label;
            bool needsBoxes;
        };
        const Item items[] = {
            {ExportKind::Txt, QStringLiteral("纯文本 TXT（编辑框当前文本）"), false},
            {ExportKind::Markdown, QStringLiteral("Markdown 版式（按行/段落还原）"), true},
            {ExportKind::Coordinate, QStringLiteral("带坐标文本（TSV：x/y/宽/高/文字）"), true},
            {ExportKind::TableMarkdown, QStringLiteral("表格 Markdown（行列聚类）"), true},
            {ExportKind::Csv, QStringLiteral("表格 CSV（Excel 可打开）"), true},
        };
        for (const Item& item : items) {
            QAction* act = menu->addAction(item.label);
            const bool enabled = item.needsBoxes ? hasBoxes
                                                 : !txtFn().trimmed().isEmpty();
            act->setEnabled(enabled);
            if (!enabled && item.needsBoxes)
                act->setToolTip(QStringLiteral(
                    "无识别框数据：需先完成 OCR 且识别到文字"));
            const ExportKind kind = item.kind;
            QObject::connect(act, &QAction::triggered, owner,
                             [owner, lines, txtFn, statusFn, stamp, kind] {
                QString content, name, filter, suffix;
                bool bom = false;
                QString note;
                switch (kind) {
                case ExportKind::Txt:
                    content = txtFn();
                    name = QStringLiteral("OCR_%1.txt").arg(stamp);
                    filter = QStringLiteral("文本文件 (*.txt);;所有文件 (*)");
                    suffix = QStringLiteral(".txt");
                    break;
                case ExportKind::Markdown:
                    content = OcrLayout::toMarkdown(lines);
                    name = QStringLiteral("OCR_%1.md").arg(stamp);
                    filter = QStringLiteral("Markdown (*.md);;所有文件 (*)");
                    suffix = QStringLiteral(".md");
                    break;
                case ExportKind::Coordinate:
                    content = OcrLayout::toCoordinateText(lines);
                    name = QStringLiteral("OCR_%1_coords.txt").arg(stamp);
                    filter = QStringLiteral("文本文件 (*.txt);;所有文件 (*)");
                    suffix = QStringLiteral(".txt");
                    break;
                case ExportKind::TableMarkdown:
                    content = OcrLayout::toMarkdownTable(lines);
                    name = QStringLiteral("OCR_%1_table.md").arg(stamp);
                    filter = QStringLiteral("Markdown (*.md);;所有文件 (*)");
                    suffix = QStringLiteral(".md");
                    if (!OcrLayout::looksLikeTable(lines))
                        note = QStringLiteral(
                            "（未检出明显表格结构，已按行列聚类导出）");
                    break;
                case ExportKind::Csv:
                    content = OcrLayout::toCsv(lines);
                    name = QStringLiteral("OCR_%1.csv").arg(stamp);
                    filter = QStringLiteral("CSV (*.csv);;所有文件 (*)");
                    suffix = QStringLiteral(".csv");
                    bom = true;
                    if (!OcrLayout::looksLikeTable(lines))
                        note = QStringLiteral(
                            "（未检出明显表格结构，已按行列聚类导出）");
                    break;
                }
                if (content.trimmed().isEmpty()) {
                    statusFn(QStringLiteral("没有可导出的内容"), true);
                    return;
                }
                QString err;
                const QString path = exportAs(owner, content, name, filter,
                                              suffix, &err, bom);
                if (!path.isEmpty())
                    statusFn(QStringLiteral("已导出到：%1%2")
                                 .arg(QDir::toNativeSeparators(path), note),
                             false);
                else if (!err.isEmpty())
                    statusFn(QStringLiteral("导出失败：%1").arg(err), true);
            });
        }
        menu->addSeparator();
        QAction* hint = menu->addAction(
            hasBoxes ? QStringLiteral("版式/表格导出基于识别框原文，不含手动编辑")
                     : QStringLiteral("无识别框数据：版式/表格导出需先完成 OCR 且识别到文字"));
        hint->setEnabled(false);
    });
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
    resize(680, 640); // 输出框加大：窗口同步放大不挤压按钮/状态行
    setMinimumSize(540, 460);

    // ---------------- 统一无边框外壳：标题 / 模型说明 / 徽标进标题栏 ----------------
    auto* shell = new UiStyle::WindowShell(
        this, QStringLiteral("OCR 识别结果"),
        QStringLiteral("%1 · 识别出的文字可直接编辑后复制或导出")
            .arg(OcrEngine::modelDisplayName()),
        false);
    shell->addHeaderWidget(UiStyle::badge(QStringLiteral("OCR · 本地离线"), shell));

    auto* content = new QWidget(shell);
    content->setObjectName(QStringLiteral("windowContent"));
    shell->body()->addWidget(content);
    auto* root = new QVBoxLayout(content);
    root->setContentsMargins(16, 8, 16, 16);
    root->setSpacing(12);

    // ---------------- 文字区 ----------------
    auto* card = UiStyle::card(content);
    auto* cl = new QVBoxLayout(card);
    cl->setContentsMargins(16, 12, 16, 16);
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
    m_copyBtn = UiStyle::primaryButton(QStringLiteral("复制文字"), content);
    m_copyBtn->setIcon(UiStyle::lineIcon(QStringLiteral("copy"), Qt::white, 20));
    m_copyBtn->setIconSize(QSize(16, 16));
    m_copyBtn->setMinimumHeight(40);
    m_copyBtn->setToolTip(QStringLiteral("把识别结果复制到剪贴板"));
    m_copyBtn->setEnabled(false);
    m_exportBtn = new QPushButton(QStringLiteral("导出…"), content);
    m_exportBtn->setIcon(UiStyle::lineIcon(QStringLiteral("download"),
                                           QColor(0x3D, 0x44, 0x52), 20));
    m_exportBtn->setIconSize(QSize(16, 16));
    m_exportBtn->setMinimumHeight(40);
    m_exportBtn->setToolTip(QStringLiteral(
        "导出 TXT / Markdown 版式 / 带坐标文本 / 表格 Markdown / 表格 CSV"
        "（Ctrl+S 直接导出 TXT）"));
    // 按钮恒可用：无数据时菜单内逐项禁用并说明原因
    auto* closeBtn = UiStyle::ghostButton(QStringLiteral("关闭"), content);
    closeBtn->setMinimumHeight(40);
    btnRow->addWidget(m_copyBtn);
    btnRow->addWidget(m_exportBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(closeBtn);
    root->addLayout(btnRow);

    // ---------------- 状态行 ----------------
    m_status = new QLabel(content);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_status);
    placeOnScreen(this, atGlobal);

    // ---------------- 信号 ----------------
    connect(m_copyBtn, &QPushButton::clicked, this, &OcrResultPanel::copyText);
    attachExportMenu(m_exportBtn, this,
                     [this] { return m_lines; },
                     [this] { return m_text->toPlainText(); },
                     [this](const QString& s, bool err) { setStatus(s, err); });
    connect(closeBtn, &QPushButton::clicked, this, &QWidget::close);
    connect(m_text, &QPlainTextEdit::textChanged, this, [this] {
        if (m_busy)
            m_userEdited = true; // 识别中手动编辑/清空，结果回来不覆盖
        const QString t = m_text->toPlainText();
        m_copyBtn->setEnabled(!t.trimmed().isEmpty());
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
        m_lines = r.lines; // 版式/表格导出数据源（即使用户已编辑文本也保留）
        if (m_userEdited) {
            setStatus(QStringLiteral("识别完成，但你已编辑文本，未覆盖你的修改"));
            return;
        }
        m_text->setPlainText(r.joined());
        UiStyle::fadeInWidget(m_text, 180); // 识别结果出现轻淡入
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
    resize(720, 720); // 原文/译文框加大
    setMinimumSize(580, 520);

    // ---------------- 统一无边框外壳：标题 / 说明 / 引擎徽标进标题栏 ----------------
    auto* shell = new UiStyle::WindowShell(
        this, QStringLiteral("截图翻译"),
        QStringLiteral("识别图片中的文字并翻译 · 可先修改原文再重新翻译"), false);
    shell->addHeaderWidget(UiStyle::badge(
        QStringLiteral("引擎 · %1").arg(Translator::displayName(m_settings.translator)),
        shell));

    auto* content = new QWidget(shell);
    content->setObjectName(QStringLiteral("windowContent"));
    shell->body()->addWidget(content);
    auto* root = new QVBoxLayout(content);
    root->setContentsMargins(16, 8, 16, 16);
    root->setSpacing(12);

    // ---------------- 控制条：目标语言 + 重新翻译 ----------------
    auto* ctrlCard = UiStyle::card(content);
    auto* ctrl = new QHBoxLayout(ctrlCard);
    ctrl->setContentsMargins(16, 8, 16, 8);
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
    auto* split = new QSplitter(Qt::Vertical, content);
    split->setChildrenCollapsible(false);
    split->setHandleWidth(12);

    auto* srcCard = UiStyle::card(split);
    auto* srcLay = new QVBoxLayout(srcCard);
    srcLay->setContentsMargins(16, 12, 16, 16);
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
    dstLay->setContentsMargins(16, 12, 16, 16);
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
    split->setSizes({240, 320}); // 原文/译文可视行数加大
    root->addWidget(split, 1);

    // ---------------- 按钮行 ----------------
    auto* btnRow = new QHBoxLayout;
    btnRow->setSpacing(8);
    m_copyOrigBtn = new QPushButton(QStringLiteral("复制原文"), content);
    m_copyOrigBtn->setEnabled(false);
    m_copyTransBtn = UiStyle::primaryButton(QStringLiteral("复制译文"), content);
    m_copyTransBtn->setIcon(UiStyle::lineIcon(QStringLiteral("copy"), Qt::white, 20));
    m_copyTransBtn->setIconSize(QSize(16, 16));
    m_copyTransBtn->setEnabled(false);
    m_exportBtn = new QPushButton(QStringLiteral("导出原文…"), content);
    m_exportBtn->setIcon(UiStyle::lineIcon(QStringLiteral("download"),
                                           QColor(0x3D, 0x44, 0x52), 20));
    m_exportBtn->setIconSize(QSize(16, 16));
    m_exportBtn->setToolTip(QStringLiteral(
        "把识别原文导出为 TXT / Markdown 版式 / 带坐标文本 / 表格 Markdown / 表格 CSV"));
    auto* closeBtn = UiStyle::ghostButton(QStringLiteral("关闭"), content);
    for (QPushButton* b : {m_copyOrigBtn, m_copyTransBtn, m_exportBtn, closeBtn})
        b->setMinimumHeight(40);
    btnRow->addWidget(m_copyOrigBtn);
    btnRow->addWidget(m_copyTransBtn);
    btnRow->addWidget(m_exportBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(closeBtn);
    root->addLayout(btnRow);

    // ---------------- 状态行 ----------------
    m_status = new QLabel(content);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_status);
    setStatus(QStringLiteral("正在识别文字…"));
    placeOnScreen(this, atGlobal);

    // ---------------- 信号 ----------------
    connect(m_reBtn, &QPushButton::clicked, this, &TranslateResultPanel::retranslate);
    connect(m_copyOrigBtn, &QPushButton::clicked, this, &TranslateResultPanel::copyOriginal);
    connect(m_copyTransBtn, &QPushButton::clicked, this, &TranslateResultPanel::copyTranslated);
    attachExportMenu(m_exportBtn, this,
                     [this] { return m_lines; },
                     [this] { return m_orig->toPlainText(); },
                     [this](const QString& s, bool err) { setStatus(s, err); });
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

    m_translator = new Translator(m_settings.translator, m_settings.aiProtocol,
                                  m_settings.aiBaseUrl, m_settings.aiApiKey,
                                  m_settings.aiModel, m_settings.localModelPath,
                                  m_settings.localThreads, this);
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
                const QString fixed = Glossary::fixTranslated(
                    text, m_settings.glossaryEnabled);
                m_trans->setPlainText(fixed);
                UiStyle::fadeInWidget(m_trans, 180); // 译文出现轻淡入
                m_dstCount->setText(QStringLiteral("%1 字").arg(fixed.size()));
                m_copyTransBtn->setEnabled(!fixed.isEmpty());
                QString dst = m_requestTarget; // 状态行用请求时目标语言
                if (Translator::normalizeLang(src) == Translator::normalizeLang(dst))
                    dst = m_requestFallback;
                setStatus(QStringLiteral("已翻译：%1 → %2 · 引擎：%3 · 译文 %4 字")
                              .arg(Translator::langDisplayName(src),
                                   Translator::langDisplayName(dst),
                                   Translator::displayName(m_settings.translator))
                              .arg(fixed.size()));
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
        m_lines = r.lines; // 版式/表格导出数据源
        m_settingText = true;
        m_orig->setPlainText(r.joined());
        UiStyle::fadeInWidget(m_orig, 180); // 识别原文出现轻淡入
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
    m_translator->translate(
        text, m_ocrLang, target, m_settings.fallbackLang,
        Glossary::hintForText(text, m_settings.glossaryEnabled));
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

void OcrResultPanel::setVocabStore(VocabStore* store, const AppSettings* settings)
{
    installDictionaryLookup(m_text, settings, store);
}

void TranslateResultPanel::setVocabStore(VocabStore* store)
{
    installDictionaryLookup(m_orig, &m_settings, store);
    installDictionaryLookup(m_trans, &m_settings, store);
}
