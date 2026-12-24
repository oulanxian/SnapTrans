#pragma once
#include <QDialog>
#include <QList>

#include "appsettings.h"
#include "cloudsync.h"

class QCheckBox;
class QCloseEvent;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTimer;
class QWidget;

// 设置界面：常规 / 快捷键 / OCR / 翻译 / 网络 / 截图保存 / 云同步
// （截图保存页含：延时/静默截图、截图后动作链、历史上限、术语表预留开关、保存目录）
// 自动保存：每个控件改动经 500ms 防抖（离散动作立即）落盘并生效，无保存/取消按钮。
// 落盘时先重读磁盘配置再合并本对话框改动过的字段，
// 不会冲掉对话框打开期间托盘/手改的改动（包括密钥）。
// 校验失败不弹窗：在对应页面顶部红字提示，该项不落盘且控件恢复原值，其余改动照常保存。
class SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SettingsDialog(AppSettings* settings, QWidget* parent = nullptr);
    ~SettingsDialog() override;

    void showCloudSyncPage(); // 切到云同步页（托盘/预览入口）
    // 同步状态回写卡片：开始时 syncing=true，引擎 finished 后传结果并置 false
    void setCloudSyncStatus(const QDateTime& at, const QString& status, bool syncing);

signals:
    // 热键录制开始/结束：总控据此暂停/恢复全局热键
    void hotkeyRecordingChanged(bool recording);
    // 自动保存成功落盘后发出：总控据此重载热键/OCR/自启/代理/精灵（原保存按钮的生效路径）
    void settingsChanged();
    // 云同步卡「立即同步」：已先自动保存，总控据此调 SyncEngine，
    // finished 后回调 setCloudSyncStatus(...) 回写 lastSync 并解除忙碌态。
    void cloudSyncRequested(const CloudSyncSettings& settings);

protected:
    void closeEvent(QCloseEvent* event) override;
    void reject() override; // Esc 等关闭路径同样先落盘再以 Accepted 关闭，触发总控重载

private:
    void buildGeneralTab();
    void buildHotkeyTab();
    void buildOcrTab();
    void buildTranslateTab();
    void buildNetworkTab();
    void buildSaveTab();
    void buildCloudTab();
    void addPage(QWidget* page, const QString& title, const QString& iconName);
    void showPage(int index);

    // 自动保存：scheduleSave 防抖 500ms；flushSave 立即落盘（无改动时为 no-op 返回 true）。
    // commitSave 校验 + 合并 + 写入；校验失败的单项恢复原值并就地红字，其余照常落盘；
    // 仅写盘失败返回 false。
    void scheduleSave();
    bool flushSave();
    bool commitSave();
    bool isDirty() const;
    CloudSyncSettings cloudSettingsNormalized() const; // 卡片值（lastSync 以快照为准）
    // 每页顶部状态/错误标签（下标与页面一致）
    void addPageStatus(class QVBoxLayout* pageLay, QWidget* page);
    void showStatus(int pageIndex, const QString& text, bool isError);
    void refreshStatusCards(); // 常规/网络/保存页只读状态行随自动保存刷新
    void applyEngineUi();      // 引擎切换时本地/AI 卡片启用与高亮
    void fetchAiModels();
    void testAiConnection();

    AppSettings* m_settings = nullptr;
    AppSettings m_initial; // 上次落盘快照，用于只合并改动字段与校验失败恢复原值
    bool m_recording = false;
    QStackedWidget* m_pages = nullptr;
    QList<QPushButton*> m_navBtns;
    QList<QLabel*> m_pageStatus;
    QTimer* m_saveTimer = nullptr;
    QTimer* m_statusTimer = nullptr;

    // 常规
    QComboBox* m_language = nullptr;
    QCheckBox* m_desktopSprite = nullptr;
    QComboBox* m_accentCombo = nullptr;
    QCheckBox* m_hideOnCapture = nullptr;
    QComboBox* m_autoStart = nullptr;
    QCheckBox* m_autoBackup = nullptr;
    QPushButton* m_backupNow = nullptr;
    QLabel* m_statusOcr = nullptr;
    QLabel* m_statusEngine = nullptr;

    // 热键
    QPushButton* m_snipKeyBtn = nullptr;
    QPushButton* m_pinKeyBtn = nullptr;
    QPushButton* m_textKeyBtn = nullptr;
    QPushButton* m_ocrKeyBtn = nullptr;

    // OCR
    QComboBox* m_ocrModel = nullptr;

    // 翻译
    QComboBox* m_engine = nullptr;
    QWidget* m_aiCard = nullptr;
    QWidget* m_localCard = nullptr;
    QComboBox* m_aiProtocol = nullptr;
    QLineEdit* m_aiBaseUrl = nullptr;
    QLineEdit* m_aiApiKey = nullptr;
    QComboBox* m_aiModel = nullptr; // 可编辑：手填或从获取的列表选
    QPushButton* m_aiFetchBtn = nullptr;
    QPushButton* m_aiTestBtn = nullptr;
    QLabel* m_aiStatus = nullptr;
    QString m_lastAiProtocol; // 协议切换时判断 Base URL 是否仍为上一协议默认值
    QLineEdit* m_localModel = nullptr;
    QSpinBox* m_localThreads = nullptr;
    QPushButton* m_localBrowseBtn = nullptr;
    QComboBox* m_targetLang = nullptr;
    QComboBox* m_fallbackLang = nullptr;

    // 网络
    QComboBox* m_proxyMode = nullptr;
    QLineEdit* m_proxyHost = nullptr;
    QSpinBox* m_proxyPort = nullptr;
    QLabel* m_statusProxyMode = nullptr;
    QLabel* m_statusProxyAddr = nullptr;
    QLabel* m_statusNetEngine = nullptr; // 网络页当前翻译引擎（随自动保存刷新）

    // 截图保存
    QComboBox* m_captureDelay = nullptr;   // 延时截图秒数 0/3/5/10
    QCheckBox* m_silentCapture = nullptr;  // 静默截图开关
    QLineEdit* m_silentDir = nullptr;      // 静默截图目录（空=跟随保存目录）
    QPushButton* m_silentBrowseBtn = nullptr;
    QCheckBox* m_actionCopy = nullptr;     // 动作链：自动复制
    QCheckBox* m_actionOcr = nullptr;      // 动作链：自动 OCR
    QCheckBox* m_actionPin = nullptr;      // 动作链：自动贴图
    QCheckBox* m_actionSave = nullptr;     // 动作链：自动存文件
    QSpinBox* m_historyLimit = nullptr;    // 历史上限
    QCheckBox* m_glossary = nullptr;       // 术语表开关
    CloudSyncCard* m_cloudCard = nullptr;  // 云同步页卡片
    QLineEdit* m_saveDir = nullptr;
    QLabel* m_statusSaveDir = nullptr;
    QLabel* m_statusCapture = nullptr;     // 延时/静默/动作链只读摘要
};
