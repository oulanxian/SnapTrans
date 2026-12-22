#pragma once
#include <QDialog>

#include "appsettings.h"

class QCheckBox;
class QComboBox;
class QLineEdit;
class QPushButton;
class QSpinBox;

// 设置界面：常规 / 快捷键 / OCR / 翻译 / 网络 / 保存
// 保存时先重读磁盘配置再合并本对话框改动过的字段，
// 不会冲掉对话框打开期间托盘/手改的改动（包括密钥）。
class SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SettingsDialog(AppSettings* settings, QWidget* parent = nullptr);
    ~SettingsDialog() override;

signals:
    // 热键录制开始/结束：总控据此暂停/恢复全局热键
    void hotkeyRecordingChanged(bool recording);

private:
    void buildGeneralTab();
    void buildHotkeyTab();
    void buildOcrTab();
    void buildTranslateTab();
    void buildNetworkTab();
    void buildSaveTab();
    bool save();       // 校验 + 合并 + 写入；失败已弹窗定位，返回 false 不关闭
    bool isDirty() const;
    void addTabPage(QWidget* page, const QString& title);

    AppSettings* m_settings = nullptr;
    AppSettings m_initial; // 打开时的快照，用于只合并改动字段
    bool m_recording = false;
    class QTabWidget* m_tabs = nullptr;

    // 常规
    QComboBox* m_language = nullptr;
    QCheckBox* m_desktopSprite = nullptr;
    QComboBox* m_autoStart = nullptr;
    QCheckBox* m_autoBackup = nullptr;
    QPushButton* m_backupNow = nullptr;

    // 热键
    QPushButton* m_snipKeyBtn = nullptr;
    QPushButton* m_pinKeyBtn = nullptr;
    QPushButton* m_textKeyBtn = nullptr;
    QPushButton* m_ocrKeyBtn = nullptr;

    // OCR
    QComboBox* m_ocrModel = nullptr;

    // 翻译
    QComboBox* m_engine = nullptr;
    QLineEdit* m_deeplKey = nullptr;
    QLineEdit* m_baiduAppId = nullptr;
    QLineEdit* m_baiduKey = nullptr;
    QLineEdit* m_localModel = nullptr;
    QSpinBox* m_localThreads = nullptr;
    QPushButton* m_localBrowseBtn = nullptr;
    QComboBox* m_targetLang = nullptr;
    QComboBox* m_fallbackLang = nullptr;

    // 网络
    QComboBox* m_proxyMode = nullptr;
    QLineEdit* m_proxyHost = nullptr;
    QSpinBox* m_proxyPort = nullptr;

    // 保存
    QLineEdit* m_saveDir = nullptr;
};
