#include "hotkeys.h"

#include <QCoreApplication>
#include <windows.h>
#include <utility>

namespace {
struct HotkeySpec {
    UINT modifiers = 0;
    UINT vk = 0;
    bool valid() const { return vk != 0; }
};

HotkeySpec parseHotkey(QString s)
{
    HotkeySpec h;
    s = s.trimmed();
    if (s.isEmpty())
        return {};
    const auto parts = s.split(QLatin1Char('+'), Qt::SkipEmptyParts);
    for (const QString& raw : parts) {
        const QString u = raw.trimmed().toUpper();
        if (u == QLatin1String("CTRL") || u == QLatin1String("CONTROL"))
            h.modifiers |= MOD_CONTROL;
        else if (u == QLatin1String("SHIFT"))
            h.modifiers |= MOD_SHIFT;
        else if (u == QLatin1String("ALT"))
            h.modifiers |= MOD_ALT;
        else if (u == QLatin1String("WIN") || u == QLatin1String("META") || u == QLatin1String("WINDOWS"))
            h.modifiers |= MOD_WIN;
        else if (u.size() == 1) {
            const QChar c = u.at(0);
            if (c.isDigit())
                h.vk = '0' + c.digitValue();
            else if (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
                h.vk = c.toLatin1();
            else
                return {};
        } else if (u.startsWith(QLatin1Char('F'))) {
            bool ok = false;
            const int n = u.mid(1).toInt(&ok);
            if (ok && n >= 1 && n <= 24)
                h.vk = VK_F1 + n - 1;
            else
                return {};
        } else if (u == QLatin1String("PRTSC") || u == QLatin1String("PRINTSCREEN"))
            h.vk = VK_SNAPSHOT;
        else if (u == QLatin1String("SPACE"))
            h.vk = VK_SPACE;
        else
            return {};
    }
    return h.valid() ? h : HotkeySpec{};
}
} // namespace

HotkeyManager::HotkeyManager(QObject* parent)
    : QObject(parent)
{
    qApp->installNativeEventFilter(this);
}

HotkeyManager::~HotkeyManager()
{
    unregisterAll();
    if (qApp)
        qApp->removeNativeEventFilter(this);
}

QStringList HotkeyManager::registerAll(const QList<QPair<int, QString>>& hotkeys)
{
    unregisterAll();
    QStringList failed;

    for (const auto& [id, seq] : hotkeys) {
        if (seq.trimmed().isEmpty())
            continue; // 留空 = 禁用该热键，不算失败
        const HotkeySpec spec = parseHotkey(seq);
        if (!spec.valid()) {
            failed << seq;
            continue;
        }
        if (!RegisterHotKey(nullptr, id, spec.modifiers | MOD_NOREPEAT, spec.vk)) {
            failed << seq;
            continue;
        }
        m_registered.append(id);
    }
    return failed;
}

void HotkeyManager::unregisterAll()
{
    for (const int id : std::as_const(m_registered))
        UnregisterHotKey(nullptr, id);
    m_registered.clear();
}

bool HotkeyManager::nativeEventFilter(const QByteArray& /*eventType*/, void* message, qintptr* /*result*/)
{
    const MSG* msg = static_cast<MSG*>(message);
    if (msg->message != WM_HOTKEY)
        return false;
    switch (int(msg->wParam)) {
    case HotkeySnip:
        emit snipTriggered();
        return true;
    case HotkeyPinClipboard:
        emit pinClipboardTriggered();
        return true;
    case HotkeyTextTranslate:
        emit textTranslateTriggered();
        return true;
    case HotkeyOcrClipboard:
        emit ocrClipboardTriggered();
        return true;
    default:
        return false;
    }
}
