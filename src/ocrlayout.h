#pragma once
#include <QList>
#include <QRect>
#include <QString>
#include <QStringList>

#include "ocr.h" // OcrLine { QString text; QRect rect; }（原图像素坐标）

// OCR 版式还原与表格导出：纯函数（无状态、无 IO），输入识别框列表，
// 输出 Markdown / 带坐标文本 / 表格 Markdown / CSV，可直接单元测试。
//
// 通用约定：
// - 空文本（trim 后为空）的框一律忽略；文本先 trim 再输出。
// - rect 无效（宽或高 <= 0）的框没有版式信息：按输入顺序各自成行，
//   排在所有有坐标的行之后（带坐标文本中坐标记为 0,0,0,0）。
// - 所有输出行尾均为 "\n"（CSV 为 RFC 4180 的 "\r\n"），末尾带一个换行；
//   输入为空（或全为空文本）时返回空串。
// - 不做 Markdown 转义（正文原样输出，避免改动识别内容）；仅表格单元格
//   内的 "|" 转义为 "\|"、换行替换为 "<br>"，CSV 按 RFC 4180 引号规则。
namespace OcrLayout {

// 聚类参数（一般用默认值即可，单测可调）
struct Options {
    // 同行判定：两框垂直重叠 >= min(两框高) * rowOverlapRatio，
    // 或中心 Y 距离 <= min(两框高) * 0.5
    double rowOverlapRatio = 0.5;
    // 段落判定：相邻行垂直间隙 > 中位行高 * paragraphGapRatio 时空一行
    double paragraphGapRatio = 0.9;
    // 同行相邻框水平间隙 > 行高 * cellGapRatio 时插入空格分隔
    double cellGapRatio = 0.5;
    // 列判定：两框水平重叠 >= min(两框宽) * columnOverlapRatio 视为同列
    double columnOverlapRatio = 0.5;
    // 宽度超过中位框宽 * wideCellFactor 的框视为跨列合并单元格：
    // 不参与列的形成，归入其左端所在（或重叠最多）的列
    double wideCellFactor = 2.2;
};

// 一行：cells 已按左端 x 升序；bounds 为 cells 的并集（无坐标行为空矩形）
struct Row {
    QList<OcrLine> cells;
    QRect bounds;
};

// 行聚类：按中心 Y 排序后贪心归行，行内按 x 排序，行间按 top 排序。
// 已知限制：跨多行的高框（竖排文字/合并单元格）可能把相邻行并成一行。
QList<Row> clusterRows(const QList<OcrLine>& lines, const Options& opt = {});

// Markdown 版式文本：每行一行，行内多框按水平间隙决定是否加空格；
// 行间隙明显大于行高时插入空行分段。适合粘贴到笔记/文档再编辑。
QString toMarkdown(const QList<OcrLine>& lines, const Options& opt = {});

// 带坐标文本（TSV，可粘贴进表格软件）：首行表头 x/y/width/height/text，
// 其后每框一行，按行聚类后的阅读顺序排列。text 内的制表符/换行替换为空格。
QString toCoordinateText(const QList<OcrLine>& lines, const Options& opt = {});

// 表格识别结果：rows 已补齐到 columnCount 列（缺格为空串），
// 同行同列的多个框按 x 顺序以空格拼接。
struct Table {
    QList<QStringList> rows;
    int columnCount = 0;
    bool isEmpty() const { return rows.isEmpty() || columnCount == 0; }
};

// 表格识别：行聚类 + 列聚类（水平重叠判定，跨列宽框不参与列形成）。
// 无坐标的框各自成行、只占第一列。单列文本也会返回 1 列表格，
// 是否“像表格”用 looksLikeTable() 判断，导出本身不拒绝单列。
Table detectTable(const QList<OcrLine>& lines, const Options& opt = {});

// 启发式判断是否像表格：>=2 行、>=2 列，且至少一半行有 >=2 个非空单元格。
bool looksLikeTable(const QList<OcrLine>& lines, const Options& opt = {});

// Markdown 表格：第一行作表头，其后分隔行 "---"，其余为数据行。
// 只有一行时只输出表头 + 分隔行。
QString toMarkdownTable(const QList<OcrLine>& lines, const Options& opt = {});

// CSV（RFC 4180）：含逗号/引号/换行的字段加引号，内部引号双写，行尾 CRLF。
// 不带 BOM；写入文件时如需 Excel 正确识别中文，由调用方在文件头加 UTF-8 BOM。
QString toCsv(const QList<OcrLine>& lines, const Options& opt = {});

} // namespace OcrLayout
