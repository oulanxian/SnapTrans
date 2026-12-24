#pragma once
#include <QImage>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QScreen>
#include <QStringList>
#include <QWidget>

class QLabel;
class QPushButton;
class QTimer;

// 选区 GIF 录制：红框围住录制区域（中心透明不遮内容），小控制条显示时长、
// 停止 / 取消；抓帧用 QScreen::grabWindow（录制时截图层已关闭，不会录进自己）。
// 停止后编码在后台线程完成，再弹保存对话框；编码器为自含实现
//（GIF89a + 全局 216 色 Web 安全调色板 + LZW，无第三方依赖）。
class GifRecorderUi : public QWidget
{
    Q_OBJECT
public:
    // selGlobal：录制区域（全局逻辑坐标）；screen：区域所在屏（抓帧基准）
    GifRecorderUi(const QRect& selGlobal, QScreen* screen, QWidget* parent = nullptr);
    ~GifRecorderUi() override;

signals:
    void finished(); // 录制会话结束（保存/取消/失败均可），主控可清理

public:
    void startFraming(); // 显示红框与控制条并开始抓帧

protected:
    void paintEvent(QPaintEvent*) override;
    void keyPressEvent(QKeyEvent* e) override;
    bool eventFilter(QObject* obj, QEvent* ev) override;

private:
    void stopAndEncode();
    void cancel();
    void tickTime();

    QRect m_selGlobal;          // 录制区域（全局逻辑坐标）
    QPointer<QScreen> m_screen; // 抓帧所用屏
    qreal m_dpr = 1.0;
    QTimer* m_frameTimer = nullptr;   // 抓帧（10fps）
    QTimer* m_clockTimer = nullptr;   // 计时刷新（0.5s）
    QElapsedTimer* m_elapsed = nullptr;
    QList<QImage> m_frames;
    bool m_encoding = false;

    // 控制条（独立小窗，默认放选区下方外侧，可拖动）
    QWidget* m_ctrl = nullptr;
    QLabel* m_timeLabel = nullptr;
    QPushButton* m_stopBtn = nullptr;
    QPushButton* m_cancelBtn = nullptr;
    bool m_draggingCtrl = false;
    QPoint m_ctrlDragOffset;
};

// 纯函数编码：把帧序列写成 GIF89a（循环播放）。
// frames 需尺寸一致；delayMs 为每帧停留毫秒（写入时取整到 1/100s）。
// 失败时返回 false 并给出原因。
namespace GifWriter {
bool writeGif(const QString& path, const QList<QImage>& frames, int delayMs, QString* err);
}
