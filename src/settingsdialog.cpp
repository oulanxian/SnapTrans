#include "settingsdialog.h"

#include "appsettings.h"
#include "localserver.h"
#include "systemoptions.h"
#include "translator.h"
#include "uistyle.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>
#include <QStyle>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

namespace {

// 与 hotkeys.cpp 的解析规则保持一致
QString keyToString(int key)
{
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
        return QStringLiteral("F") + QString::number(key - Qt::Key_F1 + 1);
    if (key == Qt::Key_Print)
        return QStringLiteral("PrtSc");
    if (key == Qt::Key_Space)
        return QStringLiteral("Space");
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return QString(QChar::fromLatin1(char('A' + (key - Qt::Key_A))));
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
        return QString(QChar::fromLatin1(char('0' + (key - Qt::Key_0))));
    return QString();
}

bool isModifierKey(int key)
{
    return key == Qt::Key_Control || key == Qt::Key_Shift
        || key == Qt::Key_Alt || key == Qt::Key_Meta;
}

// 点击进入录制状态，按下组合键即捕获显示
class KeyCaptureButton : public QPushButton
{
public:
    explicit KeyCaptureButton(const QString& initial, QWidget* parent = nullptr)
        : QPushButton(parent)
        , m_value(initial)
    {
        setProperty("capture", true);
        setCursor(Qt::PointingHandCursor);
        setMinimumWidth(200);
        setToolTip(QStringLiteral("点击后按下新的组合键；Backspace 清除（禁用），Esc 取消"));
        refreshText();
        connect(this, &QPushButton::clicked, this, [this] { setListening(true); });
    }

    QString value() const { return m_value; }
    void setValue(const QString& v)
    {
        m_value = v;
        refreshText();
    }
    // 录制开始/结束回调（总控暂停全局热键）
    std::function<void(bool)> onListeningChanged;
    // 校验候选热键，返回空串通过，否则返回拒绝原因（如与其它项重复）
    std::function<QString(const QString&)> validator;

protected:
    void keyPressEvent(QKeyEvent* e) override
    {
        if (!m_listening) {
            QPushButton::keyPressEvent(e);
            return;
        }
        if (e->key() == Qt::Key_Escape) {
            setListening(false);
            return;
        }
        if (e->key() == Qt::Key_Backspace || e->key() == Qt::Key_Delete) {
            m_value.clear();
            refreshText();
            setListening(false);
            return;
        }
        if (isModifierKey(e->key()))
            return;
        const QString k = keyToString(e->key());
        if (k.isEmpty())
            return;
        const bool isFunctionKey = e->key() >= Qt::Key_F1 && e->key() <= Qt::Key_F24;
        const bool hasStrongModifier = e->modifiers()
            & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
        if (!isFunctionKey && !hasStrongModifier) {
            // 无修饰单键（或仅 Shift）注册为全局热键会劫持全系统打字，拒绝并继续录制
            setText(QStringLiteral("需 Ctrl / Alt / Win 组合（F 键可单独使用），请重按…"));
            return;
        }
        QStringList parts;
        if (e->modifiers() & Qt::ControlModifier) parts << QStringLiteral("Ctrl");
        if (e->modifiers() & Qt::ShiftModifier)   parts << QStringLiteral("Shift");
        if (e->modifiers() & Qt::AltModifier)     parts << QStringLiteral("Alt");
        if (e->modifiers() & Qt::MetaModifier)    parts << QStringLiteral("Win");
        parts << k;
        const QString candidate = parts.join(QLatin1Char('+'));
        if (validator) {
            const QString error = validator(candidate);
            if (!error.isEmpty()) {
                setText(error + QStringLiteral("，请重按…"));
                return;
            }
        }
        m_value = candidate;
        refreshText();
        setListening(false);
    }

    void focusOutEvent(QFocusEvent* e) override
    {
        if (m_listening)
            setListening(false);
        QPushButton::focusOutEvent(e);
    }

private:
    void repolish()
    {
        if (QStyle* s = style()) {
            s->unpolish(this);
            s->polish(this);
        }
        update();
    }

    void setListening(bool on)
    {
        if (m_listening == on)
            return;
        m_listening = on;
        setProperty("listening", on);
        if (onListeningChanged)
            onListeningChanged(on);
        if (on) {
            setText(QStringLiteral("请按下快捷键…"));
            setFocus(Qt::OtherFocusReason);
            grabKeyboard();
        } else {
            releaseKeyboard();
            refreshText();
        }
        repolish();
    }

    void refreshText()
    {
        setText(m_value.isEmpty() ? QStringLiteral("未设置（点击录制）") : m_value);
    }

    bool m_listening = false;
    QString m_value;
};

void fillLangCombo(QComboBox* combo)
{
    for (const auto& [name, code] : Translator::languages())
        combo->addItem(name, code);
}

QFormLayout* makeForm()
{
    auto* form = new QFormLayout;
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(8);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::DontWrapRows);
    return form;
}

// 在页面里追加一张白色圆角卡片（带小标题），返回卡片内容布局
QVBoxLayout* addSection(QVBoxLayout* pageLay, QWidget* page, const QString& title)
{
    auto* card = UiStyle::card(page);
    auto* body = new QVBoxLayout(card);
    body->setContentsMargins(14, 12, 14, 14);
    body->setSpacing(10);
    body->addWidget(UiStyle::section(title, card));
    pageLay->addWidget(card);
    return body;
}

} // namespace

SettingsDialog::SettingsDialog(AppSettings* settings, QWidget* parent)
    : QDialog(parent)
    , m_settings(settings)
    , m_initial(*settings)
{
    setProperty("appWindow", true);
    setWindowTitle(QStringLiteral("SnapTrans 设置"));
    // 小屏/高 DPI 钳制：不超过屏幕可用区域，页面可滚动
    QRect avail(0, 0, 720, 690);
    if (QScreen* screen = QGuiApplication::primaryScreen())
        avail = screen->availableGeometry();
    setMinimumSize(qMin(660, avail.width()), qMin(620, avail.height()));
    resize(qMin(720, avail.width()), qMin(690, avail.height()));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 16);
    root->setSpacing(12);

    // ---------------- 标题区 ----------------
    auto* head = new QVBoxLayout;
    head->setSpacing(2);
    head->addWidget(UiStyle::title(QStringLiteral("设置"), this));
    head->addWidget(UiStyle::subtitle(
        QStringLiteral("修改后点击「保存」生效；快捷键、OCR 模型、翻译引擎与网络设置会在保存后立即重载"), this));
    root->addLayout(head);

    m_tabs = new QTabWidget(this);
    m_tabs->setUsesScrollButtons(false);
    root->addWidget(m_tabs, 1);

    buildGeneralTab();
    buildHotkeyTab();
    buildOcrTab();
    buildTranslateTab();
    buildNetworkTab();
    buildSaveTab();

    auto* box = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel,
                                     Qt::Horizontal, this);
    QPushButton* saveBtn = box->button(QDialogButtonBox::Save);
    saveBtn->setText(QStringLiteral("保存"));
    saveBtn->setProperty("variant", "primary");
    saveBtn->setCursor(Qt::PointingHandCursor);
    saveBtn->setDefault(true);
    QPushButton* cancelBtn = box->button(QDialogButtonBox::Cancel);
    cancelBtn->setText(QStringLiteral("取消"));
    connect(box, &QDialogButtonBox::accepted, this, [this] {
        if (save())
            accept();
    });
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(box);
}

SettingsDialog::~SettingsDialog()
{
    if (m_recording)
        emit hotkeyRecordingChanged(false);
}

void SettingsDialog::addTabPage(QWidget* page, const QString& title)
{
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(page);
    m_tabs->addTab(scroll, title);
}

// ---------------------------------------------------------------- 常规
void SettingsDialog::buildGeneralTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 10, 0, 0);
    lay->setSpacing(12);

    // 界面与启动
    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("界面与启动"));
        auto* form = makeForm();

        m_language = new QComboBox(page);
        m_language->addItem(QStringLiteral("跟随系统"), QStringLiteral("system"));
        m_language->addItem(QStringLiteral("简体中文"), QStringLiteral("zh"));
        m_language->addItem(QStringLiteral("English"), QStringLiteral("en"));
        if (int i = m_language->findData(m_settings->language); i >= 0)
            m_language->setCurrentIndex(i);
        form->addRow(QStringLiteral("显示语言"), m_language);

        m_autoStart = new QComboBox(page);
        m_autoStart->addItem(QStringLiteral("不开机启动"), QStringLiteral("off"));
#if defined(Q_OS_WIN)
        m_autoStart->addItem(QStringLiteral("开机启动（当前用户，注册表）"), QStringLiteral("user"));
        m_autoStart->addItem(QStringLiteral("开机启动（管理员权限，计划任务）"), QStringLiteral("admin"));
#elif defined(Q_OS_MACOS)
        m_autoStart->addItem(QStringLiteral("登录时启动（LaunchAgent）"), QStringLiteral("user"));
#else
        m_autoStart->addItem(QStringLiteral("登录时启动（autostart）"), QStringLiteral("user"));
#endif
        if (int i = m_autoStart->findData(m_settings->autoStart); i >= 0) {
            m_autoStart->setCurrentIndex(i);
        } else {
            // 非法/当前平台不支持的现值：保留为一项，避免保存时被静默改掉并删自启
            m_autoStart->addItem(
                QStringLiteral("当前配置值“%1”（无效或本平台不支持，保存不改动将保留）")
                    .arg(m_settings->autoStart),
                m_settings->autoStart);
            m_autoStart->setCurrentIndex(m_autoStart->count() - 1);
        }
        form->addRow(QStringLiteral("开机自启动"), m_autoStart);
        body->addLayout(form);

        m_desktopSprite = new QCheckBox(
            QStringLiteral("显示桌面精灵（屏幕右下角悬浮小助手，点击小窗直接 OCR / 翻译）"), page);
        m_desktopSprite->setChecked(m_settings->desktopSprite);
        m_desktopSprite->setToolTip(QStringLiteral(
            "桌面精灵常驻屏幕右下角，可拖动；左键单击打开小窗，右键可隐藏或退出。\n"
            "关闭后，截图工具栏的 OCR / 截图翻译会改用独立结果窗口。"));
        body->addWidget(m_desktopSprite);

        body->addWidget(UiStyle::hint(QStringLiteral(
            "• 应用自身界面目前为中文；系统文件对话框语言随“显示语言”切换。\n"
            "• 桌面精灵小窗支持 OCR 剪贴板图片、截图 OCR / 截图翻译结果直接显示，以及文字翻译。\n"
#if defined(Q_OS_WIN)
            "• 管理员模式自启通过计划任务实现，登录时以最高权限运行、不再弹 UAC（创建时可能弹一次）。\n"
            "• 以管理员运行时才能截取管理员权限的程序窗口（如任务管理器）。"
#else
            "• 登录时启动通过系统自启机制实现（macOS LaunchAgent / Linux autostart）。"
#endif
            ), page));
    }

    // 配置备份
    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("配置备份"));
        m_autoBackup = new QCheckBox(QStringLiteral("退出时自动备份配置（backups/ 目录，保留最近 10 份）"), page);
        m_autoBackup->setToolTip(QStringLiteral("备份含翻译引擎密钥（明文），请勿分享 backups/ 里的文件"));
        m_autoBackup->setChecked(m_settings->autoBackupConfig);
        body->addWidget(m_autoBackup);

        auto* btnRow = new QHBoxLayout;
        btnRow->setSpacing(8);
        m_backupNow = new QPushButton(UiStyle::lineIcon(QStringLiteral("backup")),
                                      QStringLiteral("立即备份配置"), page);
        auto* openBackups = new QPushButton(UiStyle::lineIcon(QStringLiteral("folder")),
                                            QStringLiteral("打开备份目录"), page);
        btnRow->addWidget(m_backupNow);
        btnRow->addWidget(openBackups);
#if defined(Q_OS_WIN)
        auto* restartAdmin = new QPushButton(UiStyle::lineIcon(QStringLiteral("shield")),
                                             QStringLiteral("以管理员身份重启"), page);
        restartAdmin->setToolTip(QStringLiteral("以管理员权限重新启动 SnapTrans（当前程序将退出）"));
        btnRow->addWidget(restartAdmin);
        connect(restartAdmin, &QPushButton::clicked, this, [this] {
            if (isDirty()) {
                const auto choice = QMessageBox::question(
                    this, QStringLiteral("以管理员身份重启"),
                    QStringLiteral("设置有未保存的修改。重启前先保存吗？"),
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
                    QMessageBox::Save);
                if (choice == QMessageBox::Cancel)
                    return;
                if (choice == QMessageBox::Save && !save())
                    return; // 校验/写入失败：留在当前进程，不重启
            }
            QString error;
            if (SystemOptions::restartAsAdmin(QCoreApplication::applicationFilePath(), &error)) {
                QApplication::quit(); // 新进程已启动并会等待本进程释放单实例通道
            } else {
                QMessageBox::warning(this, QStringLiteral("以管理员身份重启"), error);
            }
        });
#endif
        btnRow->addStretch(1);
        body->addLayout(btnRow);

        connect(m_backupNow, &QPushButton::clicked, this, [this] {
            const QString p = SystemOptions::backupConfig(m_settings->configPath());
            QMessageBox::information(
                this, QStringLiteral("备份"),
                p.isEmpty() ? QStringLiteral("备份失败")
                            : QStringLiteral("已备份到：\n%1\n\n注意：备份含翻译引擎密钥"
                                             "（明文），请勿分享该文件。")
                                  .arg(p));
        });
        connect(openBackups, &QPushButton::clicked, this, [this] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(
                SystemOptions::backupsDir(m_settings->configPath())));
        });
    }

    lay->addStretch(1);
    addTabPage(page, QStringLiteral("常规"));
}

// ---------------------------------------------------------------- 快捷键
void SettingsDialog::buildHotkeyTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 10, 0, 0);
    lay->setSpacing(12);

    QVBoxLayout* body = addSection(lay, page, QStringLiteral("全局热键"));
    auto* form = makeForm();
    m_snipKeyBtn = new KeyCaptureButton(m_settings->hotkeySnip, page);
    m_textKeyBtn = new KeyCaptureButton(m_settings->hotkeyTextTrans, page);
    m_ocrKeyBtn = new KeyCaptureButton(m_settings->hotkeyOcrClipboard, page);
    m_pinKeyBtn = new KeyCaptureButton(m_settings->hotkeyPinClipboard, page);
    form->addRow(QStringLiteral("截图"), m_snipKeyBtn);
    form->addRow(QStringLiteral("文字翻译窗口"), m_textKeyBtn);
    form->addRow(QStringLiteral("OCR 提取剪贴板图片"), m_ocrKeyBtn);
    form->addRow(QStringLiteral("剪贴板贴图"), m_pinKeyBtn);
    body->addLayout(form);

    const QList<QPair<QString, KeyCaptureButton*>> keyButtons = {
        {QStringLiteral("截图"), static_cast<KeyCaptureButton*>(m_snipKeyBtn)},
        {QStringLiteral("文字翻译窗口"), static_cast<KeyCaptureButton*>(m_textKeyBtn)},
        {QStringLiteral("OCR 提取剪贴板图片"), static_cast<KeyCaptureButton*>(m_ocrKeyBtn)},
        {QStringLiteral("剪贴板贴图"), static_cast<KeyCaptureButton*>(m_pinKeyBtn)},
    };
    for (const auto& [name, btn] : keyButtons) {
        btn->onListeningChanged = [this](bool on) {
            m_recording = on;
            emit hotkeyRecordingChanged(on);
        };
        btn->validator = [keyButtons, btn](const QString& candidate) {
            for (const auto& [otherName, other] : keyButtons) {
                if (other != btn
                    && other->value().compare(candidate, Qt::CaseInsensitive) == 0)
                    return QStringLiteral("与“%1”热键重复").arg(otherName);
            }
            return QString();
        };
    }

    auto* row = new QHBoxLayout;
    auto* resetBtn = UiStyle::ghostButton(QStringLiteral("恢复默认快捷键"), page);
    resetBtn->setToolTip(QStringLiteral("截图 Ctrl+Alt+A · 翻译 Ctrl+Alt+T · OCR Ctrl+Alt+O · 贴图 Ctrl+Alt+P"));
    row->addWidget(resetBtn);
    row->addStretch(1);
    body->addLayout(row);
    connect(resetBtn, &QPushButton::clicked, this, [this] {
        static_cast<KeyCaptureButton*>(m_snipKeyBtn)->setValue(QStringLiteral("Ctrl+Alt+A"));
        static_cast<KeyCaptureButton*>(m_textKeyBtn)->setValue(QStringLiteral("Ctrl+Alt+T"));
        static_cast<KeyCaptureButton*>(m_ocrKeyBtn)->setValue(QStringLiteral("Ctrl+Alt+O"));
        static_cast<KeyCaptureButton*>(m_pinKeyBtn)->setValue(QStringLiteral("Ctrl+Alt+P"));
    });

    lay->addWidget(UiStyle::hint(QStringLiteral(
        "录制：点击按钮后按下组合键；Backspace 清除（禁用该热键）；Esc 取消。\n"
        "无修饰单键会被拒绝（F 键除外），四项热键不能重复；录制期间全局热键暂停。\n"
        "与 Snipaste 共存时请避开其占用的 F1 / F3。"), page));
    lay->addStretch(1);
    addTabPage(page, QStringLiteral("快捷键"));
}

// ---------------------------------------------------------------- OCR
void SettingsDialog::buildOcrTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 10, 0, 0);
    lay->setSpacing(12);

    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("OCR 识别模型（PP-OCRv6）"));
        auto* form = makeForm();

        m_ocrModel = new QComboBox(page);
        m_ocrModel->addItem(QStringLiteral("Tiny · 最快、体积最小（约 7 MB）"), QStringLiteral("tiny"));
        m_ocrModel->addItem(QStringLiteral("Small · 均衡，默认推荐（约 32 MB）"), QStringLiteral("small"));
        m_ocrModel->addItem(QStringLiteral("Medium · 精度优先、较慢（约 140 MB）"), QStringLiteral("medium"));
        if (int i = m_ocrModel->findData(m_settings->ocrModel); i >= 0)
            m_ocrModel->setCurrentIndex(i);
        m_ocrModel->setToolTip(QStringLiteral("三档均为本地离线模型，中英文共用"));
        form->addRow(QStringLiteral("模型等级"), m_ocrModel);
        body->addLayout(form);
    }

    lay->addWidget(UiStyle::hint(QStringLiteral(
        "• Tiny：速度最快、内存占用最低，适合配置较低的电脑或简单清晰的截图。\n"
        "• Small：默认档位，速度与准确率比较均衡，适合日常截图文字提取。\n"
        "• Medium：参数量最大，复杂排版、小字和低清晰度图片更准，但识别更慢、占用内存更高。\n"
        "• 三档模型均随程序放在 models\\ppocrv6-tiny / ppocrv6-small / ppocrv6-medium，离线可用。\n"
        "• 修改后点击「保存」立即生效：下一次 OCR 自动重新加载所选模型，无需重启程序。"), page));
    lay->addStretch(1);
    addTabPage(page, QStringLiteral("OCR"));
}

// ---------------------------------------------------------------- 翻译
void SettingsDialog::buildTranslateTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 10, 0, 0);
    lay->setSpacing(12);

    // 翻译引擎
    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("翻译引擎"));
        auto* form = makeForm();

        m_engine = new QComboBox(page);
        m_engine->addItem(QStringLiteral("本地混元 Hy-MT3（离线大模型，推荐）"), QStringLiteral("local"));
        m_engine->addItem(QStringLiteral("MyMemory（免密钥，在线）"), QStringLiteral("mymemory"));
        m_engine->addItem(QStringLiteral("Google 免费接口（需代理可达）"), QStringLiteral("google_free"));
        m_engine->addItem(QStringLiteral("DeepL（需密钥）"), QStringLiteral("deepl"));
        m_engine->addItem(QStringLiteral("百度翻译（需密钥，国内稳定）"), QStringLiteral("baidu"));
        if (int i = m_engine->findData(m_settings->translator); i >= 0)
            m_engine->setCurrentIndex(i);
        form->addRow(QStringLiteral("翻译引擎"), m_engine);

        auto* localRow = new QHBoxLayout;
        localRow->setSpacing(8);
        m_localModel = new QLineEdit(m_settings->localModelPath, page);
        m_localModel->setPlaceholderText(QStringLiteral("models/Hy-MT3-1.8B-Q4_K_M.gguf"));
        m_localBrowseBtn = new QPushButton(QStringLiteral("浏览…"), page);
        localRow->addWidget(m_localModel, 1);
        localRow->addWidget(m_localBrowseBtn);
        form->addRow(QStringLiteral("本地模型"), localRow);
        connect(m_localBrowseBtn, &QPushButton::clicked, this, [this] {
            const QString appDir = QCoreApplication::applicationDirPath();
            QString startDir = appDir + QStringLiteral("/models");
            const QString cur = LocalServer::resolveModelPath(m_localModel->text());
            if (QFileInfo::exists(cur))
                startDir = QFileInfo(cur).absolutePath();
            const QString file = QFileDialog::getOpenFileName(
                this, QStringLiteral("选择本地翻译模型（GGUF）"), startDir,
                QStringLiteral("GGUF 模型 (*.gguf);;所有文件 (*)"));
            if (file.isEmpty())
                return;
            const QString rel = QDir(appDir).relativeFilePath(file);
            m_localModel->setText(!rel.startsWith(QLatin1String("..")) ? rel : file);
        });

        m_localThreads = new QSpinBox(page);
        m_localThreads->setRange(0, 32);
        m_localThreads->setSpecialValueText(QStringLiteral("自动"));
        m_localThreads->setSuffix(QStringLiteral(" 线程"));
        m_localThreads->setValue(m_settings->localThreads);
        m_localThreads->setMaximumWidth(160);
        m_localThreads->setToolTip(QStringLiteral("0 = 自动（CPU 逻辑线程的一半，4~12）"));
        form->addRow(QStringLiteral("推理线程数"), m_localThreads);

        m_targetLang = new QComboBox(page);
        fillLangCombo(m_targetLang);
        if (int i = m_targetLang->findData(m_settings->targetLang); i >= 0)
            m_targetLang->setCurrentIndex(i);
        form->addRow(QStringLiteral("目标语言"), m_targetLang);

        m_fallbackLang = new QComboBox(page);
        fillLangCombo(m_fallbackLang);
        if (int i = m_fallbackLang->findData(m_settings->fallbackLang); i >= 0)
            m_fallbackLang->setCurrentIndex(i);
        form->addRow(QStringLiteral("源语言相同时改译为"), m_fallbackLang);
        body->addLayout(form);
    }

    // 在线引擎密钥
    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("在线引擎密钥（可选）"));
        auto* form = makeForm();

        m_deeplKey = new QLineEdit(m_settings->deeplKey, page);
        m_deeplKey->setEchoMode(QLineEdit::Password);
        m_deeplKey->setPlaceholderText(QStringLiteral("DeepL-Auth-Key（free 版以 :fx 结尾）"));
        form->addRow(QStringLiteral("DeepL 密钥"), m_deeplKey);

        m_baiduAppId = new QLineEdit(m_settings->baiduAppId, page);
        form->addRow(QStringLiteral("百度 App ID"), m_baiduAppId);
        m_baiduKey = new QLineEdit(m_settings->baiduKey, page);
        m_baiduKey->setEchoMode(QLineEdit::Password);
        form->addRow(QStringLiteral("百度密钥"), m_baiduKey);
        body->addLayout(form);
    }

    auto applyKeys = [this] {
        const QString p = m_engine->currentData().toString();
        m_deeplKey->setEnabled(p == QLatin1String("deepl"));
        m_baiduAppId->setEnabled(p == QLatin1String("baidu"));
        m_baiduKey->setEnabled(p == QLatin1String("baidu"));
        const bool local = p == QLatin1String("local");
        m_localModel->setEnabled(local);
        m_localBrowseBtn->setEnabled(local);
        m_localThreads->setEnabled(local);
    };
    connect(m_engine, &QComboBox::currentIndexChanged, this, applyKeys);
    applyKeys();

    lay->addWidget(UiStyle::hint(QStringLiteral(
        "默认使用本地混元 Hy-MT3 离线翻译：文本不上传、无额度限制，由程序目录下 llama\\llama-server.exe 加载 models\\ 中的 GGUF 模型。\n"
        "首次翻译时自动启动本地服务（约 1~5 秒加载模型），之后保持常驻。\n"
        "模型路径可改用 models\\Hy-MT3-7B-Q4_K_M.gguf（质量略高，CPU 推理约慢 3~4 倍）。\n"
        "Google 免费接口在国内不可直接访问，可在「网络」页配置本地代理（如 v2ray/xray 的 10808 端口）后使用。"), page));
    lay->addStretch(1);
    addTabPage(page, QStringLiteral("翻译"));
}

// ---------------------------------------------------------------- 网络
void SettingsDialog::buildNetworkTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 10, 0, 0);
    lay->setSpacing(12);

    QVBoxLayout* body = addSection(lay, page, QStringLiteral("代理"));
    auto* form = makeForm();

    m_proxyMode = new QComboBox(page);
    m_proxyMode->addItem(QStringLiteral("不使用代理"), QStringLiteral("none"));
    m_proxyMode->addItem(QStringLiteral("跟随系统代理"), QStringLiteral("system"));
    m_proxyMode->addItem(QStringLiteral("SOCKS5 代理"), QStringLiteral("socks5"));
    m_proxyMode->addItem(QStringLiteral("HTTP 代理"), QStringLiteral("http"));
    if (int i = m_proxyMode->findData(m_settings->proxyMode); i >= 0)
        m_proxyMode->setCurrentIndex(i);
    form->addRow(QStringLiteral("代理模式"), m_proxyMode);

    m_proxyHost = new QLineEdit(m_settings->proxyHost, page);
    form->addRow(QStringLiteral("主机"), m_proxyHost);
    m_proxyPort = new QSpinBox(page);
    m_proxyPort->setRange(1, 65535);
    m_proxyPort->setValue(m_settings->proxyPort);
    m_proxyPort->setMaximumWidth(160);
    form->addRow(QStringLiteral("端口"), m_proxyPort);
    body->addLayout(form);

    auto applyEnabled = [this] {
        const QString m = m_proxyMode->currentData().toString();
        const bool manual = m == QLatin1String("socks5") || m == QLatin1String("http");
        m_proxyHost->setEnabled(manual);
        m_proxyPort->setEnabled(manual);
    };
    connect(m_proxyMode, &QComboBox::currentIndexChanged, this, applyEnabled);
    applyEnabled();

    lay->addWidget(UiStyle::hint(QStringLiteral(
        "本地 v2ray/xray 一般为 SOCKS5 127.0.0.1:10808；Clash 常见 HTTP 7890。\n"
        "配置代理后可将翻译引擎切换为 Google 免费接口；本地混元 Hy-MT3 不走代理。"), page));
    lay->addStretch(1);
    addTabPage(page, QStringLiteral("网络"));
}

// ---------------------------------------------------------------- 保存
void SettingsDialog::buildSaveTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 10, 0, 0);
    lay->setSpacing(12);

    QVBoxLayout* body = addSection(lay, page, QStringLiteral("截图保存"));
    auto* form = makeForm();
    auto* dirRow = new QHBoxLayout;
    dirRow->setSpacing(8);
    m_saveDir = new QLineEdit(m_settings->saveDir, page);
    m_saveDir->setPlaceholderText(QStringLiteral("留空使用 图片/SnapTrans"));
    auto* browse = new QPushButton(QStringLiteral("浏览…"), page);
    dirRow->addWidget(m_saveDir, 1);
    dirRow->addWidget(browse);
    form->addRow(QStringLiteral("保存目录"), dirRow);
    body->addLayout(form);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("选择保存目录"),
                                                            m_saveDir->text().isEmpty()
                                                                ? m_settings->resolvedSaveDir()
                                                                : m_saveDir->text());
        if (!d.isEmpty())
            m_saveDir->setText(d);
    });

    lay->addWidget(UiStyle::hint(QStringLiteral(
        "保存格式支持 PNG / JPG / BMP / WebP，按保存对话框中选择的扩展名决定。"), page));
    lay->addStretch(1);
    addTabPage(page, QStringLiteral("保存"));
}

// ---------------------------------------------------------------- 保存
namespace {
// 标签页下标：常规 0 / 快捷键 1 / OCR 2 / 翻译 3 / 网络 4 / 保存 5
constexpr int kTabHotkey = 1;
constexpr int kTabTranslate = 3;
constexpr int kTabNetwork = 4;
constexpr int kTabSave = 5;
} // namespace

bool SettingsDialog::isDirty() const
{
    auto key = [](QPushButton* b) { return static_cast<KeyCaptureButton*>(b)->value(); };
    return m_language->currentData().toString() != m_initial.language
        || m_desktopSprite->isChecked() != m_initial.desktopSprite
        || m_autoStart->currentData().toString() != m_initial.autoStart
        || m_autoBackup->isChecked() != m_initial.autoBackupConfig
        || key(m_snipKeyBtn) != m_initial.hotkeySnip
        || key(m_pinKeyBtn) != m_initial.hotkeyPinClipboard
        || key(m_textKeyBtn) != m_initial.hotkeyTextTrans
        || key(m_ocrKeyBtn) != m_initial.hotkeyOcrClipboard
        || m_ocrModel->currentData().toString() != m_initial.ocrModel
        || m_engine->currentData().toString() != m_initial.translator
        || m_deeplKey->text().trimmed() != m_initial.deeplKey
        || m_baiduAppId->text().trimmed() != m_initial.baiduAppId
        || m_baiduKey->text().trimmed() != m_initial.baiduKey
        || m_localModel->text().trimmed() != m_initial.localModelPath
        || m_localThreads->value() != m_initial.localThreads
        || m_targetLang->currentData().toString() != m_initial.targetLang
        || m_fallbackLang->currentData().toString() != m_initial.fallbackLang
        || m_proxyMode->currentData().toString() != m_initial.proxyMode
        || m_proxyHost->text().trimmed() != m_initial.proxyHost
        || m_proxyPort->value() != m_initial.proxyPort
        || m_saveDir->text().trimmed() != m_initial.saveDir;
}

bool SettingsDialog::save()
{
    auto fail = [this](int tab, QWidget* focus, const QString& message) {
        m_tabs->setCurrentIndex(tab);
        QMessageBox::warning(this, QStringLiteral("设置未保存"), message);
        if (focus)
            focus->setFocus(Qt::OtherFocusReason);
        return false;
    };

    // ---- 校验：热键重复（录制时已查重，这里兜底手改配置带入的重复）----
    const QList<QPair<QString, QPushButton*>> keyButtons = {
        {QStringLiteral("截图"), m_snipKeyBtn},
        {QStringLiteral("文字翻译窗口"), m_textKeyBtn},
        {QStringLiteral("OCR 提取剪贴板图片"), m_ocrKeyBtn},
        {QStringLiteral("剪贴板贴图"), m_pinKeyBtn},
    };
    for (int i = 0; i < keyButtons.size(); ++i) {
        const QString a = static_cast<KeyCaptureButton*>(keyButtons.at(i).second)->value();
        if (a.isEmpty())
            continue;
        for (int j = i + 1; j < keyButtons.size(); ++j) {
            const QString b = static_cast<KeyCaptureButton*>(keyButtons.at(j).second)->value();
            if (a.compare(b, Qt::CaseInsensitive) == 0)
                return fail(kTabHotkey, keyButtons.at(j).second,
                            QStringLiteral("“%1”与“%2”热键重复（%3），请改其中一个。")
                                .arg(keyButtons.at(i).first, keyButtons.at(j).first, a));
        }
    }

    // ---- 校验：引擎密钥必填 / 本地模型路径存在 ----
    const QString engine = m_engine->currentData().toString();
    if (engine == QLatin1String("deepl") && m_deeplKey->text().trimmed().isEmpty())
        return fail(kTabTranslate, m_deeplKey,
                    QStringLiteral("翻译引擎为 DeepL 时必须填写 DeepL 密钥。"));
    if (engine == QLatin1String("baidu")) {
        if (m_baiduAppId->text().trimmed().isEmpty())
            return fail(kTabTranslate, m_baiduAppId,
                        QStringLiteral("翻译引擎为百度翻译时必须填写百度 App ID。"));
        if (m_baiduKey->text().trimmed().isEmpty())
            return fail(kTabTranslate, m_baiduKey,
                        QStringLiteral("翻译引擎为百度翻译时必须填写百度密钥。"));
    }
    if (engine == QLatin1String("local")) {
        const QString configured = m_localModel->text().trimmed();
        const QString resolved = LocalServer::resolveModelPath(
            configured.isEmpty() ? LocalServer::defaultModelName() : configured);
        if (!QFileInfo::exists(resolved)) {
            if (!configured.isEmpty())
                return fail(kTabTranslate, m_localModel,
                            QStringLiteral("本地模型文件不存在：\n%1\n请修正路径或改用在线引擎。")
                                .arg(QDir::toNativeSeparators(resolved)));
            // 默认模型未放置：允许保存其它设置，但明确提醒本地翻译暂不可用
            m_tabs->setCurrentIndex(kTabTranslate);
            const auto choice = QMessageBox::question(
                this, QStringLiteral("本地模型未找到"),
                QStringLiteral("默认本地模型不存在：\n%1\n本地翻译将不可用。"
                               "仍要保存设置吗？")
                    .arg(QDir::toNativeSeparators(resolved)),
                QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel);
            if (choice != QMessageBox::Save)
                return false;
        }
    }

    // ---- 校验：代理主机 / 保存目录 ----
    const QString proxyMode = m_proxyMode->currentData().toString();
    if ((proxyMode == QLatin1String("socks5") || proxyMode == QLatin1String("http"))
        && m_proxyHost->text().trimmed().isEmpty())
        return fail(kTabNetwork, m_proxyHost, QStringLiteral("手动代理必须填写主机。"));
    const QString saveDir = m_saveDir->text().trimmed();
    if (!saveDir.isEmpty() && !QFileInfo(saveDir).isDir() && !QDir().mkpath(saveDir))
        return fail(kTabSave, m_saveDir,
                    QStringLiteral("保存目录不存在且无法创建：\n%1")
                        .arg(QDir::toNativeSeparators(saveDir)));

    // ---- 合并：重读磁盘配置，只覆盖本对话框改动过的字段 ----
    AppSettings merged;
    merged.load();
    auto apply = [](auto& field, const auto& uiValue, const auto& initialValue) {
        if (uiValue != initialValue)
            field = uiValue;
    };
    apply(merged.language, m_language->currentData().toString(), m_initial.language);
    apply(merged.desktopSprite, m_desktopSprite->isChecked(), m_initial.desktopSprite);
    apply(merged.autoStart, m_autoStart->currentData().toString(), m_initial.autoStart);
    apply(merged.autoBackupConfig, m_autoBackup->isChecked(), m_initial.autoBackupConfig);
    apply(merged.hotkeySnip, static_cast<KeyCaptureButton*>(m_snipKeyBtn)->value(),
          m_initial.hotkeySnip);
    apply(merged.hotkeyPinClipboard, static_cast<KeyCaptureButton*>(m_pinKeyBtn)->value(),
          m_initial.hotkeyPinClipboard);
    apply(merged.hotkeyTextTrans, static_cast<KeyCaptureButton*>(m_textKeyBtn)->value(),
          m_initial.hotkeyTextTrans);
    apply(merged.hotkeyOcrClipboard, static_cast<KeyCaptureButton*>(m_ocrKeyBtn)->value(),
          m_initial.hotkeyOcrClipboard);
    apply(merged.ocrModel, m_ocrModel->currentData().toString(), m_initial.ocrModel);
    apply(merged.translator, engine, m_initial.translator);
    apply(merged.deeplKey, m_deeplKey->text().trimmed(), m_initial.deeplKey);
    apply(merged.baiduAppId, m_baiduAppId->text().trimmed(), m_initial.baiduAppId);
    apply(merged.baiduKey, m_baiduKey->text().trimmed(), m_initial.baiduKey);
    {
        QString model = m_localModel->text().trimmed();
        if (model.isEmpty())
            model = LocalServer::defaultModelName();
        apply(merged.localModelPath, model, m_initial.localModelPath);
    }
    apply(merged.localThreads, m_localThreads->value(), m_initial.localThreads);
    apply(merged.targetLang, m_targetLang->currentData().toString(), m_initial.targetLang);
    apply(merged.fallbackLang, m_fallbackLang->currentData().toString(), m_initial.fallbackLang);
    apply(merged.proxyMode, proxyMode, m_initial.proxyMode);
    apply(merged.proxyHost, m_proxyHost->text().trimmed(), m_initial.proxyHost);
    apply(merged.proxyPort, m_proxyPort->value(), m_initial.proxyPort);
    apply(merged.saveDir, saveDir, m_initial.saveDir);

    QString error;
    if (!merged.sync(&error)) {
        QMessageBox::warning(this, QStringLiteral("设置未保存"),
                             QStringLiteral("写入配置失败：%1").arg(error));
        return false;
    }
    *m_settings = merged;
    m_initial = merged;
    return true;
}
