#pragma once
#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QList>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

// 生词本数据层（模块E）：落盘 JSON + SM-2 简化复习调度 + 导出。
//
// 集成说明（供划词 / 精灵 / 托盘接入方）：
//   1) CMake 的 SNAPTRANS_SOURCES 追加 src/vocabstore.cpp src/vocabui.cpp
//      （头文件随 SNAPTRANS_HEADERS 或 AUTOMOC 自动处理，二选一与现有文件一致）。
//   2) 全局只建一个 VocabStore（建议 AppController 持有），构造后调 load()；
//      划词收藏、VocabPanel、托盘「今日待复习 N」共用同一实例，靠 changed()
//      信号刷新各自 UI，不要各建一份（会互相覆盖落盘）。
//   3) 默认落盘路径 defaultFilePath() = AppDataLocation/vocab.json；
//      便携模式若要跟 config.ini 同目录，集成方把路径传进构造函数即可。
//   4) 所有写操作（add/remove/grade）成功后自动 save() 并发 changed()；
//      save 失败时操作回滚内存状态并返回 false，error 给中文原因。

// 一条生词。meanings/collocations/forms 为多行列表（每项一条，含词性前缀
// 如 "n. 苹果"）；mastery 0~5（0 新词，5 已掌握）；intervalDays 为当前
// 复习间隔天数；easeFactor 为 SM-2 难度系数（1.3~2.8，初始 2.5）。
struct VocabEntry {
    QString word;
    QString phonetic;        // 音标，如 /ˈæpl/，可空
    QStringList meanings;    // 义项列表
    QString example;         // 例句（原文语言）
    QString exampleZh;       // 例句译文
    QString context;         // 收藏时的原句（划词上下文），可空
    QStringList collocations; // 搭配，如 "make a decision"
    QStringList forms;        // 词形变化，如 "过去式 made"
    QString aiNote;           // AI 讲解（记忆法/辨析），可空
    QDateTime createdAt;
    int mastery = 0;          // 0~5
    int intervalDays = 0;     // 0 = 尚未复习过
    double easeFactor = 2.5;
    QDate dueDate;            // 下次到期日；新词为收藏当天（立即可复习）
    int reviewCount = 0;
    int repetitions = 0;      // SM-2 连续答对次数（不认识时清零）
    QDateTime lastReviewedAt;
    QDateTime updatedAt;      // 最后修改时间（云同步条目级合并新者胜，见 syncmerge.h）

    bool isValid() const { return !word.trimmed().isEmpty(); }
    // 主释义（列表/选择题用）：第一条义项，无则空串
    QString primaryMeaning() const
    {
        return meanings.isEmpty() ? QString() : meanings.first();
    }
};

// 复习自评三档（对应 SM-2 quality：认识=5，模糊=3，不认识=1）
enum class VocabGrade { Know, Fuzzy, Unknown };

class VocabStore : public QObject
{
    Q_OBJECT
public:
    // filePath 为空时用 defaultFilePath()。构造不读盘，集成方显式调 load()，
    // 以便把读盘错误展示给用户而不是静默吞掉。
    explicit VocabStore(const QString& filePath = QString(), QObject* parent = nullptr);

    static QString defaultFilePath(); // AppDataLocation/vocab.json
    QString filePath() const { return m_filePath; }

    // 读盘：文件不存在 = 空生词本，返回 true。JSON 损坏/不可读返回 false
    // 并在 error 给原因，此时内存保持原样（不清空、不覆盖坏文件），
    // 集成方应提示用户备份后处理，不要直接 save() 把坏文件冲掉。
    bool load(QString* error = nullptr);
    // 原子落盘（QSaveFile：先写临时文件再替换，断电不丢旧数据）。
    bool save(QString* error = nullptr) const;

    // 收藏一条生词。word 大小写不敏感去重：已存在时合并更新非空字段
    // （释义/例句/搭配等以新值为准，context 非空时覆盖），保留原有
    // 复习进度（mastery/interval/ease/due/reviewCount 不重置），返回 true。
    // entry.word 为空返回 false。createdAt 为空时填当前时间，
    // dueDate 无效时填今天。
    bool add(const VocabEntry& entry, QString* error = nullptr);
    bool remove(const QString& word, QString* error = nullptr);
    bool contains(const QString& word) const;
    // 按 word 查（大小写不敏感）；未找到返回 word 为空的条目，用 isValid() 判断。
    VocabEntry find(const QString& word) const;

    QList<VocabEntry> entries() const { return m_entries; } // 按收藏时间升序
    int count() const { return m_entries.size(); }
    // 模糊搜索：word / meanings / context 任一包含 query（大小写不敏感）；
    // query 为空返回全部。
    QList<VocabEntry> search(const QString& query) const;
    // 到期条目：dueDate <= date（默认今天），按 dueDate、createdAt 升序，
    // 即最逾期者先复习。
    QList<VocabEntry> dueToday(const QDate& date = QDate::currentDate()) const;
    int dueCount(const QDate& date = QDate::currentDate()) const
    {
        return dueToday(date).size();
    }

    // SM-2 简化调度，date 为复习日（默认今天，可注入做单测）：
    //   认识  ：repetitions+1；间隔 1 → 6 → 上次间隔×ease（四舍五入，至少 1）；
    //           ease +0.1（上限 2.8）；mastery +1（上限 5，间隔≥21 天直接 5）。
    //   模糊  ：间隔 = max(1, 上次间隔×1.2)（新词为 1）；ease -0.08（下限 1.3）；
    //           repetitions 不变；mastery 不变（新词至少升到 1 表示见过）。
    //   不认识：repetitions 清零；间隔 1（明天再来，本次会话内由 UI 决定是否重排）；
    //           ease -0.2（下限 1.3）；mastery -1（下限 0）。
    // 三档都 reviewCount+1、lastReviewedAt=现在、dueDate=date+intervalDays，
    // 并记入当日复习计数（todayReviewed/streakDays 的依据，随 JSON 落盘）。
    // word 不存在返回 false。
    bool grade(const QString& word, VocabGrade g,
               const QDate& date = QDate::currentDate(), QString* error = nullptr);

    // ---- 统计 ----
    int todayReviewed(const QDate& date = QDate::currentDate()) const; // 当日复习次数
    int masteredCount() const; // mastery>=5 或 intervalDays>=21 的条数
    // 连续复习天数：从 date（或 date 前一天，若今天还没复习）往前数
    // 有复习记录的连续自然日；从未复习为 0。
    int streakDays(const QDate& date = QDate::currentDate()) const;

    // ---- 导出 ----
    // CSV：表头 word,phonetic,meanings,example,exampleZh,context,mastery,
    // dueDate,reviewCount；多值字段以 "；" 连接，含逗号/引号/换行的字段按
    // RFC4180 加引号转义。带 UTF-8 BOM，Excel 直接打开不乱码。
    QString csvText() const;
    // Anki 导入 TSV：每行 正面(word+音标) \t 背面(释义/例句/搭配) \t 标签
    // snaptrans；字段内 tab/换行转 <br>。Anki 导入时选「字段以 Tab 分隔」、
    // 允许 HTML 即可。
    QString ankiTsvText() const;
    bool exportCsv(const QString& path, QString* error = nullptr) const;
    bool exportAnkiTsv(const QString& path, QString* error = nullptr) const;

signals:
    void changed(); // add/remove/grade/load 成功后发出，UI 据此刷新列表与统计

private:
    int indexOfWord(const QString& word) const; // 大小写不敏感，未找到 -1
    bool writeTo(const QString& path, const QString& text, QString* error) const;

    QString m_filePath;
    QList<VocabEntry> m_entries;
    // 删除墓碑（syncmerge.h 格式）：remove 时追加、load/save 原样保留，
    // 防 WebDAV 同步把已删生词从远程旧副本复活。上限 500 条，超限丢最旧。
    QJsonArray m_tombstones;
    QMap<QDate, int> m_reviewDays; // 日期 -> 当日复习次数（统计/连续天数）
};
