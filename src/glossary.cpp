#include "glossary.h"

#include "uistyle.h"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {

bool isWordChar(QChar c)
{
    return (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
           || (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
           || (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
           || c == QLatin1Char('_');
}

// 在 text 的 pos 处是否命中 entry.source（含词边界与大小写规则）；
// 命中返回匹配长度，否则返回 0
int matchAt(const GlossaryEntry& e, const QString& text, qsizetype pos)
{
    const qsizetype n = e.source.size();
    if (n == 0 || pos + n > text.size())
        return 0;
    const Qt::CaseSensitivity cs = e.caseSensitive ? Qt::CaseSensitive
                                                   : Qt::CaseInsensitive;
    if (text.mid(pos, n).compare(e.source, cs) != 0)
        return 0;
    if (isWordChar(e.source.front()) && pos > 0 && isWordChar(text[pos - 1]))
        return 0;
    if (isWordChar(e.source.back()) && pos + n < text.size()
        && isWordChar(text[pos + n]))
        return 0;
    return int(n);
}

bool usable(const GlossaryEntry& e)
{
    return e.enabled && !e.source.trimmed().isEmpty()
           && !e.target.trimmed().isEmpty();
}

// 可用词条按 source 长度降序（长术语优先，避免短术语先吃掉长术语的一部分）
QList<GlossaryEntry> usableSorted(const QList<GlossaryEntry>& entries)
{
    QList<GlossaryEntry> out;
    for (const GlossaryEntry& e : entries)
        if (usable(e))
            out.push_back({e.source.trimmed(), e.target.trimmed(), e.note,
                           e.caseSensitive, e.enabled});
    std::stable_sort(out.begin(), out.end(), [](const GlossaryEntry& a,
                                                 const GlossaryEntry& b) {
        return a.source.size() > b.source.size();
    });
    return out;
}

GlossaryEntry normalized(GlossaryEntry e)
{
    e.source = e.source.trimmed();
    e.target = e.target.trimmed();
    e.note = e.note.trimmed();
    return e;
}

} // namespace

// ================================================================ Glossary

Glossary::Glossary(QObject* parent)
    : QObject(parent)
{
}

QString Glossary::defaultPath()
{
    const QString env = qEnvironmentVariable("SNAPTRANS_GLOSSARY").trimmed();
    if (!env.isEmpty())
        return QFileInfo(env).absoluteFilePath();
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.snaptrans");
    return dir + QStringLiteral("/glossary.json");
}

void Glossary::setEntries(const QList<GlossaryEntry>& entries)
{
    m_entries.clear();
    for (const GlossaryEntry& e : entries) {
        GlossaryEntry n = normalized(e);
        if (!n.source.isEmpty())
            m_entries.push_back(n);
    }
    emit changed();
}

int Glossary::upsert(const GlossaryEntry& entry)
{
    const GlossaryEntry n = normalized(entry);
    if (n.source.isEmpty() || n.target.isEmpty())
        return -1;
    for (int i = 0; i < m_entries.size(); ++i) {
        const Qt::CaseSensitivity cs = m_entries[i].caseSensitive
                                           ? Qt::CaseSensitive
                                           : Qt::CaseInsensitive;
        if (m_entries[i].source.compare(n.source, cs) == 0) {
            m_entries[i] = n;
            emit changed();
            return i;
        }
    }
    m_entries.push_back(n);
    emit changed();
    return int(m_entries.size()) - 1;
}

void Glossary::removeAt(int index)
{
    if (index < 0 || index >= m_entries.size())
        return;
    m_entries.removeAt(index);
    emit changed();
}

void Glossary::clear()
{
    if (m_entries.isEmpty())
        return;
    m_entries.clear();
    emit changed();
}

bool Glossary::load(const QString& path, QString* error)
{
    if (error)
        error->clear();
    const QString p = path.isEmpty() ? defaultPath() : path;
    QFile f(p);
    if (!f.exists()) { // 首次使用：空表不是错误
        m_entries.clear();
        emit changed();
        return true;
    }
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("无法读取术语表文件：%1")
                         .arg(QDir::toNativeSeparators(p));
        return false;
    }
    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseErr);
    if (doc.isNull() || !doc.isObject()) {
        if (error)
            *error = QStringLiteral("术语表文件损坏（%1）：%2")
                         .arg(QDir::toNativeSeparators(p), parseErr.errorString());
        return false;
    }
    QList<GlossaryEntry> loaded;
    for (const QJsonValue& v : doc.object().value(QStringLiteral("entries")).toArray()) {
        const QJsonObject o = v.toObject();
        GlossaryEntry e;
        e.source = o.value(QStringLiteral("source")).toString();
        e.target = o.value(QStringLiteral("target")).toString();
        e.note = o.value(QStringLiteral("note")).toString();
        e.caseSensitive = o.value(QStringLiteral("caseSensitive")).toBool(false);
        e.enabled = o.value(QStringLiteral("enabled")).toBool(true);
        e = normalized(e);
        if (!e.source.isEmpty() && !e.target.isEmpty())
            loaded.push_back(e);
    }
    m_entries = loaded;
    emit changed();
    return true;
}

bool Glossary::save(const QString& path, QString* error) const
{
    if (error)
        error->clear();
    const QString p = path.isEmpty() ? defaultPath() : path;
    QDir().mkpath(QFileInfo(p).absolutePath());
    QJsonArray arr;
    for (const GlossaryEntry& e : m_entries) {
        QJsonObject o;
        o.insert(QStringLiteral("source"), e.source);
        o.insert(QStringLiteral("target"), e.target);
        if (!e.note.isEmpty())
            o.insert(QStringLiteral("note"), e.note);
        o.insert(QStringLiteral("caseSensitive"), e.caseSensitive);
        o.insert(QStringLiteral("enabled"), e.enabled);
        arr.push_back(o);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("entries"), arr);
    QSaveFile f(p);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = QStringLiteral("无法写入术语表文件：%1")
                         .arg(QDir::toNativeSeparators(p));
        return false;
    }
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (f.write(data) != data.size() || !f.commit()) {
        if (error)
            *error = QStringLiteral("术语表写入失败：%1")
                         .arg(QDir::toNativeSeparators(p));
        return false;
    }
    return true;
}

QList<GlossaryEntry> Glossary::matchIn(const QList<GlossaryEntry>& entries,
                                       const QString& sourceText)
{
    QList<GlossaryEntry> out;
    if (sourceText.isEmpty())
        return out;
    for (const GlossaryEntry& e : usableSorted(entries)) {
        for (qsizetype pos = 0; pos < sourceText.size(); ++pos) {
            if (matchAt(e, sourceText, pos) > 0) {
                out.push_back(e);
                break;
            }
        }
    }
    return out;
}

QList<GlossaryEntry> Glossary::matchedEntries(const QString& sourceText) const
{
    return matchIn(m_entries, sourceText);
}

QString Glossary::applyBefore(const QString& sourceText) const
{
    const QList<GlossaryEntry> hit = matchedEntries(sourceText);
    if (hit.isEmpty())
        return {};
    QStringList lines;
    lines.push_back(QStringLiteral("翻译时请严格使用以下术语对照（原文 → 译文）："));
    for (const GlossaryEntry& e : hit)
        lines.push_back(QStringLiteral("- %1 → %2").arg(e.source, e.target));
    return lines.join(QLatin1Char('\n'));
}

QString Glossary::applyAfterTo(const QList<GlossaryEntry>& entries,
                               const QString& translated, int* replacedCount)
{
    if (replacedCount)
        *replacedCount = 0;
    const QList<GlossaryEntry> sorted = usableSorted(entries);
    if (sorted.isEmpty() || translated.isEmpty())
        return translated;
    QString out;
    out.reserve(translated.size());
    int count = 0;
    for (qsizetype pos = 0; pos < translated.size();) {
        bool replaced = false;
        for (const GlossaryEntry& e : sorted) {
            if (const int len = matchAt(e, translated, pos); len > 0) {
                out += e.target;
                pos += len;
                ++count;
                replaced = true;
                break;
            }
        }
        if (!replaced)
            out += translated[pos++];
    }
    if (replacedCount)
        *replacedCount = count;
    return out;
}

QString Glossary::applyAfter(const QString& translated, int* replacedCount) const
{
    return applyAfterTo(m_entries, translated, replacedCount);
}

QString Glossary::hintForText(const QString& sourceText, bool enabled, int* hits)
{
    if (hits)
        *hits = 0;
    if (!enabled || sourceText.trimmed().isEmpty())
        return QString();
    Glossary g;
    if (!g.load())
        return QString(); // 文件损坏不阻断翻译（编辑器打开时会报详细原因）
    if (hits)
        *hits = int(g.matchedEntries(sourceText).size());
    return g.applyBefore(sourceText);
}

QString Glossary::fixTranslated(const QString& translated, bool enabled,
                                int* replacedCount)
{
    if (replacedCount)
        *replacedCount = 0;
    if (!enabled || translated.isEmpty())
        return translated;
    Glossary g;
    if (!g.load())
        return translated;
    return g.applyAfter(translated, replacedCount);
}

// ================================================================ GlossaryEditor

namespace {
enum Col { ColSource = 0, ColTarget, ColNote, ColCase, ColEnabled, ColCount };
}

GlossaryEditor::GlossaryEditor(QWidget* parent)
    : QWidget(parent, Qt::Window)
{
    setAttribute(Qt::WA_DeleteOnClose, false);
    setProperty("appWindow", true);
    setWindowIcon(UiStyle::appIcon());
    setWindowTitle(QStringLiteral("SnapTrans · 术语表"));
    resize(720, 520);
    setMinimumSize(560, 380);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(12);

    auto* titles = new QVBoxLayout;
    titles->setSpacing(2);
    titles->addWidget(UiStyle::title(QStringLiteral("术语表"), this));
    titles->addWidget(UiStyle::subtitle(
        QStringLiteral("源术语 → 目标译法；翻译后译文中残留的源术语会被强制替换为目标译法，修改自动保存"),
        this));
    root->addLayout(titles);

    auto* toolRow = new QHBoxLayout;
    toolRow->setSpacing(8);
    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(QStringLiteral("筛选原文 / 译文 / 备注…"));
    m_filter->setClearButtonEnabled(true);
    toolRow->addWidget(m_filter, 1);
    auto* addBtn = UiStyle::primaryButton(QStringLiteral("新增词条"), this);
    auto* delBtn = new QPushButton(QStringLiteral("删除所选"), this);
    delBtn->setToolTip(QStringLiteral("删除表格中选中的行"));
    toolRow->addWidget(addBtn);
    toolRow->addWidget(delBtn);
    root->addLayout(toolRow);

    m_table = new QTableWidget(0, ColCount, this);
    m_table->setHorizontalHeaderLabels({QStringLiteral("源术语（原文）"),
                                        QStringLiteral("目标译法（译文）"),
                                        QStringLiteral("备注"),
                                        QStringLiteral("大小写敏感"),
                                        QStringLiteral("启用")});
    m_table->horizontalHeader()->setSectionResizeMode(ColSource, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(ColTarget, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(ColNote, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(ColCase, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(ColEnabled, QHeaderView::ResizeToContents);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->verticalHeader()->setVisible(false);
    root->addWidget(m_table, 1);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_status);

    connect(addBtn, &QPushButton::clicked, this, &GlossaryEditor::addRow);
    connect(delBtn, &QPushButton::clicked, this, &GlossaryEditor::deleteSelectedRows);
    connect(m_table, &QTableWidget::itemChanged, this, [this] {
        if (!m_rebuilding)
            commitFromTable();
    });
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString& kw) {
        const QString k = kw.trimmed();
        for (int r = 0; r < m_table->rowCount(); ++r) {
            bool show = k.isEmpty();
            for (int c = ColSource; c <= ColNote && !show; ++c)
                if (auto* item = m_table->item(r, c))
                    show = item->text().contains(k, Qt::CaseInsensitive);
            m_table->setRowHidden(r, !show);
        }
    });

    reload();
}

void GlossaryEditor::reload()
{
    QString err;
    if (!m_glossary.load(QString(), &err))
        setStatus(err, true);
    rebuildTable();
    if (err.isEmpty())
        setStatus(QStringLiteral("共 %1 条术语 · 文件：%2")
                      .arg(m_glossary.count())
                      .arg(QDir::toNativeSeparators(Glossary::defaultPath())));
}

void GlossaryEditor::rebuildTable()
{
    m_rebuilding = true;
    m_table->setRowCount(0);
    for (const GlossaryEntry& e : m_glossary.entries()) {
        const int r = m_table->rowCount();
        m_table->insertRow(r);
        m_table->setItem(r, ColSource, new QTableWidgetItem(e.source));
        m_table->setItem(r, ColTarget, new QTableWidgetItem(e.target));
        m_table->setItem(r, ColNote, new QTableWidgetItem(e.note));
        auto* caseItem = new QTableWidgetItem;
        caseItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable
                           | Qt::ItemIsSelectable);
        caseItem->setCheckState(e.caseSensitive ? Qt::Checked : Qt::Unchecked);
        m_table->setItem(r, ColCase, caseItem);
        auto* enItem = new QTableWidgetItem;
        enItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable
                         | Qt::ItemIsSelectable);
        enItem->setCheckState(e.enabled ? Qt::Checked : Qt::Unchecked);
        m_table->setItem(r, ColEnabled, enItem);
    }
    m_rebuilding = false;
}

void GlossaryEditor::commitFromTable()
{
    QList<GlossaryEntry> entries;
    int incomplete = 0;
    int duplicates = 0;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        auto text = [this, r](int c) {
            auto* item = m_table->item(r, c);
            return item ? item->text().trimmed() : QString();
        };
        GlossaryEntry e;
        e.source = text(ColSource);
        e.target = text(ColTarget);
        e.note = text(ColNote);
        if (auto* item = m_table->item(r, ColCase))
            e.caseSensitive = item->checkState() == Qt::Checked;
        if (auto* item = m_table->item(r, ColEnabled))
            e.enabled = item->checkState() == Qt::Checked;
        if (e.source.isEmpty() && e.target.isEmpty() && e.note.isEmpty())
            continue; // 全空行直接忽略
        if (e.source.isEmpty() || e.target.isEmpty()) {
            ++incomplete;
            continue;
        }
        bool dup = false;
        for (const GlossaryEntry& kept : entries) {
            const Qt::CaseSensitivity cs = kept.caseSensitive ? Qt::CaseSensitive
                                                              : Qt::CaseInsensitive;
            if (kept.source.compare(e.source, cs) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) {
            ++duplicates;
            continue;
        }
        entries.push_back(e);
    }
    m_glossary.setEntries(entries);
    QString err;
    if (!m_glossary.save(QString(), &err)) {
        setStatus(err, true);
        return;
    }
    QString msg = QStringLiteral("已保存 %1 条术语").arg(entries.size());
    if (incomplete > 0)
        msg += QStringLiteral("；%1 行原文/译文未填全，未保存").arg(incomplete);
    if (duplicates > 0)
        msg += QStringLiteral("；%1 行源术语重复，只保留第一条").arg(duplicates);
    setStatus(msg, incomplete > 0 || duplicates > 0);
    emit saved();
}

void GlossaryEditor::addRow()
{
    m_filter->clear();
    m_rebuilding = true;
    const int r = m_table->rowCount();
    m_table->insertRow(r);
    m_table->setItem(r, ColSource, new QTableWidgetItem);
    m_table->setItem(r, ColTarget, new QTableWidgetItem);
    m_table->setItem(r, ColNote, new QTableWidgetItem);
    auto* caseItem = new QTableWidgetItem;
    caseItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable
                       | Qt::ItemIsSelectable);
    caseItem->setCheckState(Qt::Unchecked);
    m_table->setItem(r, ColCase, caseItem);
    auto* enItem = new QTableWidgetItem;
    enItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable
                     | Qt::ItemIsSelectable);
    enItem->setCheckState(Qt::Checked);
    m_table->setItem(r, ColEnabled, enItem);
    m_rebuilding = false;
    m_table->setCurrentCell(r, ColSource);
    m_table->editItem(m_table->item(r, ColSource));
    setStatus(QStringLiteral("填好源术语与目标译法后自动保存"));
}

void GlossaryEditor::deleteSelectedRows()
{
    QList<int> rows;
    for (const QTableWidgetItem* item : m_table->selectedItems())
        if (!rows.contains(item->row()))
            rows.push_back(item->row());
    if (rows.isEmpty()) {
        setStatus(QStringLiteral("先在表格中选中要删除的行"), true);
        return;
    }
    std::sort(rows.begin(), rows.end(), std::greater<>());
    m_rebuilding = true;
    for (int r : rows)
        m_table->removeRow(r);
    m_rebuilding = false;
    commitFromTable();
}

void GlossaryEditor::setStatus(const QString& text, bool error)
{
    UiStyle::setStatus(m_status, text, error);
}
