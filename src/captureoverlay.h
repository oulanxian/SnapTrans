#pragma once
#include <QImage>
#include <QPixmap>
#include <QPoint>
#include <QRect>
#include <QWidget>

class QButtonGroup;
class QLabel;
class QLineEdit;
class QScreen;
class QToolButton;

class AppSettings;

// 全屏“冻结”截图框选层：拖拽选区 / 单击选窗口 / 手柄调整 / 放大镜取色 /
// 标注编辑（矩形/椭圆/箭头/画笔/高亮/马赛克/文字）+ 工具栏
class CaptureOverlay : public QWidget
{
    Q_OBJECT
public:
    struct AnnoItem {
        enum Kind { Rect, Ellipse, Line, Arrow, ArrowBoth, Pen, Highlight, Mosaic, Text, Number };
        Kind kind = Rect;
        QColor color;
        int width = 4;          // 笔宽；文字工具同时决定字号
        QRect rect;             // Rect/Ellipse/Mosaic
        QPoint p1, p2;          // Line/Arrow/ArrowBoth：p1=按下点，p2=松开点（箭头指向 p2）
        QVector<QPoint> points; // Pen/Highlight
        QString text;
        QPoint textPos;         // 文字可见包围盒的左上角（非基线）
        // 马赛克渲染缓存：同一物理矩形重复绘制时免于每帧全量重算
        mutable QImage mosaicCache;
        mutable QRect mosaicCacheRect; // 缓存对应的物理矩形
    };

    enum class Tool { Select, Rect, Ellipse, Line, Arrow, ArrowBoth, Pen, Highlight,
                      Mosaic, Text, Number, Eraser };

    // OCR 识别与截图翻译结果优先进精灵聊天气泡，不可用时回退独立结果面板
    CaptureOverlay(QScreen* screen, const AppSettings* settings,
                   QWidget* parent = nullptr);

    QImage cropSelection() const;  // 纯选区图像（物理像素，不含标注）
    QImage finalImage() const;     // 含全部标注的成品图

    // 待执行动作：先框选，选区成立后自动执行（只跑一次）。
    // 精灵外环 ratio/print/longcapture/gif/qr（dropper 走独立取色层）；
    // 小窗「截图识别/截图翻译」ocr/translate：框选松手直接识别/翻译进气泡，
    // 不再点工具栏 OCR/翻译钮。Esc 取消整个框选；选区太薄未触发时可
    // 调整选区/Enter 确认执行，工具栏按钮仍保留作兜底。
    void setPendingAction(const QString& action) { m_pendingAction = action; }

signals:
    void finished();
    // 截图工具栏的 OCR / 截图翻译：交给主控转交精灵气泡（不可用回退结果面板）
    void ocrRequested(const QImage& image, const QPoint& atGlobal);
    void translateRequested(const QImage& image, const QPoint& atGlobal);
    // 贴图：交给主控创建 PinWindow 并接其 OCR/翻译信号（原位 atGlobal）
    void pinRequested(const QImage& image, const QPoint& atGlobal);
    // 长截图：选区（全局逻辑坐标）+ 所属屏幕，交给主控启动 LongCaptureSession
    void longCaptureRequested(const QRect& selectionGlobal, QScreen* screen);
    // GIF 录制：选区（全局逻辑坐标）+ 所属屏幕，交给主控启动 GifRecorderUi
    void recordRequested(const QRect& selectionGlobal, QScreen* screen);
    // 截图完成点（复制/保存/贴图/OCR/翻译任一动作成功后、finished 前发出）：
    // image=含标注成品图（入历史/动作链），ocrImage=未标注选区图（动作链 OCR 用），
    // source=copy/save/pin/ocr/translate，主控据此跳过动作链中已手动执行的同项。
    void captureCompleted(const QImage& image, const QImage& ocrImage,
                          const QString& source, const QPoint& atGlobal);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void keyReleaseEvent(QKeyEvent*) override;
    bool eventFilter(QObject* obj, QEvent* ev) override;

private slots:
    void onCopy();
    void onSave();
    void onPin();
    void onOcr();
    void onTranslate();
    void onLongCapture();
    void onQrDecode();
    void onColorPick();
    void onPrint();
    void onRecord();
    void onCancel();

private:
    enum class State { Idle, Dragging, Selected, Moving, Resizing };

    // --- UI ---
    void buildToolbar();
    void buildMiniWheel();       // 精灵钮迷你轮盘（拆出的 6 个不常用功能）
    void toggleMiniWheel();
    void placeMiniWheel();
    void runExtraAction(const QString& action); // 比例/打印/长截图/GIF/二维码/取色
    void placeToolbar();
    void updateColorButton();
    void updateUndoButtons();

    // --- 选区 ---
    void setSelected(const QRect& r, bool clearAnnos = false);
    void finish();
    int handleAt(const QPoint& p) const;
    void updateHoverCursor(const QPoint& pos); // 按状态/工具/手柄方位切换光标形状
    QRect detectWindowRect() const;
    void drawRegion(QPainter& p, const QRect& r) const;   // 选区内原图
    void drawChrome(QPainter& p, const QRect& r, bool dashed) const; // 边框/手柄
    void drawMagnifier(QPainter& p) const;
    void drawHint(QPainter& p) const;
    QRect toPhysical(const QRect& logical) const;
    QPoint clampToScreen(const QPoint& p) const;   // 钳制到本屏逻辑坐标范围
    QRect clampMoveToScreen(const QRect& r) const; // 移动时整框钳制屏内（保尺寸）
    QRect normalizedSel() const { return m_sel.normalized(); }

    // --- 标注 ---
    void drawAnno(QPainter& p, const AnnoItem& a) const;
    QRect annoBounding(const AnnoItem& a) const;
    int hitAnno(const QPoint& p) const;                   // 命中的标注索引
    bool annoHit(const AnnoItem& a, const QPoint& p) const; // 精确命中（非包围盒）
    void updateActiveAnno(const QPoint& pos);   // 绘制中更新活动标注（钳制选区内）
    void moveSelectionTo(const QPoint& pos);    // 移动选区（标注同步平移）
    void resizeSelectionTo(const QPoint& pos);  // 手柄缩放（拖过对边自动翻转）
    QPoint clampedAnnoDelta(const QPoint& delta) const; // 移动标注时钳制在选区内
    void startTextEdit(const QPoint& at);
    void commitTextEdit();
    void setTool(Tool t);
    void setGroupTool(Tool t);
    void syncToolButtons();
    void pushUndo();
    void pushUndoSnapshot(const QList<AnnoItem>& snapshot);
    void trimUndoStacks();
    void translateUndoStacks(const QPoint& d); // 选区移动后撤销栈同步平移
    void undoAnno();
    void redoAnno();
    static int fontPxFor(int w);
    void nudgeSelection(int dx, int dy);   // 方向键 1px 移动（Shift 加速）
    void growSelection(int dx, int dy);    // Ctrl+方向键调整选区大小
    void applyAspectConstraint();          // 拖拽时按锁定比例/尺寸修正选区
    void rememberLastSelection();          // 动作完成后记忆选区（全局坐标）
    void eraseAnnoAt(const QPoint& p);     // 橡皮擦：删除命中处的标注

    QScreen* m_screen = nullptr;
    const AppSettings* m_settings = nullptr;
    QPixmap m_shot;      // 带 DPR 的整屏截图（多屏时为拼接后的虚拟桌面）
    QImage m_shotImage;  // 物理像素图像（取色/裁剪/马赛克用，DPR 已抹平）
    qreal m_dpr = 1.0;   // 拼接画布的基准 DPR（所有屏中的最大值）
    QPoint m_virtOrigin; // 虚拟桌面左上角的全局逻辑坐标（本地坐标 = 全局 - 此值）

    State m_state = State::Idle;
    QPoint m_pressPt;        // 本次按下位置（本地逻辑坐标）
    QPoint m_pressGlobal;
    QRect m_sel;             // 选区（逻辑坐标）
    QRect m_startSel;        // 移动/缩放起始选区
    QList<AnnoItem> m_startAnnos; // 移动选区起始标注快照（标注随选区平移）
    QRect m_prevSel;         // 重新框选前的选区（Esc/单击落空时恢复）
    bool m_hasPrevSel = false;
    int m_handle = -1;       // 正在拖拽的手柄索引 0..7
    QRect m_windowRect;      // Idle 状态下光标处窗口
    QPointF m_cursorLocal;

    // 标注状态
    Tool m_tool = Tool::Select;
    QColor m_annoColor = QColor(255, 59, 48);
    int m_annoWidth = 4;
    QList<AnnoItem> m_annos;
    QList<QList<AnnoItem>> m_undoStack;
    QList<QList<AnnoItem>> m_redoStack;
    bool m_drawingAnno = false;
    bool m_movingAnno = false;
    bool m_erasing = false;        // 橡皮擦拖动中
    AnnoItem m_activeItem;
    QPoint m_annoStart;
    int m_hitAnnoIndex = -1;      // 选中的标注（可拖动/Del 删除）
    QPoint m_hitAnnoOffset;
    QPoint m_pendingTextPos;
    QLineEdit* m_textEdit = nullptr;
    bool m_finished = false; // finish() 防重入（信号只发一次）
    bool m_saving = false;   // 保存对话框防重入

    QWidget* m_toolbar = nullptr; // 容器（单行）
    QToolButton* m_colorBtn = nullptr;
    QToolButton* m_widthBtn = nullptr;
    QToolButton* m_undoBtn = nullptr;
    QToolButton* m_redoBtn = nullptr;
    QToolButton* m_selectBtn = nullptr;
    QToolButton* m_shapeBtn = nullptr;   // 图形组（矩形/椭圆）
    QToolButton* m_lineBtn = nullptr;    // 线条组（直线/箭头/双箭头）
    QToolButton* m_penBtn = nullptr;     // 画笔组（画笔/荧光笔）
    QToolButton* m_mosaicBtn = nullptr;
    QToolButton* m_textBtn = nullptr;
    Tool m_groupShape = Tool::Rect;      // 各组记住的子工具
    Tool m_groupLine = Tool::Arrow;
    Tool m_groupPen = Tool::Pen;
    QLabel* m_sizeLabel = nullptr;

    // 选区约束与状态
    qreal m_aspect = 0.0;        // 宽高比锁定（0=自由）
    QSize m_lockSize;            // 固定尺寸锁定（空=无）
    int m_nextNumber = 1;        // 步骤编号标注的下一个序号
    bool m_spaceHeld = false;    // 按住空格临时隐藏全部标注预览原图
    QToolButton* m_ratioBtn = nullptr;   // 已拆到迷你轮盘，不在工具栏
    QToolButton* m_numberBtn = nullptr;
    QToolButton* m_eraserBtn = nullptr;
    QToolButton* m_spriteBtn = nullptr;  // 工具栏精灵钮：展开迷你轮盘
    QWidget* m_miniWheel = nullptr;      // 迷你轮盘面板（工具栏上方弹出）
    QString m_pendingAction;             // 待执行动作（选区成立后跑，见 setPendingAction）
    bool m_suppressPendingOnce = false;  // Esc 恢复旧选区时不误触发待执行动作

    static constexpr int kHandleSize = 8;
};
