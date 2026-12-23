#pragma once
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QPoint>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

class QMenu;

// 贴图窗口：无边框置顶，滚轮缩放（锚点跟随鼠标）、拖拽移动、
// Alt+滚轮 / 右键滑杆 / +/- 调透明度、右键旋转（90° 步进与任意角）、
// 右键直接 OCR / 翻译（发信号带当前显示图）、分组显隐、双击/Esc 关闭。
//
// OCR / 翻译接线：pinImage 返回新建的 PinWindow*，上层连接其
// ocrRequested / translateRequested 信号即可（忽略返回值则信号无人接收）。
// 旋转后的“当前图”指旋转后所见图（任意角时含透明边角），
// originalImage() 始终是未旋转原图；复制 / 保存用的也是当前图。
class PinWindow : public QWidget
{
    Q_OBJECT
public:
    // group 为分组名（空 = 未分组），构造后可用 setGroup 改。
    PinWindow(const QImage& image, const QPoint& atGlobal,
              const QString& group = QString(), QWidget* parent = nullptr);
    // 旧签名兼容（未分组）。
    PinWindow(const QImage& image, const QPoint& atGlobal, QWidget* parent);
    ~PinWindow() override;

    // 新建并显示一张贴图，返回其指针（所有权归窗口自身，关闭即销毁，
    // 调用方不要 delete，也不要在关闭后继续持有）。空图返回 nullptr。
    static PinWindow* pinImage(const QImage& image, const QPoint& atGlobal,
                               const QString& group = QString());

    // ---- 静态注册表：全部贴图与分组管理 ----
    static QList<PinWindow*> allPins();
    static QStringList groups();                    // 现有非空组名（排序去重）
    static QList<PinWindow*> pinsInGroup(const QString& group);
    static void hideAll();                          // 隐藏全部（不关闭）
    static void showAll();                          // 显示全部并置顶
    static void hideGroup(const QString& group);    // group 为空 = 未分组那批
    static void showGroup(const QString& group);
    static void setAllClickThrough(bool on);
    static void closeAll();

    // ---- 单张贴图 ----
    void setClickThrough(bool on);
    bool isClickThrough() const { return m_clickThrough; }

    // 文本渲染为贴图卡片（白底黑字、自动换行）；颜色值/文本贴图共用
    static bool textImage(const QString& text, QImage* out);
    // 批量显示/隐藏所有贴图（截图时避免截进画面用）
    static void setAllVisible(bool visible);

    QString group() const { return m_group; }
    void setGroup(const QString& group);            // 首尾空白会被去掉

    // 不透明度 0.3–1.0（下限防止贴图淡到找不回来）。
    qreal opacity() const { return windowOpacity(); }
    void setOpacity(qreal opacity);

    // 旋转角（度，顺时针为正，归一化到 [0,360)）。
    qreal rotation() const { return m_rotation; }
    void setRotation(qreal degrees);                // 任意角，保持中心与缩放
    void rotateBy(qreal deltaDegrees);              // 如 +90 / -90

    qreal zoom() const { return m_zoom; }
    QImage currentImage() const;                    // 旋转后所见图
    QImage originalImage() const;                   // 未旋转原图

signals:
    // 右键菜单“OCR 提取文字 / 翻译此图”触发，带当前显示图。
    void ocrRequested(const QImage& image);
    void translateRequested(const QImage& image);
    void groupChanged(const QString& group);
    void opacityChanged(qreal opacity);
    void rotationChanged(qreal degrees);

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
    void rebuildRotatedPixmap(); // 按 m_rotation 从原图生成 m_rotated
    QSizeF baseLogicalSize() const; // 旋转后图在 zoom=1 时的逻辑尺寸
    void applyDprChange(); // 换屏/缩放变化后按新 DPR 重算尺寸
    void resetZoom();
    void saveToFile();
    void copyImage();
    void promptRotation();  // 自定义角度对话框
    void promptGroup();     // 设置组名对话框
    QMenu* buildMenu();     // 每次右键现建，菜单状态（组名/透明度）不过期

    QPixmap m_src;          // 原图（未旋转，DPR 已设置）
    QPixmap m_rotated;      // 旋转后的图（rotation=0 时即原图）
    QPixmap m_display;      // 当前缩放后的显示图
    qreal m_zoom = 1.0;
    qreal m_dpr = 1.0;
    qreal m_rotation = 0.0;
    QString m_group;
    bool m_clickThrough = false;
    bool m_dragging = false;
    QPoint m_dragOffset;

    static QSet<PinWindow*> s_all;
};
