#include "uistyle.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFile>
#include <QFrame>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleFactory>

#include <cmath>

namespace {

const char kStyleSheet[] = R"QSS(
/* ---------- 窗口与文字 ---------- */
QWidget[appWindow="true"] { background: #EDF5F7; }

QLabel[role="title"] { font-size: 19px; font-weight: 700; color: #14232B; background: transparent; }
QLabel[role="panelTitle"] { font-size: 16px; font-weight: 700; color: #14232B; background: transparent; }
QLabel[role="subtitle"] { font-size: 12px; color: #6E828C; background: transparent; }
QLabel[role="section"] { font-size: 13px; font-weight: 600; color: #2E424C; background: transparent; }
QLabel[role="hint"] { font-size: 12px; color: #6E828C; background: transparent; }
QLabel[role="muted"] { font-size: 12px; color: #7E939E; background: transparent; }
QLabel[role="badge"] {
    font-size: 11px; color: #0E6E8C; background: #E0F2F5;
    border: 1px solid #BFE3EA; border-radius: 10px; padding: 2px 9px;
}
QLabel[role="status"] { font-size: 12px; color: #5F7681; background: transparent; }
QLabel[role="status"][error="true"] { color: #D64545; }

/* ---------- 按钮 ---------- */
QPushButton {
    background: #FFFFFF; color: #1C2B33; border: 1px solid #C9DCE2; border-radius: 6px;
    padding: 5px 14px; min-height: 20px;
}
QPushButton:hover { background: #EEF7F9; border-color: #8FC7D4; color: #0E6E8C; }
QPushButton:pressed { background: #DFF0F4; border-color: #5FB0C4; }
QPushButton:focus { border-color: #1488A6; }
QPushButton[capture="true"] { font-weight: 600; color: #0E6E8C; background: #F4FAFB; }
QPushButton[capture="true"]:hover { background: #E8F4F7; }
QPushButton[listening="true"] { background: #E2F1F5; border-color: #1488A6; color: #0E6E8C; }
QPushButton:disabled { background: #F5F7FA; border-color: #DEE9EC; color: #9DB2BA; }
QPushButton[variant="primary"] {
    background: #1488A6; border-color: #1488A6; color: #FFFFFF; font-weight: 600;
}
QPushButton[variant="primary"]:hover { background: #117A96; border-color: #117A96; color: #FFFFFF; }
QPushButton[variant="primary"]:pressed { background: #0C6580; border-color: #0C6580; color: #FFFFFF; }
QPushButton[variant="primary"]:disabled {
    background: #A9D2DE; border-color: #A9D2DE; color: #FFFFFF;
}
QPushButton[variant="ghost"] { background: transparent; border-color: transparent; color: #546E79; }
QPushButton[variant="ghost"]:hover { background: #E3EEF1; border-color: transparent; color: #1C2B33; }
QPushButton[variant="ghost"]:pressed { background: #D5E6EA; }
QPushButton[variant="ghost"]:disabled { background: transparent; border-color: transparent; color: #A9BCC2; }

/* ---------- 输入控件 ---------- */
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QPlainTextEdit, QTextEdit {
    background: #FFFFFF; color: #1C2B33; border: 1px solid #C9DCE2; border-radius: 6px;
    selection-background-color: #1488A6; selection-color: #FFFFFF;
}
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { padding: 4px 8px; min-height: 20px; }
QPlainTextEdit, QTextEdit { padding: 6px; }
QLineEdit:hover, QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover,
QPlainTextEdit:hover, QTextEdit:hover { border-color: #A5CBD6; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus,
QPlainTextEdit:focus, QTextEdit:focus { border: 1px solid #1488A6; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled,
QPlainTextEdit:disabled, QTextEdit:disabled {
    background: #EDF5F7; color: #93A8B0; border-color: #DEE9EC;
}
QComboBox QAbstractItemView {
    background: #FFFFFF; border: 1px solid #C9DCE2; padding: 4px;
    outline: 0; selection-background-color: #E2F1F5; selection-color: #0E6E8C;
}
QComboBox QAbstractItemView::item { padding: 5px 8px; min-height: 22px; }
QCheckBox { spacing: 7px; color: #24363F; background: transparent; }

/* ---------- 桌面精灵小窗 ---------- */
QFrame#spritePanel { background: #EDF5F7; border: 1px solid #CBE0E6; border-radius: 16px; }
QFrame#spritePanel QLabel[role="section"] { font-size: 12px; font-weight: 600; }
QFrame#spritePanel QPlainTextEdit {
    background: #FFFFFF; border: 1px solid #DCE9ED; border-radius: 8px; padding: 7px;
}
QFrame#spritePanel QPlainTextEdit:focus { border: 1px solid #1488A6; }
QFrame#spritePanel QPushButton { padding: 4px 11px; }
QFrame#spritePanel QPushButton[variant="primary"] { padding: 4px 13px; }
QFrame#spritePanel QPushButton[variant="ghost"] { padding: 4px 9px; }
QFrame#spritePanel QPushButton[segment="true"] {
    background: #E0EDF0; border: 1px solid transparent; color: #546E79;
    padding: 5px 10px; font-weight: 600;
}
QFrame#spritePanel QPushButton[segment="true"]:hover { background: #D2E5EA; color: #1C2B33; }
QFrame#spritePanel QPushButton[segment="true"]:checked {
    background: #FFFFFF; border: 1px solid #8FC7D4; color: #0E6E8C;
}

/* ---------- 卡片与文本区 ---------- */
QFrame#card { background: #FFFFFF; border: 1px solid #DCE9ED; border-radius: 10px; }
QFrame#card QLabel { background: transparent; }
QFrame#card QPlainTextEdit {
    background: #F8FBFC; border: 1px solid #E2ECEF; border-radius: 8px; padding: 8px;
}
QFrame#card QPlainTextEdit:focus { background: #FFFFFF; border: 1px solid #1488A6; }

/* ---------- 标签页 ---------- */
QTabWidget::pane { border: none; background: transparent; top: 2px; }
QTabBar { background: transparent; }
QTabBar::tab {
    background: transparent; color: #546E79; padding: 8px 18px; margin-right: 6px;
    border: 1px solid transparent; border-radius: 8px; min-width: 48px;
}
QTabBar::tab:hover { background: #E3EEF1; color: #1C2B33; }
QTabBar::tab:selected {
    background: #FFFFFF; color: #1488A6; font-weight: 600; border: 1px solid #CFE2E8;
}

/* ---------- 菜单 / 提示 ---------- */
QMenu { background: #FFFFFF; border: 1px solid #CBDEE4; border-radius: 8px; padding: 5px; }
QMenu::item { padding: 6px 26px 6px 28px; border-radius: 5px; background: transparent; color: #1C2B33; }
QMenu::item:selected { background: #E2F1F5; color: #0E6E8C; }
QMenu::item:disabled { color: #9DB2BA; }
QMenu::separator { height: 1px; background: #DFEBEE; margin: 4px 8px; }
QMenu::icon { padding-left: 9px; }
QToolTip { background: #1D2E36; color: #EFF6F8; border: none; padding: 5px 8px; }

/* ---------- 滚动条 ---------- */
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #B9CED6; border-radius: 4px; min-height: 28px; }
QScrollBar::handle:vertical:hover { background: #9DBAC4; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: #B9CED6; border-radius: 4px; min-width: 28px; }
QScrollBar::handle:horizontal:hover { background: #9DBAC4; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }
QPushButton[variant="icon"] {
    background: transparent; border: 1px solid transparent; border-radius: 6px;
    padding: 4px 8px; color: #546E79;
}
QPushButton[variant="icon"]:hover { background: #E3EEF1; color: #0E6E8C; }
QPushButton[variant="icon"]:pressed { background: #D5E6EA; }
QPushButton[variant="icon"]:disabled { color: #A9BCC2; background: transparent; }
)QSS";

} // namespace

namespace UiStyle {

void apply(QApplication& app)
{
    if (QStyle* fusion = QStyleFactory::create(QStringLiteral("Fusion")))
        app.setStyle(fusion);

    QFont font;
    font.setFamilies({QStringLiteral("Microsoft YaHei UI"),
                      QStringLiteral("PingFang SC"),
                      QStringLiteral("Noto Sans CJK SC"),
                      QStringLiteral("sans-serif")});
    font.setPointSizeF(9.5);
    app.setFont(font);

    QPalette pal;
    const QColor window(0xED, 0xF5, 0xF7);
    const QColor base(0xFF, 0xFF, 0xFF);
    const QColor text(0x1C, 0x2B, 0x33);
    const QColor accent(0x14, 0x88, 0xA6);
    pal.setColor(QPalette::Window, window);
    pal.setColor(QPalette::WindowText, text);
    pal.setColor(QPalette::Base, base);
    pal.setColor(QPalette::AlternateBase, QColor(0xF0, 0xF7, 0xF9));
    pal.setColor(QPalette::ToolTipBase, QColor(0x1D, 0x2E, 0x36));
    pal.setColor(QPalette::ToolTipText, QColor(0xEF, 0xF6, 0xF8));
    pal.setColor(QPalette::Text, text);
    pal.setColor(QPalette::Button, base);
    pal.setColor(QPalette::ButtonText, text);
    pal.setColor(QPalette::BrightText, Qt::white);
    pal.setColor(QPalette::Highlight, accent);
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::PlaceholderText, QColor(0x8A, 0x9F, 0xA8));
    pal.setColor(QPalette::Mid, QColor(0xC9, 0xDC, 0xE2));
    pal.setColor(QPalette::Midlight, QColor(0xE2, 0xEC, 0xEF));
    pal.setColor(QPalette::Dark, QColor(0xAC, 0xC6, 0xCF));
    pal.setColor(QPalette::Light, Qt::white);
    pal.setColor(QPalette::Shadow, QColor(0x9E, 0xB8, 0xC0));
    pal.setColor(QPalette::Link, accent);
    pal.setColor(QPalette::LinkVisited, QColor(0x0E, 0x6E, 0x8C));
    pal.setColor(QPalette::Disabled, QPalette::Text, QColor(0x9D, 0xB2, 0xBA));
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x9D, 0xB2, 0xBA));
    pal.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0x9D, 0xB2, 0xBA));
    pal.setColor(QPalette::Disabled, QPalette::Base, QColor(0xED, 0xF3, 0xF5));
    pal.setColor(QPalette::Disabled, QPalette::Button, QColor(0xED, 0xF3, 0xF5));
    app.setPalette(pal);

    app.setStyleSheet(QString::fromUtf8(kStyleSheet));
}

namespace {

// 在 24x24 视图框内以描边绘制线性图标；pen 已由调用方设置。
void drawLineGlyph(QPainter& p, const QString& name)
{
    auto line = [&p](qreal x1, qreal y1, qreal x2, qreal y2) {
        p.drawLine(QPointF(x1, y1), QPointF(x2, y2));
    };
    auto rect = [&p](qreal x, qreal y, qreal w, qreal h, qreal r = 2) {
        p.drawRoundedRect(QRectF(x, y, w, h), r, r);
    };
    if (name == QLatin1String("camera")) {
        rect(3, 7, 18, 13, 2.5);
        line(8.5, 7, 10, 4.5); line(10, 4.5, 14, 4.5); line(14, 4.5, 15.5, 7);
        p.drawEllipse(QPointF(12, 13.5), 3.4, 3.4);
    } else if (name == QLatin1String("text")) {
        line(5, 5, 19, 5); line(12, 5, 12, 19); line(8.5, 19, 15.5, 19);
    } else if (name == QLatin1String("scan")) {
        line(4, 8, 4, 5); line(4, 5, 7, 5);
        line(17, 5, 20, 5); line(20, 5, 20, 8);
        line(20, 16, 20, 19); line(20, 19, 17, 19);
        line(7, 19, 4, 19); line(4, 19, 4, 16);
        line(7, 10, 17, 10); line(7, 14, 14, 14);
    } else if (name == QLatin1String("pin")) {
        line(12, 3, 12, 13);
        QPainterPath path;
        path.moveTo(7, 13); path.lineTo(17, 13); path.lineTo(14.5, 7.5);
        path.lineTo(9.5, 7.5); path.closeSubpath();
        p.drawPath(path);
        line(12, 13, 12, 21);
    } else if (name == QLatin1String("settings")) {
        p.drawEllipse(QPointF(12, 12), 3.2, 3.2);
        for (int i = 0; i < 8; ++i) {
            const qreal a = i * 3.14159265 / 4.0;
            line(12 + 5.6 * std::cos(a), 12 + 5.6 * std::sin(a),
                 12 + 8.4 * std::cos(a), 12 + 8.4 * std::sin(a));
        }
    } else if (name == QLatin1String("folder")) {
        QPainterPath path;
        path.moveTo(3, 18); path.lineTo(3, 7); path.lineTo(9, 7);
        path.lineTo(11, 9.5); path.lineTo(21, 9.5); path.lineTo(21, 18);
        path.closeSubpath();
        p.drawPath(path);
    } else if (name == QLatin1String("refresh")) {
        p.drawArc(QRectF(4.5, 4.5, 15, 15), 40 * 16, 290 * 16);
        line(19.5, 4, 19.5, 8.5); line(19.5, 8.5, 15, 8.5);
    } else if (name == QLatin1String("close")) {
        line(6, 6, 18, 18); line(18, 6, 6, 18);
    } else if (name == QLatin1String("check")) {
        line(4.5, 12.5, 9.5, 17.5); line(9.5, 17.5, 19.5, 6.5);
    } else if (name == QLatin1String("copy")) {
        rect(9, 9, 11, 11, 2);
        QPainterPath path;
        path.moveTo(15, 9); path.lineTo(15, 6); path.quadTo(15, 4, 13, 4);
        path.lineTo(6, 4); path.quadTo(4, 4, 4, 6); path.lineTo(4, 13);
        path.quadTo(4, 15, 6, 15); path.lineTo(9, 15);
        p.drawPath(path);
    } else if (name == QLatin1String("save")) {
        QPainterPath path;
        path.moveTo(5, 20); path.lineTo(5, 4); path.lineTo(16, 4);
        path.lineTo(20, 8); path.lineTo(20, 20); path.closeSubpath();
        p.drawPath(path);
        rect(8, 14, 8, 6, 1); line(8, 4, 8, 9); line(8, 9, 15, 9);
    } else if (name == QLatin1String("translate")) {
        p.drawEllipse(QPointF(12, 12), 8.5, 8.5);
        line(3.5, 12, 20.5, 12);
        p.drawArc(QRectF(7.5, 3.5, 9, 17), 90 * 16, 180 * 16);
        p.drawArc(QRectF(7.5, 3.5, 9, 17), 270 * 16, 180 * 16);
    } else if (name == QLatin1String("image")) {
        rect(3.5, 5, 17, 14, 2);
        p.drawEllipse(QPointF(8.5, 10), 1.6, 1.6);
        QPainterPath path;
        path.moveTo(4, 18); path.lineTo(9.5, 12.5); path.lineTo(13, 15.5);
        path.lineTo(16, 13); path.lineTo(20, 17);
        p.drawPath(path);
    } else if (name == QLatin1String("clipboard")) {
        rect(6, 4.5, 12, 16, 2);
        rect(9.5, 2.8, 5, 3.6, 1.2);
        line(9.5, 11, 14.5, 11); line(9.5, 15, 13, 15);
    } else if (name == QLatin1String("eye") || name == QLatin1String("eye-off")) {
        QPainterPath path;
        path.moveTo(2.5, 12);
        path.quadTo(7, 5.5, 12, 5.5);
        path.quadTo(17, 5.5, 21.5, 12);
        path.quadTo(17, 18.5, 12, 18.5);
        path.quadTo(7, 18.5, 2.5, 12);
        p.drawPath(path);
        p.drawEllipse(QPointF(12, 12), 3, 3);
        if (name == QLatin1String("eye-off"))
            line(4, 20, 20, 4);
    } else if (name == QLatin1String("plus")) {
        line(12, 5, 12, 19); line(5, 12, 19, 12);
    } else if (name == QLatin1String("minus")) {
        line(5, 12, 19, 12);
    } else if (name == QLatin1String("chevron-down")) {
        line(5.5, 9, 12, 15.5); line(12, 15.5, 18.5, 9);
    } else if (name == QLatin1String("chevron-up")) {
        line(5.5, 15, 12, 8.5); line(12, 8.5, 18.5, 15);
    } else if (name == QLatin1String("trash")) {
        line(4, 6.5, 20, 6.5); line(9.5, 6.5, 9.5, 4.5); line(9.5, 4.5, 14.5, 4.5);
        line(14.5, 4.5, 14.5, 6.5);
        QPainterPath path;
        path.moveTo(6, 6.5); path.lineTo(7, 19.5); path.quadTo(7.2, 20.5, 8.2, 20.5);
        path.lineTo(15.8, 20.5); path.quadTo(16.8, 20.5, 17, 19.5);
        path.lineTo(18, 6.5);
        p.drawPath(path);
        line(10, 10.5, 10.3, 16.5); line(14, 10.5, 13.7, 16.5);
    } else if (name == QLatin1String("power")) {
        line(12, 3.5, 12, 11);
        p.drawArc(QRectF(5, 5.5, 14, 14), 115 * 16, 310 * 16);
    } else if (name == QLatin1String("shield")) {
        QPainterPath path;
        path.moveTo(12, 3);
        path.lineTo(19, 5.5); path.lineTo(19, 11);
        path.quadTo(19, 17.5, 12, 21);
        path.quadTo(5, 17.5, 5, 11);
        path.lineTo(5, 5.5); path.closeSubpath();
        p.drawPath(path);
        line(9, 11.5, 11.2, 13.7); line(11.2, 13.7, 15.2, 9.3);
    } else if (name == QLatin1String("keyboard")) {
        rect(2.5, 6.5, 19, 11, 2);
        for (qreal x : {5.5, 9.0, 12.5, 16.0}) { line(x, 10, x + 1.2, 10); line(x, 13.5, x + 1.2, 13.5); }
        line(8.5, 16.8, 15.5, 16.8);
    } else if (name == QLatin1String("network")) {
        p.drawEllipse(QPointF(12, 5.5), 2.6, 2.6);
        p.drawEllipse(QPointF(5.5, 18), 2.6, 2.6);
        p.drawEllipse(QPointF(18.5, 18), 2.6, 2.6);
        line(10.6, 7.6, 6.9, 15.7); line(13.4, 7.6, 17.1, 15.7); line(8.1, 18, 15.9, 18);
    } else if (name == QLatin1String("history")) {
        p.drawArc(QRectF(4, 4.5, 16, 16), 55 * 16, 300 * 16);
        line(4, 4.5, 4, 9); line(4, 9, 8.5, 9);
        line(12, 8.5, 12, 12.5); line(12, 12.5, 15.5, 14.5);
    } else if (name == QLatin1String("book")) {
        QPainterPath path;
        path.moveTo(12, 6.5);
        path.quadTo(8.5, 4.2, 4.5, 4.8);
        path.lineTo(4.5, 18.5);
        path.quadTo(8.5, 17.9, 12, 20);
        path.quadTo(15.5, 17.9, 19.5, 18.5);
        path.lineTo(19.5, 4.8);
        path.quadTo(15.5, 4.2, 12, 6.5);
        path.closeSubpath();
        p.drawPath(path);
        line(12, 6.5, 12, 20);
    } else if (name == QLatin1String("dropper")) {
        line(14.5, 3.5, 20.5, 9.5); line(17.5, 6.5, 14, 10);
        QPainterPath path;
        path.moveTo(15.5, 8.5); path.lineTo(10, 14); path.lineTo(4.5, 19.5);
        path.lineTo(6, 15.5); path.lineTo(11.5, 10); path.closeSubpath();
        p.drawPath(path);
        line(12.8, 11.2, 16.8, 15.2);
    } else if (name == QLatin1String("sync")) {
        p.drawArc(QRectF(4.5, 4.5, 15, 15), 30 * 16, 230 * 16);
        line(19.8, 4.2, 19.8, 8.8); line(19.8, 8.8, 15.2, 8.8);
        p.drawArc(QRectF(4.5, 4.5, 15, 15), 210 * 16, 230 * 16);
        line(4.2, 19.8, 4.2, 15.2); line(4.2, 15.2, 8.8, 15.2);
    } else if (name == QLatin1String("qr")) {
        rect(4, 4, 7, 7, 1.5); rect(13, 4, 7, 7, 1.5); rect(4, 13, 7, 7, 1.5);
        line(7.5, 7.5, 7.5, 7.5); line(16.5, 7.5, 16.5, 7.5); line(7.5, 16.5, 7.5, 16.5);
        line(13.5, 13.5, 16.5, 13.5); line(16.5, 16.5, 20, 16.5);
        line(13.5, 20, 16.5, 20); line(20, 20, 20, 20);
    } else if (name == QLatin1String("longcapture")) {
        rect(7, 3, 10, 18, 2);
        line(7, 8.5, 17, 8.5); line(7, 15.5, 17, 15.5);
        line(12, 10.8, 12, 13.2); line(10.4, 12, 12, 13.6); line(13.6, 12, 12, 13.6);
    } else if (name == QLatin1String("backup")) {
        p.drawArc(QRectF(4.5, 4.5, 15, 15), 55 * 16, 300 * 16);
        line(12, 8, 12, 12.5); line(12, 12.5, 15, 14.5);
        line(4.5, 4.5, 4.5, 9); line(4.5, 9, 9, 9);
    }
}

bool knownLineIcon(const QString& name)
{
    static const QStringList kNames = {
        QStringLiteral("camera"), QStringLiteral("text"), QStringLiteral("scan"),
        QStringLiteral("pin"), QStringLiteral("settings"), QStringLiteral("folder"),
        QStringLiteral("refresh"), QStringLiteral("close"), QStringLiteral("check"),
        QStringLiteral("copy"), QStringLiteral("save"), QStringLiteral("translate"),
        QStringLiteral("image"), QStringLiteral("clipboard"), QStringLiteral("eye"),
        QStringLiteral("eye-off"), QStringLiteral("plus"), QStringLiteral("minus"),
        QStringLiteral("chevron-down"), QStringLiteral("chevron-up"),
        QStringLiteral("trash"), QStringLiteral("power"), QStringLiteral("shield"),
        QStringLiteral("backup"), QStringLiteral("keyboard"),
        QStringLiteral("network"), QStringLiteral("history"),
        QStringLiteral("book"), QStringLiteral("dropper"),
        QStringLiteral("sync"), QStringLiteral("qr"),
        QStringLiteral("longcapture")};
    return kNames.contains(name);
}

QPixmap renderLineIcon(const QString& name, const QColor& color, int size)
{
    const qreal dpr = 2.0; // 超采样，HiDPI 下不糊
    QPixmap pm(qRound(size * dpr), qRound(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 24.0, size / 24.0);
    QPen pen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    drawLineGlyph(p, name);
    p.end();
    return pm;
}

QPixmap renderFallbackAppIcon(int size)
{
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal u = size / 64.0;
    QLinearGradient grad(0, 0, size, size);
    grad.setColorAt(0, QColor(0x2B, 0xA8, 0xC4));
    grad.setColorAt(1, QColor(0x0E, 0x6E, 0x8C));
    p.setPen(Qt::NoPen);
    p.setBrush(grad);
    p.drawRoundedRect(QRectF(2 * u, 2 * u, 60 * u, 60 * u), 14 * u, 14 * u);
    p.setBrush(Qt::white);
    p.drawRoundedRect(QRectF(14 * u, 24 * u, 36 * u, 26 * u), 5 * u, 5 * u); // 机身
    p.drawRoundedRect(QRectF(24 * u, 16 * u, 16 * u, 9 * u), 3 * u, 3 * u);  // 取景器顶
    p.setBrush(QColor(0x14, 0x88, 0xA6));
    p.drawEllipse(QPointF(32 * u, 37 * u), 8 * u, 8 * u);                   // 镜头
    p.setBrush(Qt::white);
    p.drawEllipse(QPointF(32 * u, 37 * u), 3 * u, 3 * u);
    p.end();
    return pm;
}

} // namespace

QIcon appIcon()
{
    QIcon icon;
    for (const int size : {16, 24, 32, 48, 64, 128, 256}) {
        const QString path = QStringLiteral(":/icons/app-%1.png").arg(size);
        if (QFile::exists(path))
            icon.addFile(path, QSize(size, size));
    }
    if (!icon.isNull())
        return icon;
    for (const int size : {16, 24, 32, 48, 64, 128, 256})
        icon.addPixmap(renderFallbackAppIcon(size));
    return icon;
}

QIcon lineIcon(const QString& name, const QColor& color, int size)
{
    if (!knownLineIcon(name))
        return QIcon();
    const QColor c = color.isValid() ? color : QColor(0x0E, 0x6E, 0x8C);
    QIcon icon;
    for (const int s : {16, 20, 24, 32}) {
        if (s != size)
            icon.addPixmap(renderLineIcon(name, c, s));
    }
    icon.addPixmap(renderLineIcon(name, c, size));
    return icon;
}

QPushButton* iconButton(const QString& iconName, const QString& text,
                        const QString& toolTip, QWidget* parent)
{
    auto* b = new QPushButton(text, parent);
    b->setProperty("variant", "icon");
    const QIcon icon = lineIcon(iconName);
    if (!icon.isNull()) {
        b->setIcon(icon);
        b->setIconSize(QSize(18, 18));
    }
    if (!toolTip.isEmpty())
        b->setToolTip(toolTip);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QLabel* title(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "title");
    return l;
}

QLabel* subtitle(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "subtitle");
    return l;
}

QLabel* section(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "section");
    return l;
}

QLabel* hint(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "hint");
    l->setWordWrap(true);
    return l;
}

QLabel* badge(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "badge");
    l->setAlignment(Qt::AlignCenter);
    l->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return l;
}

QLabel* muted(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "muted");
    return l;
}

QPushButton* primaryButton(const QString& text, QWidget* parent)
{
    auto* b = new QPushButton(text, parent);
    b->setProperty("variant", "primary");
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QPushButton* ghostButton(const QString& text, QWidget* parent)
{
    auto* b = new QPushButton(text, parent);
    b->setProperty("variant", "ghost");
    return b;
}

QFrame* card(QWidget* parent)
{
    auto* f = new QFrame(parent);
    f->setObjectName(QStringLiteral("card"));
    return f;
}

void setStatus(QLabel* label, const QString& text, bool error)
{
    if (!label)
        return;
    if (label->property("role").toString() != QLatin1String("status"))
        label->setProperty("role", "status");
    label->setProperty("error", error);
    label->setText(text);
    if (QStyle* s = label->style()) {
        s->unpolish(label);
        s->polish(label);
    }
    label->update();
}

QString exportText(QWidget* parent, const QString& text, const QString& suggestedName,
                   QString* error)
{
    if (error)
        error->clear();
    if (text.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("没有可导出的文字");
        return {};
    }
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    QString path = QFileDialog::getSaveFileName(
        parent, QStringLiteral("导出为文本文件"), QDir(dir).filePath(suggestedName),
        QStringLiteral("文本文件 (*.txt);;所有文件 (*)"));
    if (path.isEmpty())
        return {}; // 用户取消
    if (QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".txt");

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error)
            *error = QStringLiteral("无法写入 %1").arg(QDir::toNativeSeparators(path));
        return {};
    }
    const QByteArray data = text.toUtf8();
    if (f.write(data) != data.size() || !f.commit()) {
        if (error)
            *error = QStringLiteral("写入失败：%1").arg(QDir::toNativeSeparators(path));
        return {};
    }
    return path;
}

} // namespace UiStyle
