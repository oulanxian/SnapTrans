#include "syncmerge.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QSaveFile>

#include <algorithm>

namespace SyncMerge {
namespace {

// 解析一侧文档：空数据 -> 空根对象（isEmptyDoc=true）；损坏/版本过高报错。
bool parseSide(const QByteArray& data, const QString& sideName,
               QJsonObject* root, bool* isEmptyDoc, QString* error)
{
    *isEmptyDoc = data.trimmed().isEmpty();
    if (*isEmptyDoc) {
        *root = QJsonObject();
        return true;
    }
    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseErr);
    if (doc.isNull() || !doc.isObject()) {
        *error = QStringLiteral("%1文件已损坏（JSON 解析失败：%2），已停止合并，未覆盖任何一侧。")
                     .arg(sideName, parseErr.errorString());
        return false;
    }
    const VersionCheck vc = checkJsonVersion(doc.object());
    if (!vc.ok) {
        *error = QStringLiteral("%1文件%2").arg(sideName, vc.error);
        return false;
    }
    *root = doc.object();
    return true;
}

// ISO8601 时间（带或不带毫秒/时区均可）；无效返回空 QDateTime。
QDateTime parseTime(const QJsonValue& v)
{
    const QString s = v.toString();
    if (s.isEmpty())
        return {};
    QDateTime t = QDateTime::fromString(s, Qt::ISODateWithMs);
    if (!t.isValid())
        t = QDateTime::fromString(s, Qt::ISODate);
    return t;
}

// 条目最后修改时间：updatedAt -> lastReviewedAt -> createdAt。
QDateTime entryUpdatedAt(const QJsonObject& e)
{
    QDateTime t = parseTime(e.value(QStringLiteral("updatedAt")));
    if (!t.isValid())
        t = parseTime(e.value(QStringLiteral("lastReviewedAt")));
    if (!t.isValid())
        t = parseTime(e.value(QStringLiteral("createdAt")));
    return t;
}

// 条目键：id 优先；vocab 无 id 时 word(小写) + createdAt；history 只用 id
// （id 为空的条目返回空键，合并时丢弃——无键条目无法去重，保留只会增殖）。
QString entryKey(const QJsonObject& e, bool vocabStyle)
{
    const QString id = e.value(QStringLiteral("id")).toString().trimmed();
    if (!id.isEmpty())
        return QStringLiteral("id:") + id;
    if (!vocabStyle)
        return QString();
    const QString word = e.value(QStringLiteral("word")).toString().trimmed();
    if (word.isEmpty())
        return QString();
    return QStringLiteral("word:") + word.toLower() + QLatin1Char('|')
           + e.value(QStringLiteral("createdAt")).toString();
}

QDateTime tombstoneTime(const QJsonObject& t)
{
    QDateTime d = parseTime(t.value(QStringLiteral("deletedAt")));
    if (!d.isValid())
        d = parseTime(t.value(QStringLiteral("updatedAt")));
    return d;
}

// 条目规范化字节（冲突时字典序裁决，保证双边收敛到同一胜者）。
QByteArray canonical(const QJsonObject& o)
{
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

struct Side {
    QJsonObject root;
    bool emptyDoc = true;
    QHash<QString, QJsonObject> entries;    // key -> 条目（deleted 条目不进这里）
    QHash<QString, QJsonObject> tombstones; // key -> tombstone
};

Side collectSide(const QJsonObject& root, bool emptyDoc, bool vocabStyle)
{
    Side s;
    s.root = root;
    s.emptyDoc = emptyDoc;
    auto addTombstone = [&s, vocabStyle](const QJsonObject& t) {
        const QString key = entryKey(t, vocabStyle);
        if (key.isEmpty())
            return;
        const auto it = s.tombstones.constFind(key);
        if (it == s.tombstones.constEnd()
            || tombstoneTime(t) > tombstoneTime(it.value()))
            s.tombstones.insert(key, t);
    };
    for (const QJsonValue& v : root.value(QStringLiteral("entries")).toArray()) {
        const QJsonObject e = v.toObject();
        const QString key = entryKey(e, vocabStyle);
        if (key.isEmpty())
            continue;
        if (e.value(QStringLiteral("deleted")).toBool()) {
            // 条目自带墓碑标记：转成 tombstone 参与裁决，不作为活条目。
            QJsonObject t = e;
            if (!t.contains(QStringLiteral("deletedAt")))
                t.insert(QStringLiteral("deletedAt"),
                         e.value(QStringLiteral("updatedAt")));
            addTombstone(t);
            continue;
        }
        const auto it = s.entries.constFind(key);
        if (it == s.entries.constEnd()
            || entryUpdatedAt(e) > entryUpdatedAt(it.value())
            || (entryUpdatedAt(e) == entryUpdatedAt(it.value())
                && canonical(e) > canonical(it.value())))
            s.entries.insert(key, e);
    }
    for (const QString& field : {QStringLiteral("tombstones"),
                                 QStringLiteral("deleted")}) {
        for (const QJsonValue& v : root.value(field).toArray())
            addTombstone(v.toObject());
    }
    return s;
}

MergeResult mergeEntries(const QByteArray& local, const QByteArray& remote,
                         bool vocabStyle)
{
    MergeResult result;
    QJsonObject localRoot, remoteRoot;
    bool localEmpty = true, remoteEmpty = true;
    if (!parseSide(local, QStringLiteral("本地"), &localRoot, &localEmpty,
                   &result.error))
        return result;
    if (!parseSide(remote, QStringLiteral("远程"), &remoteRoot, &remoteEmpty,
                   &result.error))
        return result;

    const Side L = collectSide(localRoot, localEmpty, vocabStyle);
    const Side R = collectSide(remoteRoot, remoteEmpty, vocabStyle);

    // tombstone 并集：同键取 deletedAt 新者。
    QHash<QString, QJsonObject> tombs = L.tombstones;
    for (auto it = R.tombstones.constBegin(); it != R.tombstones.constEnd(); ++it) {
        const auto cur = tombs.constFind(it.key());
        if (cur == tombs.constEnd()
            || tombstoneTime(it.value()) > tombstoneTime(cur.value()))
            tombs.insert(it.key(), it.value());
    }

    // 条目并集：同键 updatedAt 新者胜；同刻不同内容记冲突、字典序裁决。
    QHash<QString, QJsonObject> merged = L.entries;
    for (auto it = R.entries.constBegin(); it != R.entries.constEnd(); ++it) {
        const auto cur = merged.constFind(it.key());
        if (cur == merged.constEnd()) {
            merged.insert(it.key(), it.value());
            continue;
        }
        if (cur.value() == it.value())
            continue;
        const QDateTime lt = entryUpdatedAt(cur.value());
        const QDateTime rt = entryUpdatedAt(it.value());
        if (rt > lt) {
            merged.insert(it.key(), it.value());
        } else if (rt == lt) {
            ++result.conflicts;
            if (canonical(it.value()) > canonical(cur.value()))
                merged.insert(it.key(), it.value());
        }
    }

    // tombstone 裁决：deletedAt >= 条目 updatedAt 删条目；条目更新则
    // 视为删后重加，移除 tombstone。无对应条目的 tombstone 保留，
    // 防止更旧设备日后把条目带回来（防复活）。
    for (auto it = tombs.begin(); it != tombs.end();) {
        const auto entry = merged.constFind(it.key());
        if (entry == merged.constEnd()) {
            ++it;
            continue;
        }
        if (tombstoneTime(it.value()) >= entryUpdatedAt(entry.value())) {
            merged.remove(it.key());
            ++result.tombstonesApplied;
            ++it;
        } else {
            it = tombs.erase(it);
        }
    }

    // 相对本地的变化数：新增/内容变化/被删。
    int changed = 0;
    for (auto it = merged.constBegin(); it != merged.constEnd(); ++it) {
        const auto cur = L.entries.constFind(it.key());
        if (cur == L.entries.constEnd() || cur.value() != it.value())
            ++changed;
    }
    for (auto it = L.entries.constBegin(); it != L.entries.constEnd(); ++it) {
        if (!merged.contains(it.key()))
            ++changed;
    }
    result.mergedEntries = changed;

    // 组装根对象：未知字段并集（本地优先，远程补缺），已知字段重写。
    QJsonObject root = L.root;
    for (auto it = R.root.constBegin(); it != R.root.constEnd(); ++it) {
        if (!root.contains(it.key()))
            root.insert(it.key(), it.value());
    }
    const int version = std::max({L.root.value(QStringLiteral("version")).toInt(0),
                                  R.root.value(QStringLiteral("version")).toInt(0), 1});
    root.insert(QStringLiteral("version"), version);
    root.remove(QStringLiteral("deleted")); // 旧别名字段统一收敛到 tombstones

    QList<QJsonObject> entries = merged.values();
    std::sort(entries.begin(), entries.end(),
              [vocabStyle](const QJsonObject& a, const QJsonObject& b) {
                  const QDateTime ta = parseTime(a.value(QStringLiteral("createdAt")));
                  const QDateTime tb = parseTime(b.value(QStringLiteral("createdAt")));
                  if (ta != tb)
                      return vocabStyle ? ta < tb : ta > tb;
                  const QString ka = entryKey(a, vocabStyle);
                  const QString kb = entryKey(b, vocabStyle);
                  return vocabStyle ? ka < kb : ka > kb;
              });
    QJsonArray entryArr;
    for (const QJsonObject& e : entries)
        entryArr.append(e);
    root.insert(QStringLiteral("entries"), entryArr);

    if (tombs.isEmpty()) {
        root.remove(QStringLiteral("tombstones"));
    } else {
        QList<QJsonObject> tombList = tombs.values();
        std::sort(tombList.begin(), tombList.end(),
                  [vocabStyle](const QJsonObject& a, const QJsonObject& b) {
                      return entryKey(a, vocabStyle) < entryKey(b, vocabStyle);
                  });
        QJsonArray tombArr;
        for (const QJsonObject& t : tombList)
            tombArr.append(t);
        root.insert(QStringLiteral("tombstones"), tombArr);
    }

    if (vocabStyle) {
        // reviewDays：按日期取最大值（复习计数只增不减）。
        QJsonObject days = L.root.value(QStringLiteral("reviewDays")).toObject();
        const QJsonObject remoteDays =
            R.root.value(QStringLiteral("reviewDays")).toObject();
        for (auto it = remoteDays.constBegin(); it != remoteDays.constEnd(); ++it) {
            if (it.value().toInt(0) > days.value(it.key()).toInt(0))
                days.insert(it.key(), it.value());
        }
        if (!days.isEmpty() || root.contains(QStringLiteral("reviewDays")))
            root.insert(QStringLiteral("reviewDays"), days);
    }

    result.data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    return result;
}

} // namespace

bool atomicWriteFile(const QString& path, const QByteArray& data, QString* error)
{
    if (error)
        error->clear();
    const QString dir = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(dir)) {
        if (error)
            *error = QStringLiteral("目录建不了：%1").arg(dir);
        return false;
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = QStringLiteral("文件写不了（%1）：%2").arg(path, f.errorString());
        return false;
    }
    if (f.write(data) != data.size()) {
        const QString why = f.errorString();
        f.cancelWriting();
        if (error)
            *error = QStringLiteral("文件写入中断（%1）：%2，旧文件未被改动。")
                         .arg(path, why);
        return false;
    }
    if (!f.commit()) {
        if (error)
            *error = QStringLiteral("文件保存失败（%1）：%2，旧文件未被改动。")
                         .arg(path, f.errorString());
        return false;
    }
    return true;
}

VersionCheck checkJsonVersion(const QByteArray& data, int maxSupported)
{
    VersionCheck vc;
    if (data.trimmed().isEmpty()) {
        vc.ok = true; // 空数据 = 文件不存在，按空文档处理
        vc.version = 0;
        return vc;
    }
    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseErr);
    if (doc.isNull() || !doc.isObject()) {
        vc.error = QStringLiteral("JSON 解析失败：%1").arg(parseErr.errorString());
        return vc;
    }
    return checkJsonVersion(doc.object(), maxSupported);
}

VersionCheck checkJsonVersion(const QJsonObject& root, int maxSupported)
{
    VersionCheck vc;
    const QJsonValue v = root.value(QStringLiteral("version"));
    if (v.isUndefined()) {
        vc.error = QStringLiteral("缺少 version 字段，无法确认格式版本，已拒绝处理。");
        return vc;
    }
    if (!v.isDouble() || v.toDouble() != int(v.toDouble()) || v.toInt() < 1) {
        vc.error = QStringLiteral("version 字段不是正整数（%1），已拒绝处理。")
                       .arg(v.toVariant().toString());
        return vc;
    }
    vc.version = v.toInt();
    if (vc.version > maxSupported) {
        vc.error = QStringLiteral("格式版本为 %1，高于本程序支持的 %2"
                                  "（多半由更新版 SnapTrans 写入），已拒绝合并/覆盖，"
                                  "请先升级本机 SnapTrans。")
                       .arg(vc.version)
                       .arg(maxSupported);
        return vc;
    }
    vc.ok = true;
    return vc;
}

MergeResult mergeVocabJson(const QByteArray& local, const QByteArray& remote)
{
    return mergeEntries(local, remote, /*vocabStyle=*/true);
}

MergeResult mergeHistoryIndexJson(const QByteArray& local, const QByteArray& remote)
{
    return mergeEntries(local, remote, /*vocabStyle=*/false);
}

QString sha256Hex(const QByteArray& data)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

WholeFileDecision decideWholeFile(const QByteArray& local, const QByteArray& remote,
                                  const QDateTime& localModified,
                                  const QDateTime& remoteModified,
                                  const QString& baselineHash)
{
    WholeFileDecision d;
    if (local == remote) {
        d.winner = WholeFileWinner::Identical;
        d.reason = QStringLiteral("两边内容相同，无需传输。");
        return d;
    }
    const bool hasBaseline = !baselineHash.isEmpty();
    const bool localChanged = !hasBaseline || sha256Hex(local) != baselineHash;
    const bool remoteChanged = !hasBaseline || sha256Hex(remote) != baselineHash;

    if (hasBaseline && localChanged && !remoteChanged) {
        d.winner = WholeFileWinner::Local;
        d.reason = QStringLiteral("只有本地相对上次同步有改动，上传本地版。");
        return d;
    }
    if (hasBaseline && remoteChanged && !localChanged) {
        d.winner = WholeFileWinner::Remote;
        d.reason = QStringLiteral("只有远程相对上次同步有改动，下载远程版。");
        return d;
    }
    // 双边都改过（或无基线无法证明）：按修改时间裁决，败方备份。
    d.conflict = true;
    if (remoteModified.isValid() && localModified.isValid()
        && remoteModified > localModified) {
        d.winner = WholeFileWinner::Remote;
        d.reason = QStringLiteral("两边都改过，远程修改时间（%1）较新，采用远程版，"
                                  "本地版另存冲突备份。")
                       .arg(remoteModified.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    } else if (localModified.isValid() && remoteModified.isValid()
               && localModified > remoteModified) {
        d.winner = WholeFileWinner::Local;
        d.reason = QStringLiteral("两边都改过，本地修改时间（%1）较新，采用本地版，"
                                  "远程版另存冲突备份。")
                       .arg(localModified.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    } else {
        d.winner = WholeFileWinner::Local;
        d.reason = QStringLiteral("两边内容不同且修改时间缺失或相同，保留本地版，"
                                  "远程版另存冲突备份。");
    }
    return d;
}

} // namespace SyncMerge
