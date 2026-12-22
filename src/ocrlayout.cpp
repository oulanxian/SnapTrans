#include "ocrlayout.h"

#include <algorithm>
#include <cmath>

namespace OcrLayout {
namespace {

bool hasRect(const OcrLine& l)
{
    return l.rect.width() > 0 && l.rect.height() > 0;
}

// 过滤空文本并 trim；保持输入顺序
QList<OcrLine> cleaned(const QList<OcrLine>& lines)
{
    QList<OcrLine> out;
    out.reserve(lines.size());
    for (const OcrLine& l : lines) {
        const QString t = l.text.trimmed();
        if (!t.isEmpty())
            out.push_back({t, l.rect});
    }
    return out;
}

double median(QList<double> v)
{
    if (v.isEmpty())
        return 0.0;
    std::sort(v.begin(), v.end());
    const qsizetype n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

bool sameRow(const QRect& rowBounds, const QRect& r, const Options& opt)
{
    const int overlap = qMin(rowBounds.bottom(), r.bottom())
                        - qMax(rowBounds.top(), r.top()) + 1;
    const int minH = qMin(rowBounds.height(), r.height());
    if (overlap >= minH * opt.rowOverlapRatio)
        return true;
    return std::abs(rowBounds.center().y() - r.center().y()) <= minH * 0.5;
}

QString escapeTableCell(QString s)
{
    s.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    s.replace(QLatin1Char('|'), QStringLiteral("\\|"));
    return s;
}

QString csvField(const QString& s)
{
    if (!s.contains(QLatin1Char(',')) && !s.contains(QLatin1Char('"'))
        && !s.contains(QLatin1Char('\n')) && !s.contains(QLatin1Char('\r')))
        return s;
    QString q = s;
    q.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + q + QLatin1Char('"');
}

} // namespace

QList<Row> clusterRows(const QList<OcrLine>& lines, const Options& opt)
{
    const QList<OcrLine> all = cleaned(lines);
    QList<OcrLine> placed;   // 有坐标
    QList<OcrLine> unplaced; // 无坐标，保持输入顺序
    for (const OcrLine& l : all)
        (hasRect(l) ? placed : unplaced).push_back(l);

    std::sort(placed.begin(), placed.end(), [](const OcrLine& a, const OcrLine& b) {
        if (a.rect.center().y() != b.rect.center().y())
            return a.rect.center().y() < b.rect.center().y();
        return a.rect.left() < b.rect.left();
    });

    QList<Row> rows;
    for (const OcrLine& l : placed) {
        // 在已有行中找垂直重叠最多的行（避免高框链式并行时误并）
        int best = -1;
        int bestOverlap = 0;
        for (int i = 0; i < rows.size(); ++i) {
            if (!sameRow(rows[i].bounds, l.rect, opt))
                continue;
            const int overlap = qMin(rows[i].bounds.bottom(), l.rect.bottom())
                                - qMax(rows[i].bounds.top(), l.rect.top()) + 1;
            if (overlap > bestOverlap) {
                bestOverlap = overlap;
                best = i;
            }
        }
        if (best < 0) {
            rows.push_back({{l}, l.rect});
        } else {
            rows[best].cells.push_back(l);
            rows[best].bounds = rows[best].bounds.united(l.rect);
        }
    }
    for (Row& row : rows) {
        std::sort(row.cells.begin(), row.cells.end(),
                  [](const OcrLine& a, const OcrLine& b) {
                      return a.rect.left() < b.rect.left();
                  });
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.bounds.top() != b.bounds.top())
            return a.bounds.top() < b.bounds.top();
        return a.bounds.left() < b.bounds.left();
    });
    for (const OcrLine& l : unplaced)
        rows.push_back({{l}, QRect()});
    return rows;
}

QString toMarkdown(const QList<OcrLine>& lines, const Options& opt)
{
    const QList<Row> rows = clusterRows(lines, opt);
    if (rows.isEmpty())
        return {};

    QList<double> heights;
    for (const Row& r : rows)
        if (r.bounds.height() > 0)
            heights.push_back(r.bounds.height());
    const double medH = median(heights);

    QStringList out;
    const Row* prev = nullptr;
    for (const Row& row : rows) {
        if (prev && medH > 0 && row.bounds.height() > 0 && prev->bounds.height() > 0) {
            const int gap = row.bounds.top() - prev->bounds.bottom() - 1;
            if (gap > medH * opt.paragraphGapRatio)
                out.push_back(QString());
        }
        QString line;
        const OcrLine* prevCell = nullptr;
        for (const OcrLine& cell : row.cells) {
            if (prevCell) {
                const int gap = cell.rect.left() - prevCell->rect.right() - 1;
                const int h = qMax(1, qMax(cell.rect.height(), prevCell->rect.height()));
                if (!hasRect(cell) || !hasRect(*prevCell) || gap > h * opt.cellGapRatio)
                    line += QLatin1Char(' ');
            }
            line += cell.text;
            prevCell = &cell;
        }
        out.push_back(line);
        prev = &row;
    }
    return out.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString toCoordinateText(const QList<OcrLine>& lines, const Options& opt)
{
    const QList<Row> rows = clusterRows(lines, opt);
    if (rows.isEmpty())
        return {};
    QStringList out;
    out.push_back(QStringLiteral("x\ty\twidth\theight\ttext"));
    for (const Row& row : rows) {
        for (const OcrLine& cell : row.cells) {
            QString t = cell.text;
            t.replace(QLatin1Char('\t'), QLatin1Char(' '));
            t.replace(QLatin1Char('\n'), QLatin1Char(' '));
            const QRect r = hasRect(cell) ? cell.rect : QRect(0, 0, 0, 0);
            out.push_back(QStringLiteral("%1\t%2\t%3\t%4\t%5")
                              .arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()).arg(t));
        }
    }
    return out.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

Table detectTable(const QList<OcrLine>& lines, const Options& opt)
{
    const QList<Row> rows = clusterRows(lines, opt);
    Table table;
    if (rows.isEmpty())
        return table;

    // ---- 列形成：普通宽度的框按水平重叠并查集合并为列 ----
    QList<OcrLine> cells;
    QList<double> widths;
    for (const Row& r : rows)
        for (const OcrLine& c : r.cells)
            if (hasRect(c)) {
                cells.push_back(c);
                widths.push_back(c.rect.width());
            }
    const double medW = median(widths);

    struct Column {
        int left = 0;
        int right = 0; // 参与形成该列的框的水平并集
        double centerSum = 0;
        int count = 0;
    };
    QList<Column> cols;
    for (const OcrLine& c : cells) {
        if (medW > 0 && c.rect.width() > medW * opt.wideCellFactor)
            continue; // 跨列宽框不参与列形成，避免把所有列并成一列
        int best = -1;
        double bestRatio = 0;
        for (int i = 0; i < cols.size(); ++i) {
            const int overlap = qMin(cols[i].right, c.rect.right())
                                - qMax(cols[i].left, c.rect.left()) + 1;
            if (overlap <= 0)
                continue;
            const double ratio = double(overlap)
                                 / qMin(cols[i].right - cols[i].left + 1, c.rect.width());
            if (ratio >= opt.columnOverlapRatio && ratio > bestRatio) {
                bestRatio = ratio;
                best = i;
            }
        }
        if (best < 0) {
            cols.push_back({c.rect.left(), c.rect.right(),
                            double(c.rect.center().x()), 1});
        } else {
            cols[best].left = qMin(cols[best].left, c.rect.left());
            cols[best].right = qMax(cols[best].right, c.rect.right());
            cols[best].centerSum += c.rect.center().x();
            ++cols[best].count;
        }
    }
    if (cols.isEmpty()) // 全部无坐标或全为宽框：退化为单列
        cols.push_back({0, 0, 0, 0});
    std::sort(cols.begin(), cols.end(),
              [](const Column& a, const Column& b) { return a.left < b.left; });

    // ---- 每个框归入重叠最多（比例）的列；无重叠则归入中心最近的列 ----
    auto columnOf = [&](const OcrLine& c) {
        if (!hasRect(c) || cols.size() == 1)
            return 0;
        int best = -1;
        double bestRatio = 0;
        for (int i = 0; i < cols.size(); ++i) {
            const int overlap = qMin(cols[i].right, c.rect.right())
                                - qMax(cols[i].left, c.rect.left()) + 1;
            if (overlap <= 0)
                continue;
            const double ratio = double(overlap) / c.rect.width();
            if (ratio > bestRatio) {
                bestRatio = ratio;
                best = i;
            }
        }
        if (best >= 0)
            return best;
        double bestDist = 1e18;
        for (int i = 0; i < cols.size(); ++i) {
            const double center = cols[i].count ? cols[i].centerSum / cols[i].count
                                                : (cols[i].left + cols[i].right) / 2.0;
            const double d = std::abs(center - c.rect.center().x());
            if (d < bestDist) {
                bestDist = d;
                best = i;
            }
        }
        return qMax(0, best);
    };

    table.columnCount = int(cols.size());
    for (const Row& r : rows) {
        QStringList row(table.columnCount);
        for (const OcrLine& c : r.cells) {
            QString& slot = row[columnOf(c)];
            if (!slot.isEmpty())
                slot += QLatin1Char(' ');
            slot += c.text;
        }
        table.rows.push_back(row);
    }
    return table;
}

bool looksLikeTable(const QList<OcrLine>& lines, const Options& opt)
{
    const Table t = detectTable(lines, opt);
    if (t.rows.size() < 2 || t.columnCount < 2)
        return false;
    int multi = 0;
    for (const QStringList& row : t.rows) {
        int filled = 0;
        for (const QString& c : row)
            if (!c.isEmpty())
                ++filled;
        if (filled >= 2)
            ++multi;
    }
    return multi * 2 >= t.rows.size();
}

QString toMarkdownTable(const QList<OcrLine>& lines, const Options& opt)
{
    const Table t = detectTable(lines, opt);
    if (t.isEmpty())
        return {};
    QStringList out;
    auto renderRow = [](const QStringList& row) {
        QStringList cells;
        cells.reserve(row.size());
        for (const QString& c : row)
            cells.push_back(escapeTableCell(c));
        return QStringLiteral("| ") + cells.join(QStringLiteral(" | "))
               + QStringLiteral(" |");
    };
    out.push_back(renderRow(t.rows.first()));
    QStringList sep;
    for (int i = 0; i < t.columnCount; ++i)
        sep.push_back(QStringLiteral("---"));
    out.push_back(QStringLiteral("| ") + sep.join(QStringLiteral(" | "))
                  + QStringLiteral(" |"));
    for (int i = 1; i < t.rows.size(); ++i)
        out.push_back(renderRow(t.rows[i]));
    return out.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString toCsv(const QList<OcrLine>& lines, const Options& opt)
{
    const Table t = detectTable(lines, opt);
    if (t.isEmpty())
        return {};
    QStringList out;
    for (const QStringList& row : t.rows) {
        QStringList fields;
        fields.reserve(row.size());
        for (const QString& c : row)
            fields.push_back(csvField(c));
        out.push_back(fields.join(QLatin1Char(',')));
    }
    return out.join(QStringLiteral("\r\n")) + QStringLiteral("\r\n");
}

} // namespace OcrLayout
