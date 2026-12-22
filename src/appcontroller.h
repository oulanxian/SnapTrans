#pragma once
#include <QObject>
#include <QPointer>
#include <QStringList>

#include "appsettings.h"

class CaptureOverlay;
class DesktopSprite;
class HotkeyManager;
class OcrToolWindow;
class QAction;
class QSystemTrayIcon;
class QTranslator;
class SettingsDialog;
class TextTranslateDialog;

// 应用总控：托盘、热键分发、截图流程、文字翻译 / OCR 提取窗口
class AppController : public QObject
{
    Q_OBJECT
public:
    explicit AppController(QObject* parent = nullptr);
    ~AppController() override;
    void start();

private slots:
    void snipRequested();
    void pinClipboardRequested();
    void textTranslateRequested();
    void ocrClipboardRequested();
    void setSpriteEnabled(bool on);
    void reloadSettings();
    void openSettings();
    void editConfig();
    void openSaveDir();
    void disablePenetration();
    void closeAllPins();
    void quitApp();

private:
    static QString withHotkey(const QString& text, const QString& key);
    QStringList registerHotkeys();
    void applyLanguage();  // 应用 Qt 内置对话框翻译
    void applyProxy();     // 全局系统代理
    void showTextDialog(); // 创建（如有需要）并显示文字翻译窗口
    void showOcrDialog();  // 创建（如有需要）并显示 OCR 提取窗口

    AppSettings m_settings;
    HotkeyManager* m_hotkeys = nullptr;
    QSystemTrayIcon* m_tray = nullptr;
    QAction* m_spriteAction = nullptr;
    DesktopSprite* m_sprite = nullptr;
    CaptureOverlay* m_overlay = nullptr;
    SettingsDialog* m_settingsDlg = nullptr;
    QTranslator* m_qtTranslator = nullptr;
    QPointer<TextTranslateDialog> m_textDlg;
    QPointer<OcrToolWindow> m_ocrDlg;
};
