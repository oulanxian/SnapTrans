#pragma once
#include <QList>
#include <QObject>
#include <QString>
#include <QWidget>

// 术语表：源术语 -> 目标译法的词对维护、JSON 持久化（AppData 目录）、
// 翻译前术语清单（applyBefore，供 AI 提示词注入）与译文后强制替换
// （applyAfter，修正译文中残留的源术语）。
//
// 匹配规则（applyBefore 命中判定与 applyAfter 替换共用）：
// - 只处理 enabled 且 source/target 均非空的词条；
// - 大小写敏感按词条的 caseSensitive（默认不敏感）；
// - 源术语以 ASCII 字母/数字开头或结尾时要求词边界：相邻字符不能是
//   ASCII 字母/数字/下划线，避免 "cat" 误伤 "category"；
//   中日韩等无词边界文字直接子串匹配；
// - applyAfter 单遍扫描、长术语优先，替换结果不再被二次替换。

struct GlossaryEntry {
    QString source;            // 源术语（原文中的写法）
    QString target;            // 目标译法（译文中应出现的写法）
    QString note;              // 备注（可选，不参与匹配）
    bool caseSensitive = false;
    bool enabled = true;
    bool operator==(const GlossaryEntry& o) const
    {
        return source == o.source && target == o.target && note == o.note
               && caseSensitive == o.caseSensitive && enabled == o.enabled;
    }
};

class Glossary : public QObject
{
    Q_OBJECT
public:
    explicit Glossary(QObject* parent = nullptr);

    // 持久化文件：<AppData>/glossary.json（AppData 不可用时回退
    // ~/.snaptrans/glossary.json）；环境变量 SNAPTRANS_GLOSSARY 可指定
    // 完整路径（测试隔离用）。JSON 格式：
    // {"version":1,"entries":[{"source","target","note",
    //                          "caseSensitive","enabled"}, ...]}
    static QString defaultPath();

    const QList<GlossaryEntry>& entries() const { return m_entries; }
    int count() const { return int(m_entries.size()); }
    // 整体替换（自动剔除 source 为空的词条并 trim）；不自动落盘
    void setEntries(const QList<GlossaryEntry>& entries);
    // 新增或更新：source 相同（按词条大小写规则比较）视为同一词条并覆盖。
    // 返回词条下标；source/target 为空返回 -1。不自动落盘。
    int upsert(const GlossaryEntry& entry);
    void removeAt(int index);
    void clear();

    // 从文件加载（path 为空用 defaultPath()）。文件不存在视为空表、返回
    // true；解析失败返回 false 并在 error 给出原因（现有词条保持不变）。
    bool load(const QString& path = QString(), QString* error = nullptr);
    // 原子写入（QSaveFile），自动创建目录。失败返回 false + error。
    bool save(const QString& path = QString(), QString* error = nullptr) const;

    // 原文中命中的可用词条（按 source 长度降序，与 applyAfter 顺序一致）
    QList<GlossaryEntry> matchedEntries(const QString& sourceText) const;

    // 翻译前：生成给 AI 引擎提示词的术语清单文本，只含原文中命中的词条；
    // 无命中返回空串。格式：
    //   翻译时请严格使用以下术语对照（原文 → 译文）：
    //   - <source> → <target>
    // Translator::translate 的 glossaryHint 参数即传此文本（AI 系统提示 /
    // 本地模型提示注入）；无提示通道的引擎靠 applyAfter 在译文后强制修正。
    QString applyBefore(const QString& sourceText) const;

    // 翻译后：把译文中残留的源术语替换为目标译法。
    // replacedCount 非空时回填实际替换次数。
    QString applyAfter(const QString& translated, int* replacedCount = nullptr) const;

    // 纯函数版（可单测，不依赖实例状态）
    static QList<GlossaryEntry> matchIn(const QList<GlossaryEntry>& entries,
                                        const QString& sourceText);
    static QString applyAfterTo(const QList<GlossaryEntry>& entries,
                                const QString& translated,
                                int* replacedCount = nullptr);

    // 集成便捷入口：enabled=false（设置 glossaryEnabled 关）时直接返回
    // 空/原文，不读盘；开启时现读 defaultPath()（术语编辑/云同步后立即
    // 生效，不依赖各窗口的 Glossary 实例刷新）。hits 回填命中词条数。
    static QString hintForText(const QString& sourceText, bool enabled,
                               int* hits = nullptr);
    static QString fixTranslated(const QString& translated, bool enabled,
                                 int* replacedCount = nullptr);

signals:
    void changed(); // 词条被 setEntries/upsert/removeAt/clear/load 修改后发出

private:
    QList<GlossaryEntry> m_entries;
};

class QLabel;
class QLineEdit;
class QTableWidget;

// 术语表编辑器：表格增删改（原文/译文/备注可直接编辑，大小写敏感与
// 启用为勾选列），每次有效修改自动保存到 defaultPath() 并发出 saved()。
// source 或 target 为空的行视为未完成：不落盘、状态行提示补全；
// source 重复的行只保留第一条并在状态行说明。关闭窗口不丢失（已自动保存）。
class GlossaryEditor : public QWidget
{
    Q_OBJECT
public:
    explicit GlossaryEditor(QWidget* parent = nullptr);

    // 重新从磁盘加载并刷新表格（外部改过文件时调用）
    void reload();

signals:
    void saved(); // 已成功写入 glossary.json

private:
    void rebuildTable();
    void commitFromTable(); // 表格 -> Glossary -> 落盘 -> 状态行
    void addRow();
    void deleteSelectedRows();
    void setStatus(const QString& text, bool error = false);

    Glossary m_glossary;
    QTableWidget* m_table = nullptr;
    QLineEdit* m_filter = nullptr;
    QLabel* m_status = nullptr;
    bool m_rebuilding = false; // 程序填充表格时抑制 itemChanged
};
