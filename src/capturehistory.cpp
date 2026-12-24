#include "capturehistory.h"

#include "uistyle.h"

#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QShowEvent>
#include <QTimer>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScrollArea>
#include <QStandardPaths>
#include <QStyle>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>

namespace {
// 缩略图落盘尺寸上限：面板卡片约 148×96 逻辑像素，2× HiDPI 仍清晰。
constexpr int kThumbMaxW = 320;
constexpr int kThumbMaxH = 240;
// 卡片固定尺寸（逻辑像素），列数 = 可用宽度 / (卡宽 + 间距)。
constexpr int kCardW = 164;
constexpr int kCardH = 148;
constexpr int kGridSpacing = 10;

QString defaultHistoryDir()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.snaptrans");
    return dir + QStringLiteral("/history");
}

bool savePng(const QImage& image, const QString& path)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    if (!image.save(&f, "PNG")) {
        f.cancelWriting();
        return false;
    }
    return f.commit();
}

QImage makeThumbnail(const QImage& image)
{
    if (image.width() <= kThumbMaxW && image.height() <= kThumbMaxH)
        return image;
    return image.scaled(kThumbMaxW, kThumbMaxH, Qt::KeepAspectRatio,
                        Qt::SmoothTransformation);
}
} // namespace

// ============================================================ CaptureHistory

CaptureHistory::CaptureHistory(QObject* parent)
    : CaptureHistory(defaultHistoryDir(), parent)
{
}

CaptureHistory::CaptureHistory(const QString& directory, QObject* parent)
    : QObject(parent)
    , m_dir(QDir(directory).absolutePath())
{
    loadIndex();
    pruneInternal(); // 旧索引可能超过默认上限（构造期不发信号）
}

bool CaptureHistory::ensureDirectory() const
{
    return QDir().mkpath(m_dir);
}

void CaptureHistory::loadIndex()
{
    m_entries.clear();
    m_tombstones = QJsonArray();
    QFile f(m_dir + QStringLiteral("/index.json"));
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return;
    m_tombstones = doc.object().value(QStringLiteral("tombstones")).toArray();
    const QJsonArray arr = doc.object().value(QStringLiteral("entries")).toArray();
    for (const QJsonValue& v : arr) {
        const QJsonObject o = v.toObject();
        Entry e;
        e.id = o.value(QStringLiteral("id")).toString();
        e.createdAt = QDateTime::fromString(
            o.value(QStringLiteral("createdAt")).toString(), Qt::ISODateWithMs);
        if (!e.createdAt.isValid())
            e.createdAt = QDateTime::fromString(
                o.value(QStringLiteral("createdAt")).toString(), Qt::ISODate);
        e.source = o.value(QStringLiteral("source")).toString();
        e.size = QSize(o.value(QStringLiteral("width")).toInt(),
                       o.value(QStringLiteral("height")).toInt());
        // 只取文件名拼回本目录：索引被改坏 / 目录搬移时不跟随外部路径。
        const QString file = QFileInfo(o.value(QStringLiteral("file")).toString()).fileName();
        const QString thumb = QFileInfo(o.value(QStringLiteral("thumb")).toString()).fileName();
        if (e.id.isEmpty() || file.isEmpty())
            continue;
        e.filePath = m_dir + QLatin1Char('/') + file;
        if (!thumb.isEmpty())
            e.thumbnailPath = m_dir + QLatin1Char('/') + thumb;
        if (!QFile::exists(e.filePath))
            continue; // 原图已丢失的条目直接丢弃
        if (!e.thumbnailPath.isEmpty() && !QFile::exists(e.thumbnailPath))
            e.thumbnailPath.clear();
        m_entries.append(e);
    }
    std::sort(m_entries.begin(), m_entries.end(),
              [](const Entry& a, const Entry& b) {
                  if (a.createdAt != b.createdAt)
                      return a.createdAt > b.createdAt;
                  return a.id > b.id;
              });
}

bool CaptureHistory::saveIndex() const
{
    if (!ensureDirectory())
        return false;
    QJsonArray arr;
    for (const Entry& e : m_entries) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), e.id);
        o.insert(QStringLiteral("createdAt"),
                 e.createdAt.toString(Qt::ISODateWithMs));
        o.insert(QStringLiteral("source"), e.source);
        o.insert(QStringLiteral("width"), e.size.width());
        o.insert(QStringLiteral("height"), e.size.height());
        o.insert(QStringLiteral("file"), QFileInfo(e.filePath).fileName());
        o.insert(QStringLiteral("thumb"), QFileInfo(e.thumbnailPath).fileName());
        arr.append(o);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("entries"), arr);
    if (!m_tombstones.isEmpty())
        root.insert(QStringLiteral("tombstones"), m_tombstones);

    QSaveFile f(m_dir + QStringLiteral("/index.json"));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (f.write(data) != data.size()) {
        f.cancelWriting();
        return false;
    }
    return f.commit();
}

void CaptureHistory::setLimit(int limit)
{
    if (limit == m_limit)
        return;
    m_limit = limit;
    pruneInternal();
    emit changed(); // 上限本身变了也要让面板感知
}

bool CaptureHistory::contains(const QString& id) const
{
    return std::any_of(m_entries.cbegin(), m_entries.cend(),
                       [&id](const Entry& e) { return e.id == id; });
}

QString CaptureHistory::add(const QImage& image, const QString& source)
{
    if (image.isNull() || !ensureDirectory())
        return QString();

    const QDateTime now = QDateTime::currentDateTime();
    QString id;
    QString filePath;
    do {
        id = now.toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"))
             + QLatin1Char('_')
             + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
        filePath = m_dir + QLatin1Char('/') + id + QStringLiteral(".png");
    } while (QFile::exists(filePath) || contains(id));

    if (!savePng(image, filePath))
        return QString();

    Entry e;
    e.id = id;
    e.createdAt = now;
    e.source = source;
    e.size = image.size();
    e.filePath = filePath;
    const QString thumbPath = m_dir + QLatin1Char('/') + id
                              + QStringLiteral("_thumb.png");
    if (savePng(makeThumbnail(image), thumbPath))
        e.thumbnailPath = thumbPath; // 缩略图失败不阻塞入历史，读取时回退原图

    m_entries.prepend(e);
    if (!saveIndex()) {
        // 索引写不进去就整体回滚，避免内存与落盘不一致。
        m_entries.removeFirst();
        removeEntryFiles(e);
        return QString();
    }
    pruneInternal();
    emit changed();
    return id;
}

void CaptureHistory::removeEntryFiles(const Entry& entry) const
{
    if (!entry.filePath.isEmpty())
        QFile::remove(entry.filePath);
    if (!entry.thumbnailPath.isEmpty())
        QFile::remove(entry.thumbnailPath);
}

void CaptureHistory::addTombstone(const QString& id)
{
    if (id.isEmpty())
        return;
    m_tombstones.append(QJsonObject{
        {QStringLiteral("id"), id},
        {QStringLiteral("deletedAt"),
         QDateTime::currentDateTime().toString(Qt::ISODateWithMs)},
    });
    while (m_tombstones.size() > 500)
        m_tombstones.removeAt(0);
}

void CaptureHistory::eraseAt(int index)
{
    addTombstone(m_entries.at(index).id);
    removeEntryFiles(m_entries.at(index));
    m_entries.removeAt(index);
}

void CaptureHistory::reload()
{
    loadIndex();
    pruneInternal();
    emit changed();
}

bool CaptureHistory::remove(const QString& id)
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).id == id) {
            eraseAt(i);
            saveIndex();
            emit changed();
            return true;
        }
    }
    return false;
}

void CaptureHistory::clear()
{
    if (m_entries.isEmpty())
        return;
    for (const Entry& e : m_entries) {
        addTombstone(e.id);
        removeEntryFiles(e);
    }
    m_entries.clear();
    saveIndex();
    emit changed();
}

bool CaptureHistory::pruneInternal()
{
    if (m_limit <= 0 || m_entries.size() <= m_limit)
        return false;
    while (m_entries.size() > m_limit)
        eraseAt(m_entries.size() - 1); // 末尾最旧
    saveIndex();
    return true;
}

void CaptureHistory::prune()
{
    if (pruneInternal())
        emit changed();
}

QImage CaptureHistory::loadImage(const QString& id) const
{
    for (const Entry& e : m_entries) {
        if (e.id == id)
            return QImage(e.filePath);
    }
    return QImage();
}

QImage CaptureHistory::loadThumbnail(const QString& id) const
{
    for (const Entry& e : m_entries) {
        if (e.id != id)
            continue;
        if (!e.thumbnailPath.isEmpty()) {
            const QImage thumb(e.thumbnailPath);
            if (!thumb.isNull())
                return thumb;
        }
        const QImage full(e.filePath);
        return full.isNull() ? full : makeThumbnail(full);
    }
    return QImage();
}

// ============================================================ HistoryPanel

HistoryPanel::HistoryPanel(CaptureHistory* history, QWidget* parent)
    : QWidget(parent)
    , m_history(history ? history : new CaptureHistory(this))
{
    setFocusPolicy(Qt::StrongFocus); // Delete 键删选中

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 10, 18, 14);
    root->setSpacing(10);

    auto* header = new QHBoxLayout;
    header->setSpacing(8);
    header->addWidget(UiStyle::section(QStringLiteral("最近截图"), this));
    m_countLabel = UiStyle::muted(QString(), this);
    header->addWidget(m_countLabel);
    header->addStretch(1);
    header->addWidget(UiStyle::muted(QStringLiteral("选中后可复制 · 另存 · OCR · 翻译"), this));
    root->addLayout(header);

    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName(QStringLiteral("historyScroll"));
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->viewport()->setObjectName(QStringLiteral("historyViewport"));
    m_gridHost = new QWidget(m_scroll);
    m_gridHost->setObjectName(QStringLiteral("historyGridHost"));
    m_grid = new QGridLayout(m_gridHost);
    m_grid->setContentsMargins(0, 0, 0, 0);
    m_grid->setSpacing(kGridSpacing);
    m_grid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_scroll->setWidget(m_gridHost);
    root->addWidget(m_scroll, 1);

    // 空状态：虚线圈 + 图标 + 引导文案，替代一行灰色提示
    m_emptyCard = new QFrame(this);
    m_emptyCard->setObjectName(QStringLiteral("historyEmpty"));
    auto* emptyLay = new QVBoxLayout(m_emptyCard);
    emptyLay->setContentsMargins(28, 34, 28, 34);
    emptyLay->setSpacing(8);
    emptyLay->addStretch(1);
    auto* emptyIcon = new QLabel(m_emptyCard);
    emptyIcon->setAlignment(Qt::AlignCenter);
    emptyIcon->setPixmap(UiStyle::lineIcon(QStringLiteral("camera"),
                                           QColor(0x2F, 0x7C, 0xF6), 36) // B 蓝
                             .pixmap(36, 36));
    emptyIcon->setStyleSheet(QStringLiteral("background: transparent;"));
    auto* emptyTitle = new QLabel(QStringLiteral("还没有截图历史"), m_emptyCard);
    emptyTitle->setProperty("role", "emptyTitle");
    emptyTitle->setAlignment(Qt::AlignCenter);
    m_emptyLabel = UiStyle::hint(
        QStringLiteral("完成一次截图后会自动保存在这里，可随时重新 OCR、翻译或另存。"),
        m_emptyCard);
    m_emptyLabel->setAlignment(Qt::AlignCenter);
    m_emptyLabel->setWordWrap(true);
    emptyLay->addWidget(emptyIcon);
    emptyLay->addWidget(emptyTitle);
    emptyLay->addWidget(m_emptyLabel);
    emptyLay->addStretch(1);
    root->addWidget(m_emptyCard, 1);

    // 底部操作栏：独立白色工具条卡片，与网格留出呼吸间距
    auto* toolbar = new QFrame(this);
    toolbar->setObjectName(QStringLiteral("historyToolbar"));
    auto* bar = new QHBoxLayout(toolbar);
    bar->setContentsMargins(7, 5, 7, 5);
    bar->setSpacing(3);
    m_copyBtn = UiStyle::iconButton(QStringLiteral("copy"),
                                    QStringLiteral("复制"),
                                    QStringLiteral("复制选中截图到剪贴板"), toolbar);
    m_saveBtn = UiStyle::iconButton(QStringLiteral("save"),
                                    QStringLiteral("保存"),
                                    QStringLiteral("把选中截图另存为文件"), toolbar);
    m_ocrBtn = UiStyle::iconButton(QStringLiteral("scan"),
                                   QStringLiteral("重新 OCR"),
                                   QStringLiteral("对选中截图重新提取文字"), toolbar);
    m_translateBtn = UiStyle::iconButton(QStringLiteral("translate"),
                                         QStringLiteral("重新翻译"),
                                         QStringLiteral("对选中截图重新翻译"), toolbar);
    m_deleteBtn = UiStyle::iconButton(QStringLiteral("trash"),
                                      QStringLiteral("删除"),
                                      QStringLiteral("删除选中截图 (Delete)"), toolbar);
    m_clearBtn = UiStyle::iconButton(QStringLiteral("trash"),
                                     QStringLiteral("清空"),
                                     QStringLiteral("清空全部截图历史"), toolbar);
    bar->addWidget(m_copyBtn);
    bar->addWidget(m_saveBtn);
    bar->addWidget(m_ocrBtn);
    bar->addWidget(m_translateBtn);
    bar->addStretch(1);
    bar->addWidget(m_deleteBtn);
    bar->addWidget(m_clearBtn);
    root->addWidget(toolbar);

    m_statusLabel = UiStyle::muted(QString(), this);
    m_statusLabel->setProperty("role", "status");
    m_statusLabel->setContentsMargins(2, 0, 2, 0);
    root->addWidget(m_statusLabel);

    connect(m_copyBtn, &QPushButton::clicked, this, &HistoryPanel::copySelected);
    connect(m_saveBtn, &QPushButton::clicked, this, &HistoryPanel::saveSelected);
    connect(m_ocrBtn, &QPushButton::clicked, this, &HistoryPanel::ocrSelected);
    connect(m_translateBtn, &QPushButton::clicked, this,
            &HistoryPanel::translateSelected);
    connect(m_deleteBtn, &QPushButton::clicked, this,
            &HistoryPanel::deleteSelected);
    connect(m_clearBtn, &QPushButton::clicked, this, &HistoryPanel::clearAll);
    connect(m_history, &CaptureHistory::changed, this, &HistoryPanel::refresh);

    refresh();
}

void HistoryPanel::refresh()
{
    // 清旧卡片（布局项与控件一并释放）
    while (QLayoutItem* item = m_grid->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide(); // deleteLater 前先藏，避免旧卡片与新卡片短暂重叠
            w->deleteLater();
        }
        delete item;
    }
    m_cards.clear();

    const QList<CaptureHistory::Entry> list = m_history->entries();
    bool selectionAlive = false;
    for (const CaptureHistory::Entry& e : list) {
        QFrame* card = makeCard(e);
        m_cards.append(card);
        if (e.id == m_selectedId)
            selectionAlive = true;
    }
    if (!selectionAlive)
        m_selectedId = list.isEmpty() ? QString() : list.first().id;

    m_countLabel->setText(list.isEmpty()
                              ? QString()
                              : QStringLiteral("共 %1 张").arg(list.size()));
    m_emptyCard->setVisible(list.isEmpty());
    m_scroll->setVisible(!list.isEmpty());

    m_columns = 0; // 强制 relayoutGrid 按当前宽度重排
    relayoutGrid();
    updateSelectionStyle();
    updateButtons();
}

QFrame* HistoryPanel::makeCard(const CaptureHistory::Entry& entry)
{
    auto* card = new QFrame(m_gridHost);
    card->setObjectName(QStringLiteral("historyCard"));
    card->setProperty("historyId", entry.id);
    card->setProperty("selected", false);
    card->setFixedSize(kCardW, kCardH);
    card->setCursor(Qt::PointingHandCursor);
    card->setToolTip(QStringLiteral("%1\n%2×%3%4")
                         .arg(entry.createdAt.toString(
                                  QStringLiteral("yyyy-MM-dd HH:mm:ss")))
                         .arg(entry.size.width())
                         .arg(entry.size.height())
                         .arg(entry.source.isEmpty()
                                  ? QString()
                                  : QStringLiteral("\n来源：") + entry.source));

    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(8, 8, 8, 8);
    lay->setSpacing(4);

    auto* thumb = new QLabel(card);
    thumb->setObjectName(QStringLiteral("historyThumb"));
    thumb->setFixedSize(kCardW - 16, 92);
    thumb->setAlignment(Qt::AlignCenter);
    const QImage thumbImg = m_history->loadThumbnail(entry.id);
    if (!thumbImg.isNull()) {
        const qreal dpr = devicePixelRatioF() > 0 ? devicePixelRatioF() : 1.0;
        QPixmap pm = QPixmap::fromImage(thumbImg.scaled(
            qRound(thumb->width() * dpr), qRound(thumb->height() * dpr),
            Qt::KeepAspectRatio, Qt::SmoothTransformation));
        pm.setDevicePixelRatio(dpr);
        thumb->setPixmap(pm);
    } else {
        thumb->setText(QStringLiteral("无预览"));
    }
    lay->addWidget(thumb);

    auto* timeLabel = new QLabel(
        entry.createdAt.toString(QStringLiteral("MM-dd HH:mm")), card);
    timeLabel->setProperty("role", "section");
    lay->addWidget(timeLabel);

    QString meta = QStringLiteral("%1×%2")
                       .arg(entry.size.width())
                       .arg(entry.size.height());
    if (!entry.source.isEmpty())
        meta += QStringLiteral(" · ") + entry.source;
    auto* metaLabel = UiStyle::muted(meta, card);
    metaLabel->setToolTip(meta);
    lay->addWidget(metaLabel);

    // 悬停操作：缩略图右下角浮出小按钮（复制 / 重新 OCR / 重新翻译）
    auto* actions = new QFrame(card);
    actions->setObjectName(QStringLiteral("cardActions"));
    actions->setAttribute(Qt::WA_StyledBackground, true);
    auto* acts = new QHBoxLayout(actions);
    acts->setContentsMargins(3, 3, 3, 3);
    acts->setSpacing(2);
    auto makeAct = [&](const QString& icon, const QString& tip) {
        auto* b = new QPushButton(actions);
        b->setProperty("cardAction", true);
        b->setFixedSize(24, 24);
        b->setIcon(UiStyle::lineIcon(icon, QColor(0x2A, 0x2F, 0x36), 14)); // B 墨色
        b->setIconSize(QSize(14, 14));
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        return b;
    };
    auto* actCopy = makeAct(QStringLiteral("copy"), QStringLiteral("复制到剪贴板"));
    auto* actOcr = makeAct(QStringLiteral("scan"), QStringLiteral("重新 OCR"));
    auto* actTrans = makeAct(QStringLiteral("translate"), QStringLiteral("重新翻译"));
    acts->addWidget(actCopy);
    acts->addWidget(actOcr);
    acts->addWidget(actTrans);
    actions->adjustSize();
    actions->move(kCardW - 8 - actions->width() - 4, 8 + 92 - actions->height() - 4);
    actions->hide();
    actions->raise();
    const QString id = entry.id;
    connect(actCopy, &QPushButton::clicked, this, [this, id] {
        select(id);
        copySelected();
    });
    connect(actOcr, &QPushButton::clicked, this, [this, id] {
        select(id);
        ocrSelected();
    });
    connect(actTrans, &QPushButton::clicked, this, [this, id] {
        select(id);
        translateSelected();
    });

    // 卡片及其子控件的点击都归到选中 / 右键菜单 / 双击复制
    card->installEventFilter(this);
    for (QWidget* child : card->findChildren<QWidget*>())
        child->installEventFilter(this);
    return card;
}

int HistoryPanel::columnCount() const
{
    const int avail = m_scroll->viewport()->width();
    return qMax(1, (avail + kGridSpacing) / (kCardW + kGridSpacing));
}

void HistoryPanel::relayoutGrid()
{
    const int cols = columnCount();
    if (cols == m_columns && m_grid->count() == m_cards.size())
        return;
    m_columns = cols;
    while (QLayoutItem* item = m_grid->takeAt(0))
        delete item; // 只摘布局项，卡片控件保留复用
    for (int i = 0; i < m_cards.size(); ++i)
        m_grid->addWidget(m_cards.at(i), i / cols, i % cols);
}

void HistoryPanel::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    relayoutGrid();
}

void HistoryPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    // 构造期按默认小尺寸排的网格在窗口定尺寸后可能没收到 resize（先 resize
    // 后 show 时尺寸不变），显示后按真实视口宽度再排一次，避免只剩一列。
    QTimer::singleShot(0, this, [this] { relayoutGrid(); });
}

void HistoryPanel::select(const QString& id)
{
    if (m_selectedId == id)
        return;
    m_selectedId = id;
    updateSelectionStyle();
    updateButtons();
    setFocus();
}

void HistoryPanel::updateSelectionStyle()
{
    for (QFrame* card : m_cards) {
        const bool sel = card->property("historyId").toString() == m_selectedId;
        if (card->property("selected").toBool() == sel)
            continue;
        card->setProperty("selected", sel);
        card->style()->unpolish(card);
        card->style()->polish(card);
        card->update();
    }
}

void HistoryPanel::updateButtons()
{
    const bool hasSel = !m_selectedId.isEmpty();
    m_copyBtn->setEnabled(hasSel);
    m_saveBtn->setEnabled(hasSel);
    m_ocrBtn->setEnabled(hasSel);
    m_translateBtn->setEnabled(hasSel);
    m_deleteBtn->setEnabled(hasSel);
    m_clearBtn->setEnabled(m_history->count() > 0);
}

void HistoryPanel::setStatusText(const QString& text, bool error)
{
    UiStyle::setStatus(m_statusLabel, text, error);
}

bool HistoryPanel::eventFilter(QObject* watched, QEvent* event)
{
    // 悬停卡片时露出快捷操作，离开后自动收起
    if ((event->type() == QEvent::Enter || event->type() == QEvent::Leave)
        && watched->inherits("QWidget")) {
        auto* w = static_cast<QWidget*>(watched);
        while (w && w->property("historyId").toString().isEmpty())
            w = w->parentWidget();
        if (w) {
            if (event->type() == QEvent::Enter) {
                if (auto* acts = w->findChild<QFrame*>(QStringLiteral("cardActions")))
                    acts->show();
            } else {
                QPointer<QWidget> card(w);
                QTimer::singleShot(0, this, [card] {
                    if (!card)
                        return;
                    const QPoint p = card->mapFromGlobal(QCursor::pos());
                    if (!card->rect().contains(p)) {
                        if (auto* acts = card->findChild<QFrame*>(
                                QStringLiteral("cardActions")))
                            acts->hide();
                    }
                });
            }
        }
        return QWidget::eventFilter(watched, event);
    }
    if (event->type() == QEvent::MouseButtonPress
        || event->type() == QEvent::MouseButtonDblClick
        || event->type() == QEvent::ContextMenu) {
        // 从被点控件向上找所属卡片
        QWidget* w = qobject_cast<QWidget*>(watched);
        while (w && w->property("historyId").toString().isEmpty())
            w = w->parentWidget();
        if (w) {
            select(w->property("historyId").toString());
            if (event->type() == QEvent::MouseButtonDblClick) {
                copySelected();
                return true;
            }
            if (event->type() == QEvent::ContextMenu) {
                showCardMenu(static_cast<QContextMenuEvent*>(event)->globalPos());
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void HistoryPanel::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Delete && !m_selectedId.isEmpty()) {
        deleteSelected();
        return;
    }
    QWidget::keyPressEvent(event);
}

void HistoryPanel::showCardMenu(const QPoint& globalPos)
{
    QMenu menu(this);
    UiStyle::styleMenu(&menu, false); // B 白卡菜单、选中浅蓝
    const QColor ink(0x2A, 0x2F, 0x36);
    menu.addAction(UiStyle::lineIcon(QStringLiteral("copy"), ink),
                   QStringLiteral("复制"), this, &HistoryPanel::copySelected);
    menu.addAction(UiStyle::lineIcon(QStringLiteral("save"), ink),
                   QStringLiteral("保存…"), this, &HistoryPanel::saveSelected);
    menu.addSeparator();
    menu.addAction(UiStyle::lineIcon(QStringLiteral("scan"), ink),
                   QStringLiteral("重新 OCR"), this, &HistoryPanel::ocrSelected);
    menu.addAction(UiStyle::lineIcon(QStringLiteral("translate"), ink),
                   QStringLiteral("重新翻译"), this,
                   &HistoryPanel::translateSelected);
    menu.addSeparator();
    menu.addAction(UiStyle::lineIcon(QStringLiteral("trash"), ink),
                   QStringLiteral("删除"), this, &HistoryPanel::deleteSelected);
    menu.exec(globalPos);
}

// ------------------------------------------------------------ 选中项操作

void HistoryPanel::copySelected()
{
    const QImage img = m_history->loadImage(m_selectedId);
    if (img.isNull()) {
        setStatusText(QStringLiteral("读取截图失败，无法复制"), true);
        return;
    }
    auto* mime = new QMimeData;
    mime->setImageData(img);
    QBuffer buf;
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    mime->setData(QStringLiteral("image/png"), buf.data());
    QGuiApplication::clipboard()->setMimeData(mime);
    setStatusText(QStringLiteral("已复制到剪贴板"));
}

void HistoryPanel::saveSelected()
{
    const QImage img = m_history->loadImage(m_selectedId);
    if (img.isNull()) {
        setStatusText(QStringLiteral("读取截图失败，无法保存"), true);
        return;
    }
    QString dir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    const QString name = QStringLiteral("SnapTrans_%1.png")
                             .arg(QDateTime::currentDateTime().toString(
                                 QStringLiteral("yyyyMMdd_HHmmss")));
    QString sel = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存截图"), QDir(dir).filePath(name),
        QStringLiteral("PNG (*.png);;JPEG (*.jpg *.jpeg)"));
    if (sel.isEmpty())
        return;
    QString suffix = QFileInfo(sel).suffix().toLower();
    if (suffix != QLatin1String("png") && suffix != QLatin1String("jpg")
        && suffix != QLatin1String("jpeg")) {
        sel += QStringLiteral(".png");
        suffix = QStringLiteral("png");
    }
    const QByteArray fmt = (suffix == QLatin1String("jpg")
                            || suffix == QLatin1String("jpeg"))
                               ? QByteArrayLiteral("JPG")
                               : QByteArrayLiteral("PNG");
    QImageWriter writer(sel, fmt);
    if (!writer.write(img)) {
        QMessageBox::warning(this, QStringLiteral("保存截图失败"),
                             QStringLiteral("无法保存到 %1\n%2")
                                 .arg(sel, writer.errorString()));
        return;
    }
    setStatusText(QStringLiteral("已保存到 %1").arg(QDir::toNativeSeparators(sel)));
}

void HistoryPanel::ocrSelected()
{
    const QImage img = m_history->loadImage(m_selectedId);
    if (img.isNull()) {
        setStatusText(QStringLiteral("读取截图失败，无法 OCR"), true);
        return;
    }
    emit ocrRequested(img);
}

void HistoryPanel::translateSelected()
{
    const QImage img = m_history->loadImage(m_selectedId);
    if (img.isNull()) {
        setStatusText(QStringLiteral("读取截图失败，无法翻译"), true);
        return;
    }
    emit translateRequested(img);
}

void HistoryPanel::deleteSelected()
{
    if (m_selectedId.isEmpty())
        return;
    if (QMessageBox::question(this, QStringLiteral("删除截图"),
                              QStringLiteral("删除这张历史截图？此操作不可恢复。"))
        != QMessageBox::Yes)
        return;
    m_history->remove(m_selectedId); // changed() 触发 refresh 并重选
    setStatusText(QStringLiteral("已删除"));
}

void HistoryPanel::clearAll()
{
    if (m_history->count() == 0)
        return;
    if (QMessageBox::question(
            this, QStringLiteral("清空截图历史"),
            QStringLiteral("清空全部 %1 张历史截图？此操作不可恢复。")
                .arg(m_history->count()))
        != QMessageBox::Yes)
        return;
    m_history->clear();
    setStatusText(QStringLiteral("历史已清空"));
}
