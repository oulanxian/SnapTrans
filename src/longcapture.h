#pragma once
#include <QImage>
#include <QPoint>
#include <QRect>
#include <QWidget>
#include <cstdint>
#include <vector>

class QLabel;
class QScreen;
class QTimer;
class QToolButton;

// ---------------------------------------------------------------------------
// LongStitcher：长截图帧拼接器（纯图像逻辑，无 UI，可单测）
//
// 用法：把滚动过程中连续抓到的选区帧依次喂给 addFrame()，最后 stitched()
// 取长图。帧间靠行签名匹配求垂直偏移：
//   - 每行压成 24 段灰度均值签名，逐候选偏移比较行签名（容忍光标/动画/
//     滚动条等少量行差异，忽略最差一段以容忍右侧滚动条变化）；
//   - 固定头尾容忍：相邻帧顶部/底部逐行完全相同的连续带判定为 sticky
//     header/footer，匹配与拼接都排除它们——header 只保留第一帧的、
//     footer 用最新帧刷新，长图里各出现一次；
//   - 支持向下滚动（内容上移，偏移为正）与回滚向上补图（偏移为负，
//     新内容拼到顶部）；
//   - 宽度不一致的帧先等比缩放到首帧宽度（DPR/窗口尺寸变化时兜底）；
//   - 无足够重叠（滚太快）或匹配不可信时拒绝该帧且不污染已有长图，
//     调用方应提示用户放慢滚动后继续喂帧（下一帧仍与最后接受帧匹配）。
//
// 已知限制：大面积纯色/周期性纹理（条纹表格等）偏移可能多义，此时优先
// 取与上次偏移最接近者；内容本身有大面积动画（视频）时匹配率会下降。
// ---------------------------------------------------------------------------
class LongStitcher
{
public:
    enum class AddResult {
        FirstFrame,       // 首帧，长图已建立
        Appended,         // 已拼接，长图变高（或向上补图）
        Merged,           // 已接受但内容落在已有长图范围内，高度不变
        NoChange,         // 与上一帧内容相同（没滚动/已到底），未计数
        RejectedNoOverlap,// 找不到可信重叠（滚太快/内容跳变），帧被拒绝
        RejectedInvalid,  // 空帧/尺寸非法/超过高度上限，帧被拒绝
    };

    LongStitcher() = default;

    // 喂入一帧选区图（物理像素；alpha 忽略，按 RGB 处理）。
    AddResult addFrame(const QImage& frame);

    QImage stitched() const; // 当前长图副本（无帧时为空图）
    void reset();
    int frameCount() const { return m_frameCount; }   // 已接受帧数（不含 NoChange/拒绝）
    int totalHeight() const { return m_canvasH; }
    int width() const { return m_canvas.width(); }
    int lastShift() const { return m_lastShift; }     // 最近一次接受帧的垂直偏移（像素，正=向下滚）
    double lastConfidence() const { return m_lastConfidence; } // 最近匹配的重叠行命中率 0..1
    int headerHeight() const { return m_headerH; }    // 检出的固定头高度（像素）
    int footerHeight() const { return m_footerH; }    // 检出的固定尾高度（像素）

    // 长图高度上限（防无限滚动吃内存），默认 100000 像素
    void setMaxHeight(int px) { m_maxHeight = px; }
    int maxHeight() const { return m_maxHeight; }

private:
    struct RowSig {
        static constexpr int kSegs = 24;
        uint8_t seg[kSegs] = {};
        uint64_t hash = 0; // 量化签名哈希（快速判等：固定头尾检测/整帧判同）
    };
    static std::vector<RowSig> signatures(const QImage& img);
    static bool rowsMatch(const RowSig& a, const RowSig& b);
    // 在 prev/new 内容区之间找偏移 d（new 内容顶相对 prev 内容顶的位移，
    // 正 = 向下滚动）。成功返回 true 并给出命中率。
    bool findShift(const std::vector<RowSig>& prevSig, int prevTop, int prevBottom,
                   const std::vector<RowSig>& newSig, int newTop, int newBottom,
                   int& shiftOut, double& confidenceOut) const;
    void refreshFooter(const QImage& frame); // 用最新帧的固定尾刷新长图底部

    QImage m_canvas;        // 长图缓冲（含 header + 内容 + footer），Format_RGB32；
                            // 实际高度可能大于逻辑高度（预留容量，免每帧整图拷贝）
    int m_canvasH = 0;      // 长图逻辑高度
    QImage m_prevFrame;     // 最后接受帧（已归一宽度，Format_RGB32）
    std::vector<RowSig> m_prevSig;
    int m_prevContentTop = 0; // prev 帧内容区顶在长图内容坐标系中的位置
    int m_headerH = 0;
    int m_footerH = 0;
    bool m_bandsKnown = false; // 固定头尾是否已检出（首个有位移的帧对确定，之后不变）
    int m_frameCount = 0;
    int m_lastShift = 0;
    double m_lastConfidence = 0.0;
    int m_maxHeight = 100000;
};

// ---------------------------------------------------------------------------
// LongCaptureSession：长截图会话 UI
//
// 给定选区（全局逻辑坐标）与所属屏幕，显示：
//   - 选区外侧半透明边框（鼠标穿透，不进截图）；
//   - 深色控制条（与 CaptureOverlay 工具栏同风格）：长图缩略预览、
//     状态文字（帧数/尺寸/提示）、「自动滚动」开关、「完成」「取消」。
// 构造即开始：先抓首帧，之后定时抓帧喂 LongStitcher；用户可手动滚动
// 目标窗口，或点「自动滚动」由程序代滚。完成发 finished(长图)，
// 取消/Esc 发 cancelled()；信号发出后对象 deleteLater 自毁，勿再持有指针。
//
// 自动滚动实现（平台差异）：
//   QWheelEvent 只能投递给本进程窗口，滚不动其他应用，故用平台注入：
//   - Windows：SetCursorPos 到选区中心 + SendInput 滚轮；
//   - macOS：CGEvent 滚轮事件（需系统「辅助功能」授权，未授权时事件被
//     系统丢弃，表现为滚不动——状态栏会提示改手动）；
//   - Linux/X11：XTest 模拟滚轮按键（构建时有 libXtst 才启用）；
//   - Linux/Wayland：协议禁止注入且 grabWindow 通常拿不到画面，
//     自动滚动按钮禁用并提示手动（手动抓帧在 Wayland 下同样受限，
//     这是平台限制，需走 xdg-desktop-portal，暂未实现）。
// 连续两帧无变化判定已滚到底，自动停止并提示可完成。
// ---------------------------------------------------------------------------
class LongCaptureSession : public QWidget
{
    Q_OBJECT
public:
    // selectionGlobal：选区矩形（全局逻辑坐标，与 QScreen::geometry 同系）；
    // screen 为空时按选区中心找屏，仍找不到取主屏。
    LongCaptureSession(const QRect& selectionGlobal, QScreen* screen = nullptr,
                       QWidget* parent = nullptr);
    ~LongCaptureSession() override;

    // 自动滚动每步滚轮量（120 = 一格；负数 = 向下滚），默认 -240（两格）
    void setAutoScrollDelta(int delta) { m_scrollDelta = delta; }
    int autoScrollDelta() const { return m_scrollDelta; }
    bool isAutoScrolling() const { return m_autoScroll; }
    const LongStitcher& stitcher() const { return m_stitcher; }

public slots:
    void setAutoScrolling(bool on);
    void finish(); // 等同点「完成」
    void cancel(); // 等同点「取消」/ Esc

signals:
    void finished(const QImage& longImage);
    void cancelled();

protected:
    void paintEvent(QPaintEvent*) override; // 手动画深色圆角底（半透明顶层窗 QSS 背景不绘制）
    void keyPressEvent(QKeyEvent*) override;
    void closeEvent(QCloseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;  // 拖动控制条（避开内容）
    void mouseMoveEvent(QMouseEvent*) override;

private:
    void buildUi();
    void placeBar();
    QImage grabSelection();          // 抓选区当前画面（物理像素），失败返回空图
    LongStitcher::AddResult captureOnce(); // 抓一帧喂拼接器并更新 UI
    void scheduleAutoStep();         // 自动滚动：滚一步 -> 等待 -> 抓帧 -> 循环
    bool sendScroll();               // 平台滚轮注入，成功返回 true
    void updateStatus(const QString& extra = {});
    void updatePreview();
    void teardown();                 // 关定时器/边框窗（finish/cancel 共用）

    QRect m_selection;               // 全局逻辑坐标
    QScreen* m_screen = nullptr;
    qreal m_dpr = 1.0;
    LongStitcher m_stitcher;

    QWidget* m_border = nullptr;     // 选区边框窗（顶层、鼠标穿透）
    QLabel* m_preview = nullptr;
    QLabel* m_status = nullptr;
    QToolButton* m_autoBtn = nullptr;
    QTimer* m_grabTimer = nullptr;   // 手动模式定时抓帧
    bool m_autoScroll = false;
    bool m_autoSupported = true;
    int m_scrollDelta = -240;
    int m_noChangeStreak = 0;        // 自动模式连续无变化计数（判到底）
    int m_autoGeneration = 0;        // 自动滚动链代次，防暂停/恢复后双链并行
    bool m_done = false;
    QPoint m_dragOffset;
    bool m_dragging = false;
};
