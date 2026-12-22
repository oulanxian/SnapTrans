#pragma once
#include <QImage>
#include <QPixmap>
#include <QPoint>
#include <QSet>
#include <QWidget>

class QMenu;

// 贴图窗口：无边框置顶，滚轮缩放（锚点跟随鼠标）、拖拽移动、
// Alt+滚轮调透明度、双击关闭、右键菜单（点击穿透等）
class PinWindow : public QWidget
{
    Q_OBJECT
public:
    PinWindow(const QImage& image, const QPoint& atGlobal, QWidget* parent = nullptr);
    ~PinWindow() override;

    static void pinImage(const QImage& image, const QPoint& atGlobal);
    static void setAllClickThrough(bool on);
    static void closeAll();

    void setClickThrough(bool on);
    bool isClickThrough() const { return m_clickThrough; }

protected:
    bool event(QEvent* e) override;
    void paintEvent(QPaintEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void closeEvent(QCloseEvent*) override;

private:
    void applyZoom(qreal newZoom, const QPoint& anchorGlobal);
    qreal maxZoom() const; // 受显示像素总量上限约束的放大倍数上限
    void updateDisplayPixmap();
    void applyDprChange(); // 换屏/缩放变化后按新 DPR 重算尺寸
    void resetZoom();
    void saveToFile();
    void copyImage();
    void makeMenu();

    QPixmap m_src;          // 原图（DPR 已设置）
    QPixmap m_display;      // 当前缩放后的显示图
    qreal m_zoom = 1.0;
    qreal m_dpr = 1.0;
    bool m_clickThrough = false;
    bool m_dragging = false;
    QPoint m_dragOffset;
    QMenu* m_menu = nullptr;

    static QSet<PinWindow*> s_all;
};
