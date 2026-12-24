#pragma once
#include <QColor>
#include <QFrame>
#include <QIcon>
#include <QList>
#include <QString>

class QApplication;
class QComboBox;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QLayout;
class QMenu;
class QPushButton;
class QResizeEvent;
class QVBoxLayout;
class QWidget;

// 全局界面风格与通用控件工厂：统一所有窗口的配色、圆角、间距与状态提示。
// 配色（B 浅色现代扁平）：底 #F6F7F9、白卡发丝线 #E6E8EC、90% 中性 + 一强调色
// （默认蓝 #2F7CF6，选中浅蓝胶囊 #EAF2FE 蓝字蓝图标）；强调色可在
// teal（蓝色，键名兼容旧配置）/ indigo / violet / green / graphite 五套预设间
// 切换（setAccent，运行时生效并重建 QSS 与调色板，浅底/深字随预设派生）。
// 圆角 输入 8 / 卡片 14 / 弹窗 20；间距 4/8/12/16/24；字号 11/13/14/17/22；
// 输入/输出框不压矮（单行约 38px、多行最小 72px）。
namespace UiStyle {

// 在 main() 中调用一次：Fusion 风格 + B 浅色调色板 + 全局 QSS。
// 同时安装下拉抛光过滤器：全应用所有 QComboBox / QMenu 在首次显示时
// 自动套用统一的圆角卡片式下拉（行高 34、选中浅蓝底蓝字+对勾、细滚动条），
// 各窗口无需逐个调用；深色场景（截图工具栏）用 styleMenu(menu, true) 显式指定。
void apply(QApplication& app);

// 切换强调色主题（teal | indigo | violet | green | graphite）：
// 重建全局 QSS 与调色板，全部窗口即时生效；非法名称回退 teal。
void setAccent(QApplication& app, const QString& name);
// 当前强调色名称
QString accentName();
// 当前强调色（默认蓝 #2F7CF6）：自绘控件（选区手柄、放大镜、徽标等）与
// 内联样式取同一套强调色，保证主题切换后全界面色彩一致。
QColor accentColor();

// 给单个下拉框套统一弹出层（自定义 delegate 行渲染）；apply() 已自动覆盖，
// 仅在需要提前定制（如预览 harness）时显式调用，重复调用无副作用。
void styleComboBox(QComboBox* combo);

// 给菜单套统一弹出层样式：dark=false 白底（选中浅蓝底蓝字，与设置区一致），
// dark=true 深底（截图工具栏）。含圆角、行高、选中对勾、阴影与半透明底。
void styleMenu(QMenu* menu, bool dark = false);

// 应用图标（托盘 / 窗口共用）。优先使用打包进资源的多尺寸
// :/icons/app-<size>.png（16/24/32/48/64/128/256，缺哪个跳哪个），
// 全部缺失时回退到代码绘制的多尺寸图标。
QIcon appIcon();

// 统一线性图标工厂（供各窗口用）：2.0px 圆头描边、24 视图框、
// 无彩色背景，颜色默认取中性深灰。name 取值：
//   camera（截图） text（文字翻译） scan（OCR 提取） pin（贴图）
//   settings（滑杆） folder（打开目录） refresh（重载） close（关闭）
//   check（确认） copy（复制） save/download（保存/导出） translate（双语言方块）
//   image（图片） clipboard（剪贴板） eye / eye-off（显示/隐藏密钥）
//   plus / minus chevron-down chevron-up trash（清空/删除）
//   power（退出） shield（管理员） backup（备份/历史）
// 未知 name 返回空 QIcon（调用方应回退到文字按钮）。
QIcon lineIcon(const QString& name, const QColor& color = QColor(), int size = 20);

// 带线性图标的幽灵按钮（图标 + 可选文字）；text 为空时为纯图标按钮。
QPushButton* iconButton(const QString& iconName, const QString& text,
                        const QString& toolTip, QWidget* parent = nullptr);

// 统一表单行：左标签列固定宽、右控件列自动伸展，可选控件下方说明文字。
// 替代各页面分散的 QFormLayout + QLabel 拼接，保证标签列/控件列/说明缩进一致。
class FormGrid : public QWidget
{
public:
    explicit FormGrid(QWidget* parent = nullptr);
    void addRow(const QString& label, QWidget* field, const QString& help = QString());
    void addRow(const QString& label, QLayout* field, const QString& help = QString());
    void setLabelWidth(int width);

private:
    QGridLayout* m_grid = nullptr;
    int m_row = 0;
    int m_labelWidth = 124; // 容纳「OCR 提取剪贴板图片」等长标签不截断
};

// 无边框圆角窗口外壳：给宿主窗口装自定义标题栏（品牌标 + 标题/副标题 +
// 最小化/最大化/关闭），带柔和阴影、整窗拖动、边缘拖拽缩放与最大化贴边。
// 构造时接管 host：设置为 Frameless + 透明底，并在 host 上建立外层阴影留白。
// 使用：在 host 构造最开始 new UiStyle::WindowShell(host, 标题, 副标题)，
// 之后所有内容都加进 shell->body()；host 原 windowTitle 仍保留给系统/无障碍。
class WindowShell : public QFrame
{
public:
    explicit WindowShell(QWidget* host, const QString& title,
                         const QString& subtitle = QString(),
                         bool maximizable = true);
    QVBoxLayout* body() const { return m_body; }
    void setSubtitle(const QString& subtitle);
    void addHeaderWidget(QWidget* widget);
    void minimizeWindow();
    void toggleMaximized();
    void closeWindow();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void applyWindowState();
    void layoutResizeHandles();
    QWidget* m_host = nullptr;
    QVBoxLayout* m_hostLayout = nullptr;
    QVBoxLayout* m_body = nullptr;
    QHBoxLayout* m_barLayout = nullptr;
    QWidget* m_bar = nullptr;
    QLabel* m_title = nullptr;
    QLabel* m_subtitle = nullptr;
    QPushButton* m_maxBtn = nullptr;
    QList<QWidget*> m_resizeHandles;
    bool m_maximizable = true;
};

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

// 结果出现 / 切换时的轻淡入（170ms OutCubic）；不改变布局尺寸，结束后摘掉效果
void fadeInWidget(QWidget* w, int duration = 170);

// 弹出保存对话框把纯文本写入 .txt；返回保存路径（取消或失败返回空串，error 给出原因）
QString exportText(QWidget* parent, const QString& text, const QString& suggestedName,
                   QString* error = nullptr);

} // namespace UiStyle
