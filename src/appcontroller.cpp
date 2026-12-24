#include "appcontroller.h"

#include "capturehistory.h"
#include "captureoverlay.h"
#include "cloudsync.h"
#include "colorpicker.h"
#include "desktopsprite.h"
#include "gifrecorder.h"
#include "glossary.h"
#include "longcapture.h"
#include "hotkeys.h"
#include "ocr.h"
#include "ocrtoolwindow.h"
#include "pinwindow.h"
#include "resultpanel.h"
#include "settingsdialog.h"
#include "systemoptions.h"
#include "texttranslatedialog.h"
#include "vocabstore.h"
#include "vocabui.h"
#include "uistyle.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDateTime>
#include <memory>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QMenu>
#include <QMetaMethod>
#include <QMetaObject>
#include <QRegularExpression>
#include <QMouseEvent>
#include <QMimeData>
#include <QNetworkProxyFactory>
#include <QScreen>
#include <QSignalBlocker>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QTranslator>
#include <QUrl>
#include <QWidget>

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
    // 启动即套用已保存的强调色主题（此前仅在设置变更/重载时应用，重启后回落到默认蓝青）
    if (QApplication* app = qobject_cast<QApplication*>(QCoreApplication::instance()))
        UiStyle::setAccent(*app, m_settings.accent);
    // 数据层：截图历史 / 生词本 / 术语表 / 云同步引擎（全局各一份）
    m_history = new CaptureHistory(this);
    m_history->setLimit(m_settings.historyLimit);
    m_vocab = new VocabStore(QString(), this);
    QString vocabError;
    const bool vocabOk = m_vocab->load(&vocabError);
    m_glossary = new Glossary(this);
    m_glossary->load();
    m_syncEngine = new SyncEngine(this);
    connect(m_syncEngine, &SyncEngine::autoSyncDue, this,
            [this] { runCloudSync(m_settings.cloudSync); });
    connect(m_vocab, &VocabStore::changed, this,
            &AppController::updateVocabTrayLabel);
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
    m_sprite->setVocabStore(m_vocab);
    connect(m_sprite, &DesktopSprite::screenshotRequested, this, &AppController::snipRequested);
    connect(m_sprite, &DesktopSprite::ocrClipboardRequested, this, &AppController::ocrClipboardRequested);
    connect(m_sprite, &DesktopSprite::textWindowRequested, this, &AppController::textTranslateRequested);
    connect(m_sprite, &DesktopSprite::settingsRequested, this, &AppController::openSettings);
    connect(m_sprite, &DesktopSprite::hideRequested, this, [this] { setSpriteEnabled(false); });
    // 精灵气泡「打开面板」：气泡侧预留信号 bubblePanelRequested(QImage,bool)
    // （thenTranslate 同 recognizeImageInBubble），有则接到原结果面板；
    // 信号尚不存在时 connect 返回 false、无副作用，面板仍是气泡不可用回退。
    if (m_sprite->metaObject()->indexOfSignal("bubblePanelRequested(QImage,bool)") >= 0)
        connect(m_sprite, SIGNAL(bubblePanelRequested(QImage,bool)),
                this, SLOT(openResultPanel(QImage,bool)));
    connect(m_sprite, &DesktopSprite::quitRequested, this, &AppController::quitApp);
    // 快捷动作轮盘：capture/ocr/translate/settings 接现有入口；
    // history 先发 historyRequested 占位信号由集成方接历史窗口，
    // 无人连接时回退打开精灵小窗（内含历史列表）。
    connect(m_sprite, &DesktopSprite::actionRequested, this,
            [this](const QString& action) {
                if (action == QLatin1String("capture"))
                    snipRequested();
                else if (action == QLatin1String("ocr"))
                    ocrClipboardRequested();
                else if (action == QLatin1String("translate"))
                    textTranslateRequested();
                else if (action == QLatin1String("settings"))
                    openSettings();
                else if (action == QLatin1String("history")) {
                    emit historyRequested();
                    openHistory();
                } else if (action == QLatin1String("ocr-shot")) {
                    // 小窗「截图识别」：框选松手直接 OCR 进气泡，不再点工具栏；
                    // 明确的识别意图优先于静默截图设置，延时设置仍生效。
                    beginCapture(false, QStringLiteral("ocr"));
                } else if (action == QLatin1String("translate-shot")) {
                    beginCapture(false, QStringLiteral("translate"));
                } else if (action == QLatin1String("dropper")) {
                    colorPickRequested(); // 取色有独立全屏取色层
                } else if (action == QLatin1String("ratio")
                           || action == QLatin1String("print")
                           || action == QLatin1String("longcapture")
                           || action == QLatin1String("gif")
                           || action == QLatin1String("qr")) {
                    // 外环其余五项：先框选，选区成立后自动执行
                    startSnipOverlay(action);
                }
            });

    m_tray = new QSystemTrayIcon(UiStyle::appIcon(), this);
    m_tray->setToolTip(QStringLiteral("SnapTrans · 截图 / OCR / 翻译"));

    auto* menu = new QMenu;
    UiStyle::styleMenu(menu, false); // B 托盘白卡菜单、选中浅蓝、图标墨色
    m_snipAction = menu->addAction(UiStyle::lineIcon(QStringLiteral("camera"), QColor(0x2A, 0x2F, 0x36)), QString(),
                                   this, &AppController::snipRequested);
    menu->addAction(UiStyle::lineIcon(QStringLiteral("save"), QColor(0x2A, 0x2F, 0x36)),
                    QStringLiteral("静默截图（全屏存文件）"),
                    this, &AppController::silentCaptureRequested);
    m_textAction = menu->addAction(UiStyle::lineIcon(QStringLiteral("text"), QColor(0x2A, 0x2F, 0x36)), QString(),
                                   this, &AppController::textTranslateRequested);
    m_ocrAction = menu->addAction(UiStyle::lineIcon(QStringLiteral("scan"), QColor(0x2A, 0x2F, 0x36)), QString(),
                                  this, &AppController::ocrClipboardRequested);
    m_pinAction = menu->addAction(UiStyle::lineIcon(QStringLiteral("pin"), QColor(0x2A, 0x2F, 0x36)), QString(),
                                  this, &AppController::pinClipboardRequested);
    updateTrayHotkeyLabels(failed);
    menu->addSeparator();
    menu->addAction(UiStyle::lineIcon(QStringLiteral("history"), QColor(0x2A, 0x2F, 0x36)),
                    QStringLiteral("截图历史"), this, &AppController::openHistory);
    m_vocabAction = menu->addAction(UiStyle::lineIcon(QStringLiteral("book"), QColor(0x2A, 0x2F, 0x36)),
                                    QString(), this, [this] { openVocab(false); });
    updateVocabTrayLabel();
    menu->addAction(UiStyle::lineIcon(QStringLiteral("dropper"), QColor(0x2A, 0x2F, 0x36)),
                    QStringLiteral("取色"), this, &AppController::colorPickRequested);
    m_syncAction = menu->addAction(UiStyle::lineIcon(QStringLiteral("sync"), QColor(0x2A, 0x2F, 0x36)),
                                   QStringLiteral("立即同步（WebDAV）"), this,
                                   &AppController::syncNowRequested);
    menu->addSeparator();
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
    menu->addAction(UiStyle::lineIcon(QStringLiteral("settings"), QColor(0x2A, 0x2F, 0x36)),
                    QStringLiteral("设置…"), this, &AppController::openSettings);
    menu->addAction(UiStyle::lineIcon(QStringLiteral("folder"), QColor(0x2A, 0x2F, 0x36)),
                    QStringLiteral("打开保存目录"), this, &AppController::openSaveDir);
    menu->addAction(QStringLiteral("编辑配置 config.ini"), this, &AppController::editConfig);
    menu->addAction(UiStyle::lineIcon(QStringLiteral("refresh"), QColor(0x2A, 0x2F, 0x36)),
                    QStringLiteral("重载配置"), this, &AppController::reloadSettings);
    menu->addSeparator();
    menu->addAction(QStringLiteral("隐藏全部贴图"), this, [] { PinWindow::hideAll(); });
    menu->addAction(QStringLiteral("显示全部贴图"), this, [] { PinWindow::showAll(); });
    menu->addAction(QStringLiteral("取消所有贴图穿透"), this, &AppController::disablePenetration);
    menu->addAction(QStringLiteral("关闭所有贴图"), this, &AppController::closeAllPins);
    menu->addSeparator();
    menu->addAction(UiStyle::lineIcon(QStringLiteral("power"), QColor(0x2A, 0x2F, 0x36)),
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
    refreshAutoSync();
    if (!vocabOk)
        m_tray->showMessage(QStringLiteral("SnapTrans 生词本"), vocabError,
                            QSystemTrayIcon::Warning, 8000);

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
    // 静默开关开启时截图入口直接全屏存文件；否则框选。延时设置对两者都生效。
    beginCapture(m_settings.silentCapture);
}

void AppController::silentCaptureRequested()
{
    beginCapture(true);
}

void AppController::beginCapture(bool silent, const QString& pendingAction)
{
    if (m_overlay || m_countdown)
        return; // 已有截图/倒计时进行中
    if (m_settings.captureDelaySec > 0)
        startCountdown(silent, pendingAction);
    else if (silent)
        silentCaptureNow();
    else
        startSnipOverlay(pendingAction);
}

// 延时截图倒计时浮层：屏幕中央 B 白胶囊显示剩余秒数，Esc 或点击浮层取消。
void AppController::startCountdown(bool silent, const QString& pendingAction)
{
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen)
        return;
    m_countdownSilent = silent;
    m_countdownPending = pendingAction;
    m_countdownLeft = m_settings.captureDelaySec;

    auto* w = new QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint
                                       | Qt::WindowStaysOnTopHint);
    w->setAttribute(Qt::WA_TranslucentBackground);
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->setFixedSize(300, 92);
    m_countdownLabel = new QLabel(w);
    m_countdownLabel->setGeometry(0, 0, 300, 92);
    m_countdownLabel->setAlignment(Qt::AlignCenter);
    m_countdownLabel->setStyleSheet(QStringLiteral(
        "QLabel { background:#FFFFFF; color:#2A2F36; border:1px solid #E6E9EF;"
        "  border-radius:46px; font-size:19px; font-weight:600; }"));
    const QRect avail = screen->availableGeometry();
    w->move(avail.center() - QPoint(w->width() / 2, w->height() / 2));
    w->installEventFilter(this);
    m_countdown = w;

    auto updateLabel = [this] {
        if (m_countdownLabel)
            m_countdownLabel->setText(
                QStringLiteral("%1 秒后%2\nEsc 取消")
                    .arg(m_countdownLeft)
                    .arg(m_countdownSilent ? QStringLiteral("静默截图")
                                           : m_countdownPending == QLatin1String("ocr") ? QStringLiteral("截图识别")
                                           : m_countdownPending == QLatin1String("translate") ? QStringLiteral("截图翻译")
                                           : QStringLiteral("截图")));
    };
    updateLabel();
    w->show();
    w->raise();
    w->activateWindow();
    w->setFocus(Qt::OtherFocusReason);

    if (!m_countdownTimer) {
        m_countdownTimer = new QTimer(this);
        m_countdownTimer->setInterval(1000);
        connect(m_countdownTimer, &QTimer::timeout, this, [this] {
            if (--m_countdownLeft <= 0) {
                finishCountdown();
            } else if (m_countdownLabel) {
                m_countdownLabel->setText(
                    QStringLiteral("%1 秒后%2\nEsc 取消")
                        .arg(m_countdownLeft)
                        .arg(m_countdownSilent ? QStringLiteral("静默截图")
                                           : m_countdownPending == QLatin1String("ocr") ? QStringLiteral("截图识别")
                                           : m_countdownPending == QLatin1String("translate") ? QStringLiteral("截图翻译")
                                               : QStringLiteral("截图")));
            }
        });
    }
    m_countdownTimer->start();
}

void AppController::cancelCountdown()
{
    m_countdownPending.clear();
    if (m_countdownTimer)
        m_countdownTimer->stop();
    if (m_countdown) {
        m_countdown->close(); // WA_DeleteOnClose
        m_countdown = nullptr;
        m_countdownLabel = nullptr;
    }
    if (m_tray)
        m_tray->showMessage(QStringLiteral("SnapTrans"),
                            QStringLiteral("已取消延时截图。"),
                            QSystemTrayIcon::Information, 2000);
}

void AppController::finishCountdown()
{
    const bool silent = m_countdownSilent;
    const QString pending = m_countdownPending;
    m_countdownPending.clear();
    if (m_countdownTimer)
        m_countdownTimer->stop();
    if (m_countdown) {
        m_countdown->hide(); // 先隐藏浮层，避免被截进画面
        m_countdown->close();
        m_countdown = nullptr;
        m_countdownLabel = nullptr;
    }
    // 等浮层真正从屏幕消失再触发（静默全屏尤其不能带浮层）
    QTimer::singleShot(80, this, [this, silent, pending] {
        if (silent)
            silentCaptureNow();
        else
            startSnipOverlay(pending);
    });
}

bool AppController::eventFilter(QObject* watched, QEvent* event)
{
    if (m_countdown && watched == m_countdown.data()) {
        if (event->type() == QEvent::KeyPress
            && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            cancelCountdown();
            return true;
        }
        if (event->type() == QEvent::MouseButtonPress) {
            cancelCountdown();
            return true;
        }
    }
    return QObject::eventFilter(watched, event);
}

QString AppController::saveCaptureImage(const QImage& image, const QString& dir,
                                        QString* error)
{
    if (error)
        error->clear();
    if (image.isNull()) {
        if (error)
            *error = QStringLiteral("图像为空");
        return QString();
    }
    if (!QDir().mkpath(dir)) {
        if (error)
            *error = QStringLiteral("无法创建目录：%1")
                         .arg(QDir::toNativeSeparators(dir));
        return QString();
    }
    const QString path = dir + QStringLiteral("/Snap_%1.png")
                                   .arg(QDateTime::currentDateTime().toString(
                                       QStringLiteral("yyyyMMdd_HHmmss_zzz")));
    if (!image.save(path, "PNG")) {
        if (error)
            *error = QStringLiteral("写入失败：%1")
                         .arg(QDir::toNativeSeparators(path));
        return QString();
    }
    return path;
}

void AppController::applyCaptureActions(const QImage& image)
{
    applyCaptureActionsImpl(image, image, QCursor::pos(), QString());
}

void AppController::onCaptureCompleted(const QImage& image, const QImage& ocrImage,
                                       const QString& source, const QPoint& at)
{
    if (image.isNull())
        return;
    if (m_history)
        m_history->add(image, source);
    applyCaptureActionsImpl(image, ocrImage, at, source);
}

bool AppController::trySpriteBubble(const QImage& image, bool thenTranslate)
{
    if (!m_sprite || !m_settings.desktopSprite || image.isNull())
        return false;
    // 截图期间精灵可能被临时隐藏（hideWindowsOnCapture），且 ocrRequested
    // 在 overlay finished（恢复精灵）之前发出：先把精灵显回来，气泡才有锚点。
    m_sprite->showSprite();
    // 约定接口（精灵侧实现，须 Q_INVOKABLE 或 slot）：
    //   bool recognizeImageInBubble(const QImage& image, bool thenTranslate)
    // 接单后在气泡里出识别中/OCR/译文并返回 true；气泡不可用返回 false
    // 且不得已启动识别（否则回退面板会重复 OCR）。动态探测而非直调：
    // 接口未落地时编译不受影响、运行时自动回退结果面板；兼容 void 返回
    // （存在即视为接单）与备选命名 showBubbleImage。
    const QMetaObject* mo = m_sprite->metaObject();
    for (const char* name : {"recognizeImageInBubble", "showBubbleImage"}) {
        const QByteArray sig = QByteArray(name) + "(QImage,bool)";
        const int idx = mo->indexOfMethod(sig.constData());
        if (idx < 0)
            continue;
        const QMetaMethod method = mo->method(idx);
        if (method.returnType() == QMetaType::Bool) {
            bool accepted = false;
            if (QMetaObject::invokeMethod(m_sprite, name, Qt::DirectConnection,
                                          Q_RETURN_ARG(bool, accepted),
                                          Q_ARG(QImage, image),
                                          Q_ARG(bool, thenTranslate)))
                return accepted;
            return false;
        }
        return QMetaObject::invokeMethod(m_sprite, name, Qt::DirectConnection,
                                         Q_ARG(QImage, image),
                                         Q_ARG(bool, thenTranslate));
    }
    return false; // 气泡接口尚不存在
}

void AppController::openResultPanelAt(const QImage& image, bool thenTranslate,
                                     const QPoint& at)
{
    // 原结果面板保留：气泡不可用回退 + 气泡内「打开面板」入口共用
    if (thenTranslate) {
        auto* panel = new TranslateResultPanel(image, &m_settings, at);
        panel->setVocabStore(m_vocab);
        panel->show();
        panel->raise();
    } else {
        auto* panel = new OcrResultPanel(image, at);
        panel->setVocabStore(m_vocab, &m_settings);
        panel->show();
        panel->raise();
    }
}

void AppController::openResultPanel(const QImage& image, bool thenTranslate)
{
    openResultPanelAt(image, thenTranslate, QCursor::pos());
}

void AppController::handleOcrImage(const QImage& image, const QPoint& at)
{
    // 工具栏 OCR（及贴图/历史/动作链同入口）：优先精灵气泡，不可用回退面板
    if (!trySpriteBubble(image, false))
        openResultPanelAt(image, false, at);
}

void AppController::handleTranslateImage(const QImage& image, const QPoint& at)
{
    if (!trySpriteBubble(image, true))
        openResultPanelAt(image, true, at);
}

PinWindow* AppController::pinAndWire(const QImage& image, const QPoint& at)
{
    PinWindow* pin = PinWindow::pinImage(image, at);
    if (pin) {
        connect(pin, &PinWindow::ocrRequested, this,
                [this](const QImage& img) { handleOcrImage(img, QCursor::pos()); });
        connect(pin, &PinWindow::translateRequested, this,
                [this](const QImage& img) { handleTranslateImage(img, QCursor::pos()); });
    }
    return pin;
}

void AppController::applyCaptureActionsImpl(const QImage& image, const QImage& ocrImage,
                                            const QPoint& at, const QString& source)
{
    if (image.isNull())
        return;
    // source 是用户已手动执行的动作，动作链跳过同项，避免重复贴图/OCR/存文件
    if (m_settings.captureActionCopy && source != QLatin1String("copy")) {
        if (QClipboard* cb = QGuiApplication::clipboard())
            cb->setImage(image);
    }
    if (m_settings.captureActionSave && source != QLatin1String("save")
        && source != QLatin1String("silent")) {
        QString error;
        const QString path = saveCaptureImage(image, m_settings.resolvedSaveDir(), &error);
        if (m_tray)
            m_tray->showMessage(
                QStringLiteral("SnapTrans"),
                path.isEmpty() ? QStringLiteral("截图存文件失败：%1").arg(error)
                               : QStringLiteral("截图已保存：%1")
                                     .arg(QDir::toNativeSeparators(path)),
                path.isEmpty() ? QSystemTrayIcon::Warning
                               : QSystemTrayIcon::Information,
                3500);
    }
    if (m_settings.captureActionPin && source != QLatin1String("pin"))
        pinAndWire(image, at);
    if (m_settings.captureActionOcr && source != QLatin1String("ocr")
        && source != QLatin1String("translate"))
        handleOcrImage(ocrImage.isNull() ? image : ocrImage, at);
}

// 静默截图：截取鼠标所在屏幕全屏存文件（隐藏精灵避免入镜），托盘提示保存位置，
// 随后执行动作链的复制/OCR/贴图（存文件已做，跳过避免重复）。
void AppController::silentCaptureNow()
{
    if (m_overlay)
        return;
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen)
        return;
    const QPoint at = QCursor::pos();
    const bool spriteWasVisible = m_sprite && m_sprite->isVisible();
    if (spriteWasVisible)
        m_sprite->hide();
    // 等精灵从屏幕消失再抓屏，抓完恢复显示
    const QPointer<QScreen> screenPtr = screen;
    QTimer::singleShot(80, this, [this, screenPtr, at, spriteWasVisible] {
        const QImage image = screenPtr ? screenPtr->grabWindow(0).toImage() : QImage();
        if (spriteWasVisible && m_sprite && m_settings.desktopSprite)
            m_sprite->showSprite();
        if (image.isNull()) {
            if (m_tray)
                m_tray->showMessage(QStringLiteral("SnapTrans"),
                                    QStringLiteral("静默截图失败：无法抓取屏幕画面"
                                                   "（请检查系统屏幕录制权限）。"),
                                    QSystemTrayIcon::Warning, 5000);
            return;
        }
        QString error;
        const QString path = saveCaptureImage(
            image, m_settings.resolvedSilentCaptureDir(), &error);
        if (m_tray)
            m_tray->showMessage(
                QStringLiteral("SnapTrans"),
                path.isEmpty() ? QStringLiteral("静默截图存文件失败：%1").arg(error)
                               : QStringLiteral("静默截图已保存：%1")
                                     .arg(QDir::toNativeSeparators(path)),
                path.isEmpty() ? QSystemTrayIcon::Warning
                               : QSystemTrayIcon::Information,
                3500);
        if (!path.isEmpty()) {
            if (m_history)
                m_history->add(image, QStringLiteral("silent"));
            applyCaptureActionsImpl(image, image, at, QStringLiteral("silent"));
        }
    });
}

void AppController::startSnipOverlay(const QString& pendingAction)
{
    if (m_overlay)
        return; // 已有截图进行中
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen)
        return;
    // 按设置临时隐藏桌面精灵与全部贴图，避免截进画面；结束后恢复
    const bool hideOwn = m_settings.hideWindowsOnCapture;
    if (hideOwn) {
        if (m_sprite && m_settings.desktopSprite && m_sprite->isVisible())
            m_sprite->hide();
        PinWindow::setAllVisible(false);
    }
    m_overlay = new CaptureOverlay(screen, &m_settings);
    if (!pendingAction.isEmpty())
        m_overlay->setPendingAction(pendingAction);
    connect(m_overlay, &CaptureOverlay::finished, this, [this, hideOwn] {
        m_overlay = nullptr; // 对象在 finish() 中已 deleteLater
        if (hideOwn) {
            if (m_sprite && m_settings.desktopSprite)
                m_sprite->showSprite();
            PinWindow::setAllVisible(true);
        }
    });
    connect(m_overlay, &CaptureOverlay::ocrRequested, this,
            &AppController::handleOcrImage);
    connect(m_overlay, &CaptureOverlay::translateRequested, this,
            &AppController::handleTranslateImage);
    connect(m_overlay, &CaptureOverlay::pinRequested, this,
            [this](const QImage& img, const QPoint& at) { pinAndWire(img, at); });
    connect(m_overlay, &CaptureOverlay::captureCompleted, this,
            &AppController::onCaptureCompleted);
    connect(m_overlay, &CaptureOverlay::longCaptureRequested, this,
            &AppController::startLongCapture);
    connect(m_overlay, &CaptureOverlay::recordRequested, this,
            &AppController::startGifRecord);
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
        // 无图像时尝试文本/颜色值贴图（Snipaste 行为）：#RRGGBB 贴纯色块，
        // 其他文本渲染成白底卡片贴出
        const QString text = md ? md->text().trimmed() : QString();
        if (!text.isEmpty()) {
            static const QRegularExpression hexColor(
                QStringLiteral("^#?([0-9A-Fa-f]{6})$"));
            const auto m = hexColor.match(text);
            if (m.hasMatch()) {
                const QColor c(QStringLiteral("#") + m.captured(1));
                QImage block(112, 72, QImage::Format_ARGB32);
                block.fill(c);
                pinAndWire(block, QCursor::pos());
                return;
            }
            if (PinWindow::textImage(text, &img))
                pinAndWire(img, QCursor::pos());
            return;
        }
        if (m_tray)
            m_tray->showMessage(QStringLiteral("SnapTrans"),
                                QStringLiteral("剪贴板中没有图像。先复制一张图片再按 %1。")
                                    .arg(m_settings.hotkeyPinClipboard),
                                QSystemTrayIcon::Information, 3000);
        return;
    }
    pinAndWire(img, QCursor::pos());
}

// ---------------------------------------------------------------- 文字翻译 / OCR 提取

void AppController::showTextDialog()
{
    if (!m_textDlg) {
        m_textDlg = new TextTranslateDialog(&m_settings);
        m_textDlg->setAttribute(Qt::WA_DeleteOnClose);
        m_textDlg->setVocabStore(m_vocab);
    }
    m_textDlg->reloadGlossary();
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
        m_ocrDlg->setVocabStore(m_vocab, &m_settings);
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
    applyReload(false);
}

void AppController::applyReload(bool silent)
{
    const QString prevAutoStart = m_settings.autoStart;
    m_settings.load();
    if (m_history)
        m_history->setLimit(m_settings.historyLimit);
    refreshAutoSync();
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
    // 强调色主题：配置变化时重建全局 QSS 与调色板（全部窗口即时生效）
    if (QApplication* app = qobject_cast<QApplication*>(QCoreApplication::instance()))
        UiStyle::setAccent(*app, m_settings.accent);
    applyLanguage();
    applyProxy();
    // 用户主动重载/保存：允许提权完成自启变更，结果汇总提示，不再静默报成功。
    // 自动保存高频触发时自启值未变则跳过，避免反复提权检查。
    const QString autoStartError =
        (silent && m_settings.autoStart == prevAutoStart)
            ? QString()
            : SystemOptions::applyAutoStart(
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
        if (problems.isEmpty()) {
            if (!silent)
                m_tray->showMessage(QStringLiteral("SnapTrans"), QStringLiteral("配置已重载。"),
                                    QSystemTrayIcon::Information, 2000);
        } else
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
    // 自动保存：每次落盘静默重载立即生效；关窗再全量重载兜底。
    connect(m_settingsDlg, &SettingsDialog::settingsChanged, this,
            [this] { applyReload(true); });
    connect(m_settingsDlg, &SettingsDialog::cloudSyncRequested, this,
            &AppController::runCloudSync);
    connect(m_settingsDlg, &SettingsDialog::finished, this, [this](int result) {
        if (result == QDialog::Accepted)
            applyReload(true);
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


// ---------------------------------------------------------------- 历史 / 生词 / 取色

void AppController::openHistory()
{
    if (!m_historyWin) {
        auto* win = new QWidget(nullptr);
        win->setAttribute(Qt::WA_DeleteOnClose);
        win->setProperty("appWindow", true);
        win->setWindowTitle(QStringLiteral("SnapTrans · 截图历史"));
        win->resize(840, 620);
        win->setMinimumSize(680, 500);
        auto* shell = new UiStyle::WindowShell(
            win, QStringLiteral("截图历史"), QStringLiteral("点选卡片 · 双击复制 · Delete 删除"));
        auto* panel = new HistoryPanel(m_history, shell);
        shell->body()->addWidget(panel);
        connect(panel, &HistoryPanel::ocrRequested, this,
                [this](const QImage& img) { handleOcrImage(img, QCursor::pos()); });
        connect(panel, &HistoryPanel::translateRequested, this,
                [this](const QImage& img) { handleTranslateImage(img, QCursor::pos()); });
        m_historyWin = win;
    }
    m_historyWin->show();
    m_historyWin->raise();
    m_historyWin->activateWindow();
}

void AppController::openVocab(bool startReview)
{
    if (!m_vocabWin) {
        auto* win = new QWidget(nullptr);
        win->setAttribute(Qt::WA_DeleteOnClose);
        win->setProperty("appWindow", true);
        win->setWindowTitle(QStringLiteral("SnapTrans · 生词本"));
        win->resize(860, 680);
        win->setMinimumSize(700, 560);
        auto* shell = new UiStyle::WindowShell(
            win, QStringLiteral("生词本"), QStringLiteral("划词收藏 · 间隔复习 · 导出 CSV / Anki"));
        m_vocabPanel = new VocabPanel(m_vocab, &m_settings, shell);
        shell->body()->addWidget(m_vocabPanel);
        connect(m_vocabPanel, &VocabPanel::wordActivated, this,
                [this](const QString& word) {
                    showDictionaryPopup(word, QString(), &m_settings, m_vocab,
                                        QCursor::pos());
                });
        connect(win, &QObject::destroyed, this, [this] { m_vocabPanel = nullptr; });
        m_vocabWin = win;
    }
    m_vocabWin->show();
    m_vocabWin->raise();
    m_vocabWin->activateWindow();
    if (startReview && m_vocabPanel)
        m_vocabPanel->startReview();
}

void AppController::updateVocabTrayLabel()
{
    if (!m_vocabAction)
        return;
    const int due = m_vocab ? m_vocab->dueCount() : 0;
    m_vocabAction->setText(due > 0
                               ? QStringLiteral("生词本（待复习 %1）").arg(due)
                               : QStringLiteral("生词本"));
}

void AppController::colorPickRequested()
{
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen)
        return;
    const bool spriteWasVisible = m_sprite && m_sprite->isVisible();
    if (spriteWasVisible)
        m_sprite->hide();
    const QPointer<QScreen> screenPtr = screen;
    QTimer::singleShot(80, this, [this, screenPtr, spriteWasVisible] {
        const QImage shot = screenPtr ? screenPtr->grabWindow(0).toImage() : QImage();
        if (spriteWasVisible && m_sprite && m_settings.desktopSprite)
            m_sprite->showSprite();
        if (shot.isNull()) {
            if (m_tray)
                m_tray->showMessage(QStringLiteral("SnapTrans 取色"),
                                    QStringLiteral("无法抓取屏幕画面"
                                                   "（请检查系统屏幕录制权限）。"),
                                    QSystemTrayIcon::Warning, 5000);
            return;
        }
        auto* picker = new ColorPickerOverlay(shot, screenPtr);
        connect(picker, &ColorPickerOverlay::picked, this, [this](const QColor& c) {
            if (m_tray)
                m_tray->showMessage(
                    QStringLiteral("SnapTrans 取色"),
                    QStringLiteral("已复制 %1 到剪贴板").arg(c.name().toUpper()),
                    QSystemTrayIcon::Information, 2500);
        });
    });
}

// ---------------------------------------------------------------- 长截图

void AppController::startLongCapture(const QRect& selectionGlobal, QScreen* screen)
{
    if (m_longSession)
        return;
    auto* session = new LongCaptureSession(selectionGlobal, screen);
    m_longSession = session;
    const QPoint at = selectionGlobal.topLeft();
    connect(session, &LongCaptureSession::finished, this,
            [this, at](const QImage& image) { showLongCaptureResult(image, at); });
    connect(session, &LongCaptureSession::cancelled, this, [this] {
        if (m_tray)
            m_tray->showMessage(QStringLiteral("SnapTrans 长截图"),
                                QStringLiteral("已取消长截图。"),
                                QSystemTrayIcon::Information, 2000);
    });
}

void AppController::startGifRecord(const QRect& selectionGlobal, QScreen* screen)
{
    auto* rec = new GifRecorderUi(selectionGlobal, screen);
    connect(rec, &GifRecorderUi::finished, this, [this] {
        if (m_tray)
            m_tray->showMessage(QStringLiteral("SnapTrans GIF 录制"),
                                QStringLiteral("GIF 录制会话已结束。"),
                                QSystemTrayIcon::Information, 2000);
    });
    rec->startFraming();
}

void AppController::showLongCaptureResult(const QImage& image, const QPoint& at)
{
    if (image.isNull())
        return;
    auto* dlg = new QDialog(nullptr);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setProperty("appWindow", true);
    dlg->setWindowTitle(QStringLiteral("SnapTrans · 长截图完成"));
    dlg->resize(560, 640);
    auto* lay = new QVBoxLayout(dlg);
    lay->setContentsMargins(14, 12, 14, 12);
    lay->setSpacing(8);
    lay->addWidget(UiStyle::title(QStringLiteral("长截图完成"), dlg));
    lay->addWidget(UiStyle::subtitle(
        QStringLiteral("长图 %1 × %2 像素。选择去向，或直接关闭（仍会入历史并执行动作链）。")
            .arg(image.width()).arg(image.height()),
        dlg));
    auto* scroll = new QScrollArea(dlg);
    scroll->setWidgetResizable(true);
    auto* preview = new QLabel(scroll);
    preview->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    const int previewW = qMin(520, image.width());
    preview->setPixmap(QPixmap::fromImage(image).scaledToWidth(
        previewW, Qt::SmoothTransformation));
    scroll->setWidget(preview);
    lay->addWidget(scroll, 1);

    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    auto* copyBtn = UiStyle::primaryButton(QStringLiteral("复制"), dlg);
    auto* saveBtn = UiStyle::ghostButton(QStringLiteral("保存…"), dlg);
    auto* pinBtn = UiStyle::ghostButton(QStringLiteral("贴图"), dlg);
    auto* ocrBtn = UiStyle::ghostButton(QStringLiteral("OCR"), dlg);
    auto* transBtn = UiStyle::ghostButton(QStringLiteral("翻译"), dlg);
    auto* closeBtn = UiStyle::ghostButton(QStringLiteral("关闭"), dlg);
    for (QPushButton* b : {copyBtn, saveBtn, pinBtn, ocrBtn, transBtn})
        row->addWidget(b);
    row->addStretch(1);
    row->addWidget(closeBtn);
    lay->addLayout(row);

    // chosen 记录用户手动执行的动作，关窗后入历史+动作链并跳过同项
    auto chosen = std::make_shared<QString>(QStringLiteral("long"));
    connect(copyBtn, &QPushButton::clicked, dlg, [this, dlg, image, chosen] {
        if (QClipboard* cb = QGuiApplication::clipboard())
            cb->setImage(image);
        *chosen = QStringLiteral("copy");
        dlg->accept();
    });
    connect(saveBtn, &QPushButton::clicked, dlg, [this, dlg, image, chosen] {
        const QString defName = QStringLiteral("LongSnap_%1.png")
                                    .arg(QDateTime::currentDateTime().toString(
                                        QStringLiteral("yyyyMMdd_HHmmss")));
        const QString path = QFileDialog::getSaveFileName(
            dlg, QStringLiteral("保存长截图"),
            m_settings.resolvedSaveDir() + QLatin1Char('/') + defName,
            QStringLiteral("PNG (*.png);;JPEG (*.jpg *.jpeg)"));
        if (path.isEmpty())
            return;
        if (!image.save(path)) {
            if (m_tray)
                m_tray->showMessage(QStringLiteral("SnapTrans 长截图"),
                                    QStringLiteral("保存失败：%1")
                                        .arg(QDir::toNativeSeparators(path)),
                                    QSystemTrayIcon::Warning, 5000);
            return;
        }
        *chosen = QStringLiteral("save");
        dlg->accept();
    });
    connect(pinBtn, &QPushButton::clicked, dlg, [this, dlg, image, at, chosen] {
        pinAndWire(image, at);
        *chosen = QStringLiteral("pin");
        dlg->accept();
    });
    connect(ocrBtn, &QPushButton::clicked, dlg, [this, dlg, image, at, chosen] {
        handleOcrImage(image, at);
        *chosen = QStringLiteral("ocr");
        dlg->accept();
    });
    connect(transBtn, &QPushButton::clicked, dlg, [this, dlg, image, at, chosen] {
        handleTranslateImage(image, at);
        *chosen = QStringLiteral("translate");
        dlg->accept();
    });
    connect(closeBtn, &QPushButton::clicked, dlg, &QDialog::accept);
    connect(dlg, &QDialog::finished, this, [this, image, at, chosen](int) {
        onCaptureCompleted(image, image, *chosen, at);
    });
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
}

// ---------------------------------------------------------------- 云同步

QString AppController::dataDir() const
{
    return QFileInfo(VocabStore::defaultFilePath()).absolutePath();
}

void AppController::refreshAutoSync()
{
    if (!m_syncEngine)
        return;
    if (m_settings.cloudSync.enabled && m_settings.cloudSync.autoSync)
        m_syncEngine->startAutoSync(m_settings.cloudSync.autoSyncIntervalMin);
    else
        m_syncEngine->stopAutoSync();
    if (m_syncAction)
        m_syncAction->setEnabled(m_settings.cloudSync.enabled);
}

void AppController::syncNowRequested()
{
    if (!m_settings.cloudSync.enabled) {
        if (m_tray)
            m_tray->showMessage(
                QStringLiteral("SnapTrans 云同步"),
                QStringLiteral("云同步未启用，请先在「设置 → 云同步」填写 WebDAV 并启用。"),
                QSystemTrayIcon::Information, 4000);
        openSettings();
        if (m_settingsDlg)
            m_settingsDlg->showCloudSyncPage();
        return;
    }
    runCloudSync(m_settings.cloudSync);
}

void AppController::runCloudSync(const CloudSyncSettings& settings)
{
    if (!m_syncEngine)
        return;
    if (m_syncEngine->isRunning()) {
        if (m_settingsDlg)
            m_settingsDlg->setCloudSyncStatus(m_settings.cloudSync.lastSyncAt,
                                              QStringLiteral("同步正在进行中…"), true);
        return;
    }
    if (m_settingsDlg)
        m_settingsDlg->setCloudSyncStatus(QDateTime(), QString(), true);
    if (m_syncAction)
        m_syncAction->setEnabled(false);

    const bool configSynced = settings.syncConfig;
    // finished 只连一次：用单次连接，跑完自动断开
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(m_syncEngine, &SyncEngine::finished, this,
                    [this, conn, configSynced](const SyncReport& report) {
                        disconnect(*conn);
                        if (m_syncAction)
                            m_syncAction->setEnabled(m_settings.cloudSync.enabled);
                        m_settings.cloudSync.lastSyncAt = report.finishedAt.isValid()
                                                             ? report.finishedAt
                                                             : QDateTime::currentDateTime();
                        m_settings.cloudSync.lastSyncStatus = report.summary();
                        QString err;
                        if (!m_settings.sync(&err) && m_tray)
                            m_tray->showMessage(
                                QStringLiteral("SnapTrans 云同步"),
                                QStringLiteral("同步结果回写配置失败：%1").arg(err),
                                QSystemTrayIcon::Warning, 5000);
                        reloadSyncedData(configSynced);
                        if (m_settingsDlg)
                            m_settingsDlg->setCloudSyncStatus(
                                m_settings.cloudSync.lastSyncAt,
                                m_settings.cloudSync.lastSyncStatus, false);
                        if (m_tray)
                            m_tray->showMessage(
                                QStringLiteral("SnapTrans 云同步"),
                                report.ok() ? report.summary()
                                            : QStringLiteral("同步未完全成功：%1")
                                                  .arg(report.error),
                                report.ok() ? QSystemTrayIcon::Information
                                            : QSystemTrayIcon::Warning,
                                6000);
                    });
    m_syncEngine->sync(settings, dataDir(), m_settings.configPath(),
                       SyncEngine::proxyFromSettings(m_settings.proxyMode,
                                                     m_settings.proxyHost,
                                                     m_settings.proxyPort));
}

void AppController::reloadSyncedData(bool configSynced)
{
    // 同步后各数据层重读磁盘，否则内存旧数据下次 save 会覆盖同步结果
    QString err;
    if (m_vocab && !m_vocab->load(&err) && m_tray)
        m_tray->showMessage(QStringLiteral("SnapTrans 生词本"), err,
                            QSystemTrayIcon::Warning, 8000);
    if (m_glossary)
        m_glossary->load();
    if (m_textDlg)
        m_textDlg->reloadGlossary();
    if (m_history)
        m_history->reload();
    updateVocabTrayLabel();
    if (configSynced)
        applyReload(true); // 配置被远程覆盖：热键/代理/精灵/自动同步一并刷新
}

void AppController::quitApp()
{
    qApp->quit();
}
