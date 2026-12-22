#pragma once
#include <QDialog>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QPushButton;
class QSpinBox;

class AppSettings;

// 设置界面：常规 / 快捷键 / OCR / 翻译 / 网络 / 保存
class SettingsDialog : public QDialog
{
public:
    explicit SettingsDialog(AppSettings* settings, QWidget* parent = nullptr);

private:
    void buildGeneralTab();
    void buildHotkeyTab();
    void buildOcrTab();
    void buildTranslateTab();
    void buildNetworkTab();
    void buildSaveTab();
    void save();

    AppSettings* m_settings = nullptr;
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
