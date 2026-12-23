#pragma once
#include <QColor>
#include <QImage>
#include <QPoint>
#include <QWidget>

class QScreen;

// 全屏取色器：在已抓好的整屏图上取色（画面冻结，与 CaptureOverlay 同模式）。
//   - 放大镜：光标周围像素网格（最近邻放大）+ 中心十字标出当前像素；
//   - 读数面板：色块 + HEX（#RRGGBB）+ RGB(r, g, b)，随光标实时更新；
//   - 左键单击：复制 HEX 到剪贴板并发 picked(color)；
//     Shift+左键：复制 "rgb(r, g, b)" 形式；
//   - 方向键微调 1 物理像素（Shift+方向键 10 像素），回车确认取色；
//   - Esc / 右键：取消，发 cancelled()。
// 信号发出后对象 deleteLater 自毁（与 CaptureOverlay 一致），
// 调用方不要在信号后继续持有指针。
class ColorPickerOverlay : public QWidget
{
    Q_OBJECT
public:
    // shot：整屏截图（物理像素，DPR 元数据会被抹平后按像素取色）；
    // screen：shot 所属屏幕，决定窗口位置/尺寸；为空时取主屏，
    //         仍为空时退化为按 shot 尺寸开窗。
    explicit ColorPickerOverlay(const QImage& shot, QScreen* screen = nullptr,
                                QWidget* parent = nullptr);

    // 当前光标处颜色（无图时返回无效 QColor）
    QColor currentColor() const;

signals:
    void picked(const QColor& color); // 已复制到剪贴板后发出
    void cancelled();

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    QPoint toPhysical(const QPointF& logical) const; // 本地逻辑坐标 -> shot 物理像素
    void pick(bool rgbFormat);
    void cancel();
    QRect historySwatchRect(int i) const; // 第 i 个历史色块的屏幕区域（卡片坐标系）

    QImage m_shot;          // 物理像素整屏图（DPR 已抹平）
    QPoint m_cursorPhys;    // 当前取色像素（物理坐标）
    bool m_done = false;    // 信号防重入
    QList<QColor> m_history; // 最近拾取的颜色（持久化 colorhistory.json）
    QRect m_cardRect;       // 最近一帧卡片区域（历史色块命中检测用）

    static constexpr int kGridHalf = 7;   // 放大镜半径（像素数），网格 15x15
    static constexpr int kCell = 11;      // 放大镜每格边长（逻辑像素）
};
