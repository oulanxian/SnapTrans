#pragma once
#include <QIcon>
#include <QString>

class QApplication;
class QFrame;
class QLabel;
class QPushButton;
class QWidget;

// 全局界面风格与通用控件工厂：统一所有窗口的配色、圆角、间距与状态提示
namespace UiStyle {

// 在 main() 中调用一次：Fusion 风格 + 浅色调色板 + 全局 QSS
void apply(QApplication& app);

// 应用图标（托盘 / 窗口共用）
QIcon appIcon();

// 通用标签
QLabel* title(const QString& text, QWidget* parent = nullptr);     // 窗口大标题
QLabel* subtitle(const QString& text, QWidget* parent = nullptr);  // 标题下的说明
QLabel* section(const QString& text, QWidget* parent = nullptr);   // 卡片 / 区块小标题
QLabel* hint(const QString& text, QWidget* parent = nullptr);      // 弱化说明（自动换行）
QLabel* badge(const QString& text, QWidget* parent = nullptr);     // 胶囊标签
QLabel* muted(const QString& text, QWidget* parent = nullptr);     // 辅助信息（计数等）

// 通用按钮
QPushButton* primaryButton(const QString& text, QWidget* parent = nullptr);
QPushButton* ghostButton(const QString& text, QWidget* parent = nullptr);

// 白色圆角卡片容器
QFrame* card(QWidget* parent = nullptr);

// 状态栏文字（默认灰蓝，error=true 时红色）
void setStatus(QLabel* label, const QString& text, bool error = false);

// 弹出保存对话框把纯文本写入 .txt；返回保存路径（取消或失败返回空串，error 给出原因）
QString exportText(QWidget* parent, const QString& text, const QString& suggestedName,
                   QString* error = nullptr);

} // namespace UiStyle
