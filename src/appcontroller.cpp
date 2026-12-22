#include "appcontroller.h"

#include "captureoverlay.h"
#include "desktopsprite.h"
#include "hotkeys.h"
#include "ocr.h"
#include "ocrtoolwindow.h"
#include "pinwindow.h"
#include "resultpanel.h"
#include "settingsdialog.h"
#include "systemoptions.h"
#include "texttranslatedialog.h"
#include "uistyle.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDir>
#include <QFileInfo>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QImage>
#include <QMenu>
#include <QMimeData>
#include <QNetworkProxyFactory>
#include <QScreen>
#include <QSignalBlocker>
#include <QSystemTrayIcon>
#include <QTranslator>
#include <QUrl>

AppController::AppController(QObject* parent)
    : QObject(parent)
{
    m_hotkeys = new HotkeyManager(this);
    connect(m_hotkeys, &HotkeyManager::snipTriggered,
            this, &AppController::snipRequested);
    connect(m_hotkeys, &HotkeyManager::pinClipboardTriggered,
            this, &AppController::pinClipboardRequested);
    connect(m_hotkeys, &HotkeyManager::textTranslateTriggered,
            this, &AppController::textTranslateRequested);
    connect(m_hotkeys, &HotkeyManager::ocrClipboardTriggered,
            this, &AppController::ocrClipboardRequested);
}

AppController::~AppController()
{
    delete m_sprite;
    m_sprite = nullptr;
}

QString AppController::withHotkey(const QString& text, const QString& key)
{
    return key.trimmed().isEmpty() ? text : QStringLiteral("%1 (%2)").arg(text, key);
}

void AppController::updateTrayHotkeyLabels(const QStringList& failed)
{
    auto label = [&failed](const QString& text, const QString& key) {
        QString result = withHotkey(text, key);
        if (!key.trimmed().isEmpty() && failed.contains(key))
            result += QStringLiteral("（注册失败）");
        return result;
    };
    if (m_snipAction)
        m_snipAction->setText(label(QStringLiteral("截图"), m_settings.hotkeySnip));
    if (m_textAction)
        m_textAction->setText(label(QStringLiteral("文字翻译"), m_settings.hotkeyTextTrans));
    if (m_ocrAction)
        m_ocrAction->setText(label(QStringLiteral("OCR 提取：剪贴板图片"),
                                   m_settings.hotkeyOcrClipboard));
    if (m_pinAction)
        m_pinAction->setText(label(QStringLiteral("贴图：剪贴板图像"),
                                   m_settings.hotkeyPinClipboard));
}

void AppController::showMainWindow()
{
    if (!m_settings.desktopSprite)
        setSpriteEnabled(true);
    if (m_sprite) {
        m_sprite->showSprite();
        m_sprite->openPanel();
    } else {
        showTextDialog();
    }
}

QStringList AppController::registerHotkeys()
{
    return m_hotkeys->registerAll({
        {HotkeySnip, m_settings.hotkeySnip},
        {HotkeyPinClipboard, m_settings.hotkeyPinClipboard},
        {HotkeyTextTranslate, m_settings.hotkeyTextTrans},
        {HotkeyOcrClipboard, m_settings.hotkeyOcrClipboard},
    });
}

void AppController::start()
{
    m_settings.load();
    OcrEngine::setModelVariant(m_settings.ocrModel);
    applyLanguage();
    applyProxy();

    // 退出时自动备份配置（备份含密钥明文，权限已在 backupConfig 内收紧）
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        if (m_settings.autoBackupConfig
            && SystemOptions::backupConfig(m_settings.configPath()).isEmpty())
            qWarning("SnapTrans: 退出时自动备份配置失败");
    });

    // 启动时校准自启路径（程序被移动后更新注册表/LaunchAgent/desktop 文件）；
    // 不弹 UAC：需要提权的部分只汇总提示，用户在设置中保存一次即可完成。
    const QString autoStartError = SystemOptions::applyAutoStart(
        m_settings.autoStart, QCoreApplication::applicationFilePath(),
        /*allowElevation=*/false);

    const QStringList failed = registerHotkeys();

    // 桌面精灵：常驻右下角，点击展开小窗直接 OCR / 翻译
    m_sprite = new DesktopSprite(&m_settings);
    connect(m_sprite, &DesktopSprite::screenshotRequested, this, &AppController::snipRequested);
    connect(m_sprite, &DesktopSprite::ocrClipboardRequested, this, &AppController::ocrClipboardRequested);
    connect(m_sprite, &DesktopSprite::textWindowRequested, this, &AppController::textTranslateRequested);
    connect(m_sprite, &DesktopSprite::settingsRequested, this, &AppController::openSettings);
    connect(m_sprite, &DesktopSprite::hideRequested, this, [this] { setSpriteEnabled(false); });
    connect(m_sprite, &DesktopSprite::quitRequested, this, &AppController::quitApp);

    m_tray = new QSystemTrayIcon(UiStyle::appIcon(), this);
    m_tray->setToolTip(QStringLiteral("SnapTrans · 截图 / OCR / 翻译"));

    auto* menu = new QMenu;
    m_snipAction = menu->addAction(UiStyle::lineIcon(QStringLiteral("camera")), QString(),
                                   this, &AppController::snipRequested);
    m_textAction = menu->addAction(UiStyle::lineIcon(QStringLiteral("text")), QString(),
                                   this, &AppController::textTranslateRequested);
    m_ocrAction = menu->addAction(UiStyle::lineIcon(QStringLiteral("scan")), QString(),
                                  this, &AppController::ocrClipboardRequested);
    m_pinAction = menu->addAction(UiStyle::lineIcon(QStringLiteral("pin")), QString(),
                                  this, &AppController::pinClipboardRequested);
    updateTrayHotkeyLabels(failed);
    m_spriteAction = menu->addAction(QStringLiteral("显示桌面精灵"));
    m_spriteAction->setCheckable(true);
    m_spriteAction->setChecked(m_settings.desktopSprite);
    connect(m_spriteAction, &QAction::toggled, this, &AppController::setSpriteEnabled);
    menu->addAction(QStringLiteral("打开精灵小窗"), this, [this] {
        if (!m_settings.desktopSprite)
            setSpriteEnabled(true);
        if (m_sprite)
            m_sprite->openPanel();
    });
    menu->addSeparator();
    menu->addAction(UiStyle::lineIcon(QStringLiteral("settings")),
                    QStringLiteral("设置…"), this, &AppController::openSettings);
    menu->addAction(UiStyle::lineIcon(QStringLiteral("folder")),
                    QStringLiteral("打开保存目录"), this, &AppController::openSaveDir);
    menu->addAction(QStringLiteral("编辑配置 config.ini"), this, &AppController::editConfig);
    menu->addAction(UiStyle::lineIcon(QStringLiteral("refresh")),
                    QStringLiteral("重载配置"), this, &AppController::reloadSettings);
    menu->addSeparator();
    menu->addAction(QStringLiteral("取消所有贴图穿透"), this, &AppController::disablePenetration);
    menu->addAction(QStringLiteral("关闭所有贴图"), this, &AppController::closeAllPins);
    menu->addSeparator();
    menu->addAction(UiStyle::lineIcon(QStringLiteral("power")),
                    QStringLiteral("退出"), this, &AppController::quitApp);
    m_tray->setContextMenu(menu);

    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason r) {
                if (r == QSystemTrayIcon::Trigger)
                    snipRequested();
            });

    m_tray->show();

    if (m_settings.desktopSprite)
        m_sprite->showSprite();

    if (!failed.isEmpty() || !autoStartError.isEmpty()) {
        QStringList problems;
        if (!failed.isEmpty())
            problems << QStringLiteral("热键 “%1” 注册失败，可能被其他程序占用"
                                       "（如 Snipaste），请到“设置 → 快捷键”修改。")
                            .arg(failed.join(QStringLiteral("”、“")));
        if (!autoStartError.isEmpty())
            problems << QStringLiteral("开机自启动：%1").arg(autoStartError);
        m_tray->showMessage(QStringLiteral("SnapTrans"), problems.join(QStringLiteral("\n")),
                            QSystemTrayIcon::Warning, 6000);
    } else {
        m_tray->showMessage(QStringLiteral("SnapTrans 已运行"),
                            QStringLiteral("%1 截图 · %2 文字翻译 · %3 OCR 提取\n"
                                           "截图后可用：复制 / 保存 / 贴图 / OCR / 翻译\n"
                                           "右下角精灵小窗：直接 OCR 与翻译")
                                .arg(m_settings.hotkeySnip, m_settings.hotkeyTextTrans,
                                     m_settings.hotkeyOcrClipboard),
                            QSystemTrayIcon::Information, 5000);
    }
}

void AppController::snipRequested()
{
    if (m_overlay)
        return; // 已有截图进行中
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen)
        return;
    m_overlay = new CaptureOverlay(screen, &m_settings);
    connect(m_overlay, &CaptureOverlay::finished, this, [this] {
        m_overlay = nullptr; // 对象在 finish() 中已 deleteLater
    });
    connect(m_overlay, &CaptureOverlay::ocrRequested, this,
            [this](const QImage& img, const QPoint& at) {
                if (m_sprite && m_settings.desktopSprite) {
                    m_sprite->recognizeImage(img, false);
                } else {
                    auto* panel = new OcrResultPanel(img, at);
                    panel->show();
                    panel->raise();
                }
            });
    connect(m_overlay, &CaptureOverlay::translateRequested, this,
            [this](const QImage& img, const QPoint& at) {
                if (m_sprite && m_settings.desktopSprite) {
                    m_sprite->recognizeImage(img, true);
                } else {
                    auto* panel = new TranslateResultPanel(img, &m_settings, at);
                    panel->show();
                    panel->raise();
                }
            });
}

void AppController::pinClipboardRequested()
{
    const QClipboard* cb = QGuiApplication::clipboard();
    const QMimeData* md = cb ? cb->mimeData() : nullptr;
    QImage img;
    if (md && md->hasImage()) {
        img = qvariant_cast<QImage>(md->imageData());
    }
    if (img.isNull() && md && md->hasUrls()) {
        static const QStringList kImageSuffixes = {
            QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
            QStringLiteral("bmp"), QStringLiteral("gif"), QStringLiteral("webp"),
            QStringLiteral("tif"), QStringLiteral("tiff")};
        for (const QUrl& u : md->urls()) {
            const QString lf = u.toLocalFile();
            const QFileInfo fi(lf);
            if (lf.isEmpty() || !fi.isFile()
                || !kImageSuffixes.contains(fi.suffix().toLower()))
                continue;
            if (img.load(lf) && !img.isNull())
                break;
            img = QImage();
        }
    }
    if (img.isNull()) {
        if (m_tray)
            m_tray->showMessage(QStringLiteral("SnapTrans"),
                                QStringLiteral("剪贴板中没有图像。先复制一张图片再按 %1。")
                                    .arg(m_settings.hotkeyPinClipboard),
                                QSystemTrayIcon::Information, 3000);
        return;
    }
    PinWindow::pinImage(img, QCursor::pos());
}

// ---------------------------------------------------------------- 文字翻译 / OCR 提取

void AppController::showTextDialog()
{
    if (!m_textDlg) {
        m_textDlg = new TextTranslateDialog(&m_settings);
        m_textDlg->setAttribute(Qt::WA_DeleteOnClose);
    }
    if (m_textDlg->isMinimized())
        m_textDlg->showNormal();
    m_textDlg->show();
    m_textDlg->raise();
    m_textDlg->activateWindow();
}

void AppController::textTranslateRequested()
{
    // 窗口刚创建或之前已关闭：输入框为空时自动填入剪贴板文字
    const bool hidden = !m_textDlg || !m_textDlg->isVisible();
    showTextDialog();
    if (hidden)
        m_textDlg->prefillFromClipboard();
    m_textDlg->focusInput();
}

void AppController::showOcrDialog()
{
    if (!m_ocrDlg) {
        m_ocrDlg = new OcrToolWindow();
        m_ocrDlg->setAttribute(Qt::WA_DeleteOnClose);
    }
    if (m_ocrDlg->isMinimized())
        m_ocrDlg->showNormal();
    m_ocrDlg->refreshModelInfo();
    m_ocrDlg->show();
    m_ocrDlg->raise();
    m_ocrDlg->activateWindow();
}

void AppController::ocrClipboardRequested()
{
    if (m_sprite && m_settings.desktopSprite) {
        m_sprite->recognizeClipboard();
        return;
    }
    showOcrDialog();
    m_ocrDlg->recognizeClipboard();
}

void AppController::setSpriteEnabled(bool on)
{
    m_settings.desktopSprite = on;
    QString syncError;
    if (!m_settings.sync(&syncError) && m_tray)
        m_tray->showMessage(QStringLiteral("SnapTrans"),
                            QStringLiteral("保存设置失败：%1").arg(syncError),
                            QSystemTrayIcon::Warning, 5000);
    if (m_sprite) {
        m_sprite->refreshSettings();
        if (on)
            m_sprite->showSprite();
        else {
            m_sprite->collapsePanel();
            m_sprite->hide();
        }
    }
    if (m_spriteAction) {
        const QSignalBlocker blocker(m_spriteAction);
        m_spriteAction->setChecked(on);
    }
}

// ---------------------------------------------------------------- 设置 / 配置

void AppController::reloadSettings()
{
    m_settings.load();
    OcrEngine::setModelVariant(m_settings.ocrModel);
    if (m_ocrDlg)
        m_ocrDlg->refreshModelInfo();
    if (m_sprite) {
        m_sprite->refreshSettings();
        if (m_settings.desktopSprite)
            m_sprite->showSprite();
        else {
            m_sprite->collapsePanel();
            m_sprite->hide();
        }
    }
    if (m_spriteAction) {
        const QSignalBlocker blocker(m_spriteAction);
        m_spriteAction->setChecked(m_settings.desktopSprite);
    }
    applyLanguage();
    applyProxy();
    // 用户主动重载/保存：允许提权完成自启变更，结果汇总提示，不再静默报成功。
    const QString autoStartError = SystemOptions::applyAutoStart(
        m_settings.autoStart, QCoreApplication::applicationFilePath(),
        /*allowElevation=*/true);
    const QStringList failed = registerHotkeys();
    updateTrayHotkeyLabels(failed);
    if (m_tray) {
        QStringList problems;
        if (!failed.isEmpty())
            problems << QStringLiteral("热键 “%1” 注册失败（被占用或格式无效）。")
                            .arg(failed.join(QStringLiteral("”、“")));
        if (!autoStartError.isEmpty())
            problems << QStringLiteral("开机自启动：%1").arg(autoStartError);
        if (problems.isEmpty())
            m_tray->showMessage(QStringLiteral("SnapTrans"), QStringLiteral("配置已重载。"),
                                QSystemTrayIcon::Information, 2000);
        else
            m_tray->showMessage(QStringLiteral("SnapTrans"),
                                problems.join(QStringLiteral("\n")),
                                QSystemTrayIcon::Warning, 6000);
    }
}

void AppController::openSettings()
{
    if (m_settingsDlg) {
        m_settingsDlg->raise();
        m_settingsDlg->activateWindow();
        return;
    }
    m_settingsDlg = new SettingsDialog(&m_settings);
    m_settingsDlg->setAttribute(Qt::WA_DeleteOnClose);
    // 录制热键期间暂停全局热键，避免录制组合被自己触发；录制结束按当前配置恢复。
    connect(m_settingsDlg, &SettingsDialog::hotkeyRecordingChanged, this,
            [this](bool recording) {
                if (recording) {
                    m_hotkeys->unregisterAll();
                } else {
                    updateTrayHotkeyLabels(registerHotkeys());
                }
            });
    connect(m_settingsDlg, &SettingsDialog::finished, this, [this](int result) {
        if (result == QDialog::Accepted)
            reloadSettings();
        m_settingsDlg = nullptr;
    });
    m_settingsDlg->show();
}

// 应用 Qt 内置对话框（保存对话框等）语言；应用自身文案为中文
void AppController::applyLanguage()
{
    QString lang = m_settings.language;
    if (lang == QLatin1String("system"))
        lang = QLocale::system().name().startsWith(QLatin1String("zh"))
                   ? QStringLiteral("zh") : QStringLiteral("en");

    if (m_qtTranslator) {
        qApp->removeTranslator(m_qtTranslator);
        m_qtTranslator->deleteLater();
        m_qtTranslator = nullptr;
    }
    if (lang == QLatin1String("zh")) {
        m_qtTranslator = new QTranslator(this);
        const QString appDir = QCoreApplication::applicationDirPath();
        const QStringList dirs = {
            appDir + QStringLiteral("/translations"),                    // Windows / 便携
            appDir + QStringLiteral("/../Resources/translations"),       // macOS bundle
            appDir + QStringLiteral("/../share/snaptrans/translations"), // Linux 安装
        };
        for (const QString& dir : dirs) {
            if (m_qtTranslator->load(QStringLiteral("qt_zh_CN"), QDir::cleanPath(dir))) {
                qApp->installTranslator(m_qtTranslator);
                break;
            }
        }
    }
}

void AppController::applyProxy()
{
    // socks5/http 由 Translator 各自设置；这里处理“跟随系统代理”
    if (m_settings.proxyMode == QLatin1String("system"))
        QNetworkProxyFactory::setUseSystemConfiguration(true);
    else
        QNetworkProxyFactory::setUseSystemConfiguration(false);
}

void AppController::editConfig()
{
    m_settings.ensureDefaultFile();
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_settings.configPath()));
}

void AppController::openSaveDir()
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_settings.resolvedSaveDir()));
}

void AppController::disablePenetration()
{
    PinWindow::setAllClickThrough(false);
}

void AppController::closeAllPins()
{
    PinWindow::closeAll();
}

void AppController::quitApp()
{
    qApp->quit();
}
