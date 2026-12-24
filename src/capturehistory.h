#pragma once
#include <QDateTime>
#include <QJsonArray>
#include <QImage>
#include <QList>
#include <QObject>
#include <QSize>
#include <QString>
#include <QWidget>

class QFrame;
class QGridLayout;
class QLabel;
class QPushButton;
class QScrollArea;

// ---------------------------------------------------------------------------
// CaptureHistory：截图历史的落盘索引。
//
// 存储布局（默认目录 = QStandardPaths::AppDataLocation + "/history"，
// AppData 不可用时回退 ~/.snaptrans/history，与 AppSettings 的回退一致）：
//   <id>.png        原图 PNG
//   <id>_thumb.png  缩略图 PNG（等比缩放至 320×240 内，HiDPI 面板够用）
//   index.json      索引（version + entries[]，只存文件名，目录可整体搬移）
//
// 条目顺序恒为新→旧。超过上限时 prune() 删除最旧条目及其文件。
// 仅限 GUI 线程使用（与其它窗口类一致），不做跨线程同步。
// ---------------------------------------------------------------------------
class CaptureHistory : public QObject
{
    Q_OBJECT
public:
    struct Entry {
        QString id;              // 唯一 id（时间戳 + 随机后缀），也是文件名前缀
        QDateTime createdAt;     // 加入历史的时间（本地时区）
        QString source;          // 来源标记，如 "capture" / "pin" / "ocr"，可为空
        QSize size;              // 原图像素尺寸
        QString filePath;        // 原图 PNG 绝对路径
        QString thumbnailPath;   // 缩略图 PNG 绝对路径（生成失败时为空）
    };

    static constexpr int kDefaultLimit = 50;

    // 默认目录（AppData/history）；构造时即加载已有索引，
    // 索引中原图文件已丢失的条目会被丢弃，超限部分会被 prune。
    explicit CaptureHistory(QObject* parent = nullptr);
    // 指定目录（测试 / 便携模式用），其余行为同上。
    CaptureHistory(const QString& directory, QObject* parent = nullptr);

    QString directory() const { return m_dir; }

    // 上限：默认 50；<=0 表示不限。setLimit 后立即 prune。
    int limit() const { return m_limit; }
    void setLimit(int limit);

    // 全部条目，新→旧。
    QList<Entry> entries() const { return m_entries; }
    int count() const { return m_entries.size(); }
    bool contains(const QString& id) const;

    // 加入一张图：写原图 + 缩略图 + 索引，成功返回新条目 id，
    // 空图或写盘失败返回空串（不留半成品文件）。加入后自动 prune。
    QString add(const QImage& image, const QString& source = QString());

    // 删除单条（文件 + 索引）；id 不存在返回 false。
    bool remove(const QString& id);
    // 清空全部条目与文件（保留目录与空索引）。
    void clear();
    // 按当前上限裁剪最旧条目；上限不限或未超限时无操作。
    void prune();

    // 重新从磁盘读索引（云同步合并后调用），并按上限裁剪、发 changed()。
    void reload();

    // 按 id 读回原图 / 缩略图；id 不存在或文件损坏返回空 QImage。
    // 缩略图缺失时 loadThumbnail 回退为原图等比缩放结果。
    QImage loadImage(const QString& id) const;
    QImage loadThumbnail(const QString& id) const;

signals:
    // 条目集合发生变化（add / remove / clear / prune 实际删了条目 / 上限变更）。
    void changed();

private:
    void loadIndex();
    bool saveIndex() const;
    bool ensureDirectory() const;
    void removeEntryFiles(const Entry& entry) const;
    // 删除下标处条目（文件 + 内存），不发信号、不写索引，由调用方收尾。
    void eraseAt(int index);
    // prune 的无信号版，返回是否实际删了条目（add / setLimit 自行收尾发信号）。
    bool pruneInternal();

    QString m_dir;
    int m_limit = kDefaultLimit;
    QList<Entry> m_entries; // 新→旧
    // 删除墓碑（syncmerge.h 格式 {id, deletedAt}）：remove/clear/prune
    // 时追加、load/save 原样保留，防 WebDAV 同步复活已删条目。上限 500。
    QJsonArray m_tombstones;
    void addTombstone(const QString& id);
};

// ---------------------------------------------------------------------------
// HistoryPanel：截图历史面板（可嵌入小窗 / 对话框的普通 QWidget）。
//
// 网格缩略图卡片（浅蓝青素净卡片，与精灵小窗 / UiStyle 一致），
// 卡片显示缩略图 + 时间 + 尺寸（+来源）；列数随面板宽度自适应。
// 选中卡片后可用底部工具栏或右键菜单操作：
//   复制 / 保存… / 重新 OCR / 重新翻译 / 删除 / 清空
// 双击卡片 = 复制，Delete 键 = 删除选中。
// “重新 OCR / 重新翻译”只发信号带原图，由上层（AppController）接现有流程。
// ---------------------------------------------------------------------------
class HistoryPanel : public QWidget
{
    Q_OBJECT
public:
    // history 为空时面板自建一个 CaptureHistory 并持有（history() 可取回）；
    // 传入外部实例时不接管所有权，面板随其 changed() 自动刷新。
    explicit HistoryPanel(CaptureHistory* history = nullptr,
                          QWidget* parent = nullptr);

    CaptureHistory* history() const { return m_history; }
    QString selectedId() const { return m_selectedId; }

public slots:
    // 按当前条目重建卡片网格（保留选中 id；选中已消失则选中最新一条）。
    void refresh();

signals:
    // 对选中条目的原图重新 OCR / 翻译（上层连接后走现有 OCR/翻译流程）。
    void ocrRequested(const QImage& image);
    void translateRequested(const QImage& image);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    QFrame* makeCard(const CaptureHistory::Entry& entry);
    void relayoutGrid();          // 按当前宽度算列数并重排已有卡片
    int columnCount() const;
    void select(const QString& id);
    void updateSelectionStyle();
    void updateButtons();
    void setStatusText(const QString& text, bool error = false);

    // 选中条目的操作（无选中时无操作）
    void copySelected();
    void saveSelected();
    void ocrSelected();
    void translateSelected();
    void deleteSelected();
    void clearAll();
    void showCardMenu(const QPoint& globalPos);

    CaptureHistory* m_history = nullptr;
    QString m_selectedId;
    QList<QFrame*> m_cards;       // 与 entries() 同序
    int m_columns = 0;

    QLabel* m_countLabel = nullptr;
    QLabel* m_emptyLabel = nullptr;
    QFrame* m_emptyCard = nullptr;
    QLabel* m_statusLabel = nullptr;
    QScrollArea* m_scroll = nullptr;
    QWidget* m_gridHost = nullptr;
    QGridLayout* m_grid = nullptr;
    QPushButton* m_copyBtn = nullptr;
    QPushButton* m_saveBtn = nullptr;
    QPushButton* m_ocrBtn = nullptr;
    QPushButton* m_translateBtn = nullptr;
    QPushButton* m_deleteBtn = nullptr;
    QPushButton* m_clearBtn = nullptr;
};
