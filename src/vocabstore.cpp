#include "vocabstore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace {

QStringList jsonToStringList(const QJsonValue& v)
{
    QStringList out;
    for (const QJsonValue& item : v.toArray()) {
        const QString s = item.toString().trimmed();
        if (!s.isEmpty())
            out.append(s);
    }
    return out;
}

QJsonArray stringListToJson(const QStringList& list)
{
    QJsonArray arr;
    for (const QString& s : list)
        arr.append(s);
    return arr;
}

QJsonObject entryToJson(const VocabEntry& e)
{
    return QJsonObject{
        {QStringLiteral("word"), e.word},
        {QStringLiteral("phonetic"), e.phonetic},
        {QStringLiteral("meanings"), stringListToJson(e.meanings)},
        {QStringLiteral("example"), e.example},
        {QStringLiteral("exampleZh"), e.exampleZh},
        {QStringLiteral("context"), e.context},
        {QStringLiteral("collocations"), stringListToJson(e.collocations)},
        {QStringLiteral("forms"), stringListToJson(e.forms)},
        {QStringLiteral("aiNote"), e.aiNote},
        {QStringLiteral("createdAt"), e.createdAt.toString(Qt::ISODate)},
        {QStringLiteral("mastery"), e.mastery},
        {QStringLiteral("intervalDays"), e.intervalDays},
        {QStringLiteral("easeFactor"), e.easeFactor},
        {QStringLiteral("dueDate"), e.dueDate.toString(Qt::ISODate)},
        {QStringLiteral("reviewCount"), e.reviewCount},
        {QStringLiteral("repetitions"), e.repetitions},
        {QStringLiteral("lastReviewedAt"), e.lastReviewedAt.toString(Qt::ISODate)},
        {QStringLiteral("updatedAt"),
         (e.updatedAt.isValid() ? e.updatedAt
                                : qMax(e.createdAt, e.lastReviewedAt))
             .toString(Qt::ISODate)},
    };
}

VocabEntry entryFromJson(const QJsonObject& o)
{
    VocabEntry e;
    e.word = o.value(QStringLiteral("word")).toString().trimmed();
    e.phonetic = o.value(QStringLiteral("phonetic")).toString();
    e.meanings = jsonToStringList(o.value(QStringLiteral("meanings")));
    e.example = o.value(QStringLiteral("example")).toString();
    e.exampleZh = o.value(QStringLiteral("exampleZh")).toString();
    e.context = o.value(QStringLiteral("context")).toString();
    e.collocations = jsonToStringList(o.value(QStringLiteral("collocations")));
    e.forms = jsonToStringList(o.value(QStringLiteral("forms")));
    e.aiNote = o.value(QStringLiteral("aiNote")).toString();
    e.createdAt = QDateTime::fromString(
        o.value(QStringLiteral("createdAt")).toString(), Qt::ISODate);
    e.mastery = qBound(0, o.value(QStringLiteral("mastery")).toInt(0), 5);
    e.intervalDays = qMax(0, o.value(QStringLiteral("intervalDays")).toInt(0));
    e.easeFactor = qBound(1.3, o.value(QStringLiteral("easeFactor")).toDouble(2.5), 2.8);
    e.dueDate = QDate::fromString(o.value(QStringLiteral("dueDate")).toString(),
                                  Qt::ISODate);
    e.reviewCount = qMax(0, o.value(QStringLiteral("reviewCount")).toInt(0));
    e.repetitions = qMax(0, o.value(QStringLiteral("repetitions")).toInt(0));
    e.lastReviewedAt = QDateTime::fromString(
        o.value(QStringLiteral("lastReviewedAt")).toString(), Qt::ISODate);
    e.updatedAt = QDateTime::fromString(
        o.value(QStringLiteral("updatedAt")).toString(), Qt::ISODate);
    return e;
}

QString csvField(const QString& s)
{
    if (!s.contains(QLatin1Char(',')) && !s.contains(QLatin1Char('"'))
        && !s.contains(QLatin1Char('\n')) && !s.contains(QLatin1Char('\r')))
        return s;
    QString out = s;
    out.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + out + QLatin1Char('"');
}

// Anki 字段：tab 是分隔符、换行是行分隔，都不能原样出现；转 <br> 并保留可读性。
QString ankiField(const QString& s)
{
    QString out = s;
    out.replace(QLatin1Char('\t'), QLatin1Char(' '));
    out.replace(QStringLiteral("\r\n"), QStringLiteral("<br>"));
    out.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    out.replace(QLatin1Char('\r'), QStringLiteral("<br>"));
    return out.trimmed();
}

} // namespace

VocabStore::VocabStore(const QString& filePath, QObject* parent)
    : QObject(parent)
    , m_filePath(filePath.isEmpty() ? defaultFilePath() : filePath)
{
}

QString VocabStore::defaultFilePath()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.snaptrans");
    return dir + QStringLiteral("/vocab.json");
}

bool VocabStore::load(QString* error)
{
    if (error)
        error->clear();
    QFile f(m_filePath);
    if (!f.exists()) {
        m_entries.clear();
        m_reviewDays.clear();
        m_tombstones = QJsonArray();
        emit changed();
        return true; // 首次运行：空生词本，不是错误
    }
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("生词本读不了（%1）：%2")
                         .arg(m_filePath, f.errorString());
        return false;
    }
    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseErr);
    if (doc.isNull() || !doc.isObject()) {
        if (error)
            *error = QStringLiteral("生词本文件已损坏（%1，JSON 解析失败：%2）。"
                                    "为避免覆盖原文件，已停止加载；请先备份该文件再处理。")
                         .arg(m_filePath, parseErr.errorString());
        return false;
    }
    const QJsonObject root = doc.object();
    QList<VocabEntry> entries;
    for (const QJsonValue& v : root.value(QStringLiteral("entries")).toArray()) {
        VocabEntry e = entryFromJson(v.toObject());
        if (e.isValid())
            entries.append(e); // 无 word 的脏条目直接丢弃，不让整本加载失败
    }
    QMap<QDate, int> reviewDays;
    const QJsonObject days = root.value(QStringLiteral("reviewDays")).toObject();
    for (auto it = days.constBegin(); it != days.constEnd(); ++it) {
        const QDate d = QDate::fromString(it.key(), Qt::ISODate);
        if (d.isValid() && it.value().toInt(0) > 0)
            reviewDays.insert(d, it.value().toInt());
    }
    m_entries = entries;
    m_reviewDays = reviewDays;
    m_tombstones = root.value(QStringLiteral("tombstones")).toArray();
    emit changed();
    return true;
}

bool VocabStore::save(QString* error) const
{
    if (error)
        error->clear();
    const QString dir = QFileInfo(m_filePath).absolutePath();
    if (!QDir().mkpath(dir)) {
        if (error)
            *error = QStringLiteral("生词本目录建不了：%1").arg(dir);
        return false;
    }
    QJsonArray arr;
    for (const VocabEntry& e : m_entries)
        arr.append(entryToJson(e));
    QJsonObject days;
    for (auto it = m_reviewDays.constBegin(); it != m_reviewDays.constEnd(); ++it)
        days.insert(it.key().toString(Qt::ISODate), it.value());
    QJsonObject root{
        {QStringLiteral("version"), 1},
        {QStringLiteral("entries"), arr},
        {QStringLiteral("reviewDays"), days},
    };
    if (!m_tombstones.isEmpty())
        root.insert(QStringLiteral("tombstones"), m_tombstones);
    QSaveFile f(m_filePath); // 原子替换：写一半崩溃不毁旧生词本
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = QStringLiteral("生词本写不了（%1）：%2")
                         .arg(m_filePath, f.errorString());
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (error)
            *error = QStringLiteral("生词本保存失败（%1）：%2")
                         .arg(m_filePath, f.errorString());
        return false;
    }
    return true;
}

int VocabStore::indexOfWord(const QString& word) const
{
    const QString key = word.trimmed();
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).word.compare(key, Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}

bool VocabStore::add(const VocabEntry& entry, QString* error)
{
    if (error)
        error->clear();
    VocabEntry e = entry;
    e.word = e.word.trimmed();
    if (e.word.isEmpty()) {
        if (error)
            *error = QStringLiteral("单词为空，不能收藏。");
        return false;
    }
    const QList<VocabEntry> backup = m_entries;
    const QJsonArray backupTombstones = m_tombstones;
    const int idx = indexOfWord(e.word);
    if (idx >= 0) {
        // 已收藏：合并新查到的内容，复习进度原样保留（重复收藏不清零进度）
        VocabEntry& old = m_entries[idx];
        if (!e.phonetic.isEmpty()) old.phonetic = e.phonetic;
        if (!e.meanings.isEmpty()) old.meanings = e.meanings;
        if (!e.example.isEmpty()) old.example = e.example;
        if (!e.exampleZh.isEmpty()) old.exampleZh = e.exampleZh;
        if (!e.context.isEmpty()) old.context = e.context;
        if (!e.collocations.isEmpty()) old.collocations = e.collocations;
        if (!e.forms.isEmpty()) old.forms = e.forms;
        if (!e.aiNote.isEmpty()) old.aiNote = e.aiNote;
        old.updatedAt = QDateTime::currentDateTime();
    } else {
        if (!e.createdAt.isValid())
            e.createdAt = QDateTime::currentDateTime();
        if (!e.dueDate.isValid())
            e.dueDate = QDate::currentDate(); // 新词立即可复习
        e.mastery = qBound(0, e.mastery, 5);
        e.easeFactor = qBound(1.3, e.easeFactor, 2.8);
        e.updatedAt = QDateTime::currentDateTime();
        m_entries.append(e);
        // 删后重加（同 word+createdAt 键）：移除对应墓碑，避免合并时自相矛盾；
        // 不同 createdAt 的旧墓碑保留，继续压住远程旧副本。
        for (int i = m_tombstones.size() - 1; i >= 0; --i) {
            const QJsonObject t = m_tombstones.at(i).toObject();
            if (t.value(QStringLiteral("word")).toString().compare(
                    e.word, Qt::CaseInsensitive) == 0
                && t.value(QStringLiteral("createdAt")).toString()
                       == e.createdAt.toString(Qt::ISODate))
                m_tombstones.removeAt(i);
        }
    }
    if (!save(error)) {
        m_entries = backup; // 落盘失败回滚，不让内存与磁盘不一致
        m_tombstones = backupTombstones;
        return false;
    }
    emit changed();
    return true;
}

bool VocabStore::remove(const QString& word, QString* error)
{
    if (error)
        error->clear();
    const int idx = indexOfWord(word);
    if (idx < 0) {
        if (error)
            *error = QStringLiteral("生词本里没有「%1」。").arg(word.trimmed());
        return false;
    }
    const QList<VocabEntry> backup = m_entries;
    const QJsonArray backupTombstones = m_tombstones;
    const VocabEntry removed = m_entries.at(idx);
    m_entries.removeAt(idx);
    // 写墓碑（word+createdAt 对键，见 syncmerge.h），防同步复活
    m_tombstones.append(QJsonObject{
        {QStringLiteral("word"), removed.word},
        {QStringLiteral("createdAt"), removed.createdAt.toString(Qt::ISODate)},
        {QStringLiteral("deletedAt"),
         QDateTime::currentDateTime().toString(Qt::ISODate)},
    });
    while (m_tombstones.size() > 500)
        m_tombstones.removeAt(0);
    if (!save(error)) {
        m_entries = backup;
        m_tombstones = backupTombstones;
        return false;
    }
    emit changed();
    return true;
}

bool VocabStore::contains(const QString& word) const
{
    return indexOfWord(word) >= 0;
}

VocabEntry VocabStore::find(const QString& word) const
{
    const int idx = indexOfWord(word);
    return idx >= 0 ? m_entries.at(idx) : VocabEntry();
}

QList<VocabEntry> VocabStore::search(const QString& query) const
{
    const QString q = query.trimmed();
    if (q.isEmpty())
        return m_entries;
    QList<VocabEntry> out;
    for (const VocabEntry& e : m_entries) {
        if (e.word.contains(q, Qt::CaseInsensitive)
            || e.meanings.join(QLatin1Char(' ')).contains(q, Qt::CaseInsensitive)
            || e.context.contains(q, Qt::CaseInsensitive))
            out.append(e);
    }
    return out;
}

QList<VocabEntry> VocabStore::dueToday(const QDate& date) const
{
    QList<VocabEntry> out;
    for (const VocabEntry& e : m_entries) {
        if (e.dueDate.isValid() && e.dueDate <= date)
            out.append(e);
    }
    std::sort(out.begin(), out.end(), [](const VocabEntry& a, const VocabEntry& b) {
        if (a.dueDate != b.dueDate)
            return a.dueDate < b.dueDate;
        return a.createdAt < b.createdAt;
    });
    return out;
}

bool VocabStore::grade(const QString& word, VocabGrade g, const QDate& date,
                       QString* error)
{
    if (error)
        error->clear();
    const int idx = indexOfWord(word);
    if (idx < 0) {
        if (error)
            *error = QStringLiteral("生词本里没有「%1」，无法记录复习。")
                         .arg(word.trimmed());
        return false;
    }
    const QList<VocabEntry> backupEntries = m_entries;
    const QMap<QDate, int> backupDays = m_reviewDays;
    VocabEntry& e = m_entries[idx];
    switch (g) {
    case VocabGrade::Know:
        e.repetitions += 1;
        if (e.repetitions == 1)
            e.intervalDays = 1;
        else if (e.repetitions == 2)
            e.intervalDays = 6;
        else
            e.intervalDays = qMax(1, int(std::round(e.intervalDays * e.easeFactor)));
        e.easeFactor = qMin(2.8, e.easeFactor + 0.1);
        e.mastery = qMin(5, e.mastery + 1);
        if (e.intervalDays >= 21)
            e.mastery = 5;
        break;
    case VocabGrade::Fuzzy:
        e.intervalDays = e.intervalDays <= 0
            ? 1
            : qMax(1, int(std::round(e.intervalDays * 1.2)));
        e.easeFactor = qMax(1.3, e.easeFactor - 0.08);
        e.mastery = qMax(e.mastery, 1); // 见过但不熟：至少标记为学习中
        break;
    case VocabGrade::Unknown:
        e.repetitions = 0;
        e.intervalDays = 1;
        e.easeFactor = qMax(1.3, e.easeFactor - 0.2);
        e.mastery = qMax(0, e.mastery - 1);
        break;
    }
    e.reviewCount += 1;
    e.lastReviewedAt = QDateTime::currentDateTime();
    e.updatedAt = e.lastReviewedAt;
    e.dueDate = date.addDays(e.intervalDays);
    m_reviewDays[date] = m_reviewDays.value(date, 0) + 1;
    if (!save(error)) {
        m_entries = backupEntries;
        m_reviewDays = backupDays;
        return false;
    }
    emit changed();
    return true;
}

int VocabStore::todayReviewed(const QDate& date) const
{
    return m_reviewDays.value(date, 0);
}

int VocabStore::masteredCount() const
{
    int n = 0;
    for (const VocabEntry& e : m_entries) {
        if (e.mastery >= 5 || e.intervalDays >= 21)
            ++n;
    }
    return n;
}

int VocabStore::streakDays(const QDate& date) const
{
    QDate d = date;
    if (!m_reviewDays.contains(d))
        d = d.addDays(-1); // 今天还没复习时，连续天数算到昨天，不清零吓人
    int streak = 0;
    while (m_reviewDays.contains(d)) {
        ++streak;
        d = d.addDays(-1);
    }
    return streak;
}

QString VocabStore::csvText() const
{
    QStringList lines;
    lines.append(QStringLiteral(
        "word,phonetic,meanings,example,exampleZh,context,mastery,dueDate,reviewCount"));
    for (const VocabEntry& e : m_entries) {
        const QStringList fields{
            e.word,
            e.phonetic,
            e.meanings.join(QStringLiteral("；")),
            e.example,
            e.exampleZh,
            e.context,
            QString::number(e.mastery),
            e.dueDate.toString(Qt::ISODate),
            QString::number(e.reviewCount),
        };
        QStringList escaped;
        for (const QString& f : fields)
            escaped.append(csvField(f));
        lines.append(escaped.join(QLatin1Char(',')));
    }
    // BOM 让 Excel 正确识别 UTF-8；\r\n 为 CSV 惯例行尾
    return QChar(0xFEFF) + lines.join(QStringLiteral("\r\n"))
        + QStringLiteral("\r\n");
}

QString VocabStore::ankiTsvText() const
{
    QStringList lines;
    for (const VocabEntry& e : m_entries) {
        QString front = e.word;
        if (!e.phonetic.isEmpty())
            front += QStringLiteral("<br>") + e.phonetic;
        QStringList backParts;
        if (!e.meanings.isEmpty())
            backParts.append(e.meanings.join(QStringLiteral("<br>")));
        if (!e.example.isEmpty()) {
            QString ex = e.example;
            if (!e.exampleZh.isEmpty())
                ex += QStringLiteral("<br>") + e.exampleZh;
            backParts.append(ex);
        }
        if (!e.collocations.isEmpty())
            backParts.append(QStringLiteral("搭配：")
                             + e.collocations.join(QStringLiteral("；")));
        if (!e.context.isEmpty())
            backParts.append(QStringLiteral("原句：") + e.context);
        lines.append(ankiField(front) + QLatin1Char('\t')
                     + ankiField(backParts.join(QStringLiteral("<br>")))
                     + QStringLiteral("\tsnaptrans"));
    }
    return lines.join(QLatin1Char('\n'))
        + (lines.isEmpty() ? QString() : QStringLiteral("\n"));
}

bool VocabStore::writeTo(const QString& path, const QString& text, QString* error) const
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = QStringLiteral("导出文件写不了（%1）：%2").arg(path, f.errorString());
        return false;
    }
    f.write(text.toUtf8());
    if (!f.flush()) {
        if (error)
            *error = QStringLiteral("导出文件写失败（%1）：%2").arg(path, f.errorString());
        return false;
    }
    return true;
}

bool VocabStore::exportCsv(const QString& path, QString* error) const
{
    if (error)
        error->clear();
    return writeTo(path, csvText(), error);
}

bool VocabStore::exportAnkiTsv(const QString& path, QString* error) const
{
    if (error)
        error->clear();
    return writeTo(path, ankiTsvText(), error);
}
