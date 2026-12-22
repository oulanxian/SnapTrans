#pragma once
#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QString>

// 本地持久化规范 + 云同步合并策略（模块F，纯函数层，不联网、不依赖
// VocabStore / Glossary / CaptureHistory 的类，只按 JSON 文件格式工作）。
//
// 持久化规范（各数据文件共同遵守，现有 vocab/glossary/history 已符合）：
//   1) 根对象带整数 "version" 字段；读到高于本程序支持的版本必须拒绝
//      合并/覆盖（checkJsonVersion），避免旧版程序把新版数据冲掉。
//   2) 落盘走 atomicWriteFile（QSaveFile 临时文件 + 原子替换），
//      写一半崩溃/断电不毁旧文件；目录不存在自动创建。
//   3) 条目级合并的文件（vocab / history index）条目带稳定 id 或
//      word+createdAt 复合键、updatedAt（ISO8601）标记最后修改；
//      删除以 tombstone 记录（见下），否则另一台设备的旧副本会在
//      同步时把已删条目“复活”。
//   4) 整文件合并的文件（glossary / config.ini）以文件修改时间
//      新者胜；双边都改过（相对上次同步基线）时判冲突，败方另存
//      .conflict-<时间戳> 备份，绝不静默丢数据（decideWholeFile +
//      SyncEngine 执行备份）。
//
// tombstone 格式（vocab.json / index.json 根对象新增字段，旧版程序
// 读 JSON 时忽略未知字段，向后兼容，version 仍为 1）：
//   "tombstones": [
//     {"id": "...", "word": "apple", "createdAt": "<ISO8601>",
//      "deletedAt": "<ISO8601>"}   // vocab：id 可空，用 word+createdAt 对键
//     {"id": "...", "deletedAt": "<ISO8601>"}  // history：只用 id
//   ]
// 注意：现有 VocabStore::remove / CaptureHistory::remove 尚未写
// tombstone（不在本模块可改文件范围内）。在它们补上之前，本地删除
// 的生词/历史条目同步后可能被远程旧副本带回；合并函数已完整支持
// tombstone，集成方在 remove 里追加一条 tombstone 即可生效。
// 条目也可自带 "deleted": true + "updatedAt" 表示墓碑，合并时等价处理。
namespace SyncMerge {

// 本模块能安全合并的最高 JSON version。将来格式升级时先在这里放行，
// 并保证 merge* 对新字段不丢数据（未知根字段/条目字段原样保留）。
inline constexpr int kMaxSupportedVersion = 1;

// 原子写文件：自动建目录，QSaveFile 写临时文件后 commit 原子替换。
// 失败返回 false 并在 error 给中文原因（路径 + 系统错误），旧文件完好。
bool atomicWriteFile(const QString& path, const QByteArray& data,
                     QString* error = nullptr);

struct VersionCheck {
    bool ok = false;
    int version = 0;   // 文件声明的 version；缺失时为 0
    QString error;     // ok=false 时的中文原因
};
// 校验 JSON 字节流的根 "version" 字段：
//   - 空数据视为“文件不存在”，ok=true、version=0（同步时按空文档合并）；
//   - JSON 损坏 / 根不是对象 / version 非整数或 <1：ok=false；
//   - version > maxSupported：ok=false（拒绝用旧程序合并新格式）。
VersionCheck checkJsonVersion(const QByteArray& data,
                              int maxSupported = kMaxSupportedVersion);
// 同上，入参为已解析的根对象（空对象视为 version 缺失，ok=false，
// 除非调用方自行把“空文档”在外层短路）。
VersionCheck checkJsonVersion(const QJsonObject& root,
                              int maxSupported = kMaxSupportedVersion);

struct MergeResult {
    QByteArray data;          // 合并后的 JSON（Indented）；失败时为空
    int mergedEntries = 0;    // 相对本地发生变化的条目数（新增/更新/删除）
    int conflicts = 0;        // 同键同 updatedAt 但内容不同、靠确定性规则裁决的条目数
    int tombstonesApplied = 0; // 本次真正压掉条目的 tombstone 数
    QString error;            // 非空 = 合并失败，调用方不得用 data 覆盖任何一侧
    bool ok() const { return error.isEmpty(); }
};

// 生词本合并（vocab.json，格式见 vocabstore.h：
// {version, entries[], reviewDays{日期:次数}}）：
//   - 条目键：id 非空用 id，否则 word（大小写不敏感）+ createdAt；
//   - 同键取 updatedAt 新者（缺失时依次回退 lastReviewedAt、createdAt）；
//     时间相同但内容不同记一次 conflict，按条目 JSON 字典序取大者，
//     保证两台设备独立合并得到同一结果（收敛）；
//   - tombstone 与条目同键：deletedAt >= 条目 updatedAt 时条目被删、
//     tombstone 保留；条目更新（删后重加）则条目胜、tombstone 移除；
//   - reviewDays 按日期取两边最大值；未知根字段两边并集（本地优先，
//     远程只补缺失），未知条目字段随胜出条目原样保留；
//   - 输出 entries 按 createdAt、word 升序（与 VocabStore 顺序一致），
//     version 取两边较大者（不超过 kMaxSupportedVersion，否则报错）。
// 任一侧为空数据按空文档处理；任一侧 JSON 损坏/版本过高返回 error，
// 不产生 data（宁可同步失败也不覆盖好数据）。
MergeResult mergeVocabJson(const QByteArray& local, const QByteArray& remote);

// 截图历史索引合并（history/index.json，格式见 capturehistory.h：
// {version, entries[{id, createdAt, source, width, height, file, thumb}]}）：
// 规则同 mergeVocabJson，条目键只用 id，输出按 createdAt 降序
// （新→旧，与 CaptureHistory 一致）。
// 注意：只同步索引、不含 PNG 原图/缩略图；远程独有条目落到本地后，
// 因原图文件不存在会被 CaptureHistory 加载时丢弃——见 cloudsync.h
// 的限制说明。tombstone 仍可防止已删条目在索引层复活。
MergeResult mergeHistoryIndexJson(const QByteArray& local, const QByteArray& remote);

// ---- 整文件新者胜（glossary.json / config.ini）----
enum class WholeFileWinner { Identical, Local, Remote };
struct WholeFileDecision {
    WholeFileWinner winner = WholeFileWinner::Identical;
    bool conflict = false; // 双边相对基线都改过且内容不同：败方需备份
    QString reason;        // 中文裁决理由（进 SyncReport.details / 日志）
};
// 纯函数裁决，不读盘：
//   - 两边字节相同 -> Identical；
//   - baselineHash 为上次同步成功时该文件的 SHA-256（十六进制，
//     SyncEngine 状态文件保存）；为空表示无基线（首次同步）：
//     此时内容不同即判 conflict（无法证明哪边是“没改过的”），
//     胜负仍按修改时间；
//   - 只有一边相对基线变了 -> 变的那边胜，不算冲突（正常单向更新）；
//   - 双边都变了 -> 修改时间新者胜，conflict=true，调用方把败方
//     另存 .conflict-<yyyyMMdd-HHmmss> 后再覆盖；
//   - 修改时间缺失/相同且内容不同 -> 本地胜（不拿远程未知时间覆盖
//     本机数据），conflict=true。
WholeFileDecision decideWholeFile(const QByteArray& local, const QByteArray& remote,
                                  const QDateTime& localModified,
                                  const QDateTime& remoteModified,
                                  const QString& baselineHash = QString());

// SHA-256 十六进制摘要（基线比对用，decideWholeFile 内部同款）。
QString sha256Hex(const QByteArray& data);

} // namespace SyncMerge
