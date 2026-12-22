#include "hotkeys.h"

#include <QCoreApplication>
#include <QMap>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <Carbon/Carbon.h>
#elif defined(Q_OS_LINUX)
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <xcb/xcb.h>
#endif

namespace {
// 修饰键 / 虚拟键码：Windows 用 Win32 常量；非 Windows 仅用于解析校验，
// 数值本身不下发给系统（registerAll 直接把非空热键报为失败）。
#ifdef Q_OS_WIN
constexpr quint32 kModAlt = MOD_ALT;
constexpr quint32 kModControl = MOD_CONTROL;
constexpr quint32 kModShift = MOD_SHIFT;
constexpr quint32 kModWin = MOD_WIN;
constexpr quint32 kVkF1 = VK_F1;
constexpr quint32 kVkSnapshot = VK_SNAPSHOT;
constexpr quint32 kVkSpace = VK_SPACE;
#else
constexpr quint32 kModAlt = 0x0001;
constexpr quint32 kModControl = 0x0002;
constexpr quint32 kModShift = 0x0004;
constexpr quint32 kModWin = 0x0008;
constexpr quint32 kVkF1 = 0x1000;
constexpr quint32 kVkSnapshot = 0x2000;
constexpr quint32 kVkSpace = 0x0020;
#endif

struct HotkeySpec {
    quint32 modifiers = 0;
    quint32 vk = 0;
    QString mainKey; // 主键名（A-Z/0-9/F1..F24/SPACE/PRTSC），供 mac/Linux 映射
    bool valid() const { return vk != 0; }
    bool operator==(const HotkeySpec& o) const
    {
        return modifiers == o.modifiers && vk == o.vk;
    }
};

// 解析 "Ctrl+Shift+A" 形式的热键字符串。以下情况一律判无效（返回空 spec）：
//  - 多个主键（如 "Ctrl+A+B"），不再静默取最后一个；
//  - 无修饰键的单键（如 "A"、"Space"），注册后会劫持全系统打字；
//    F1~F24 与 PrtSc 例外，允许单独使用；
//  - 未知键名、重复修饰键、只有修饰键没有主键。
HotkeySpec parseHotkey(QString s)
{
    HotkeySpec h;
    s = s.trimmed();
    if (s.isEmpty())
        return {};
    const auto parts = s.split(QLatin1Char('+'), Qt::SkipEmptyParts);
    bool haveMainKey = false;
    bool bareAllowed = false; // 主键是 F 键 / PrtSc 时允许无修饰
    for (const QString& raw : parts) {
        const QString u = raw.trimmed().toUpper();
        quint32 mod = 0;
        if (u == QLatin1String("CTRL") || u == QLatin1String("CONTROL"))
            mod = kModControl;
        else if (u == QLatin1String("SHIFT"))
            mod = kModShift;
        else if (u == QLatin1String("ALT"))
            mod = kModAlt;
        else if (u == QLatin1String("WIN") || u == QLatin1String("META")
                 || u == QLatin1String("WINDOWS"))
            mod = kModWin;
        if (mod != 0) {
            if (h.modifiers & mod)
                return {}; // 重复修饰键
            h.modifiers |= mod;
            continue;
        }
        if (haveMainKey)
            return {}; // 多个主键
        haveMainKey = true;
        h.mainKey = u;
        if (u.size() == 1) {
            const QChar c = u.at(0);
            if (c.isDigit())
                h.vk = quint32('0' + c.digitValue());
            else if (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
                h.vk = quint32(c.toLatin1());
            else
                return {};
        } else if (u.startsWith(QLatin1Char('F'))) {
            bool ok = false;
            const int n = u.mid(1).toInt(&ok);
            if (ok && n >= 1 && n <= 24) {
                h.vk = kVkF1 + quint32(n - 1);
                bareAllowed = true;
            } else {
                return {};
            }
        } else if (u == QLatin1String("PRTSC") || u == QLatin1String("PRINTSCREEN")) {
            h.vk = kVkSnapshot;
            bareAllowed = true;
        } else if (u == QLatin1String("SPACE")) {
            h.vk = kVkSpace;
        } else {
            return {};
        }
    }
    if (!h.valid())
        return {};
    if (h.modifiers == 0 && !bareAllowed)
        return {}; // 无修饰单键拒绝（F 键 / PrtSc 除外）
    return h;
}

#if defined(Q_OS_MACOS)
// ---- macOS: Carbon RegisterEventHotKey ----
quint32 macKeyCode(const QString& k)
{
    static const QMap<QString, quint32> map = {
        {"A",0},{"S",1},{"D",2},{"F",3},{"H",4},{"G",5},{"Z",6},{"X",7},{"C",8},{"V",9},
        {"B",11},{"Q",12},{"W",13},{"E",14},{"R",15},{"Y",16},{"T",17},
        {"1",18},{"2",19},{"3",20},{"4",21},{"6",22},{"5",23},{"9",25},{"7",26},{"8",28},{"0",29},
        {"O",31},{"U",32},{"I",34},{"P",35},{"L",37},{"J",38},{"K",40},{"N",45},{"M",46},
        {"SPACE",49},{"PRTSC",105}, // PrtSc -> F13
        {"F1",122},{"F2",120},{"F3",99},{"F4",118},{"F5",96},{"F6",97},{"F7",98},{"F8",100},
        {"F9",101},{"F10",109},{"F11",103},{"F12",111},{"F13",105},{"F14",107},{"F15",113},
        {"F16",106},{"F17",64},{"F18",79},{"F19",80},{"F20",90}};
    return map.value(k, 0xFFFFFFFFu);
}
quint32 macModifiers(quint32 m)
{
    quint32 out = 0;
    if (m & kModControl) out |= controlKey;
    if (m & kModAlt) out |= optionKey;
    if (m & kModShift) out |= shiftKey;
    if (m & kModWin) out |= cmdKey;
    return out;
}
QMap<int, EventHotKeyRef>& macRefs() { static QMap<int, EventHotKeyRef> r; return r; }
HotkeyManager* g_macManager = nullptr;
OSStatus macHotkeyHandler(EventHandlerCallRef, EventRef event, void*)
{
    EventHotKeyID hkId{};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID,
                          nullptr, sizeof(hkId), nullptr, &hkId) == noErr
        && g_macManager)
        QMetaObject::invokeMethod(g_macManager, "dispatchHotkey",
                                  Qt::QueuedConnection, Q_ARG(int, int(hkId.id)));
    return noErr;
}
bool platformRegister(int id, const HotkeySpec& spec)
{
    const quint32 code = macKeyCode(spec.mainKey);
    if (code == 0xFFFFFFFFu)
        return false;
    static bool handlerInstalled = false;
    if (!handlerInstalled) {
        EventTypeSpec type{kEventClassKeyboard, kEventHotKeyPressed};
        if (InstallApplicationEventHandler(NewEventHandlerUPP(macHotkeyHandler),
                                           1, &type, nullptr, nullptr) != noErr)
            return false;
        handlerInstalled = true;
    }
    EventHotKeyID hkId{'SNAP', UInt32(id)};
    EventHotKeyRef ref = nullptr;
    if (RegisterEventHotKey(code, macModifiers(spec.modifiers), hkId,
                            GetApplicationEventTarget(), 0, &ref) != noErr)
        return false;
    macRefs()[id] = ref;
    return true;
}
void platformUnregister(int id)
{
    if (EventHotKeyRef ref = macRefs().take(id))
        UnregisterEventHotKey(ref);
}
#elif defined(Q_OS_LINUX)
// ---- Linux X11: XGrabKey（Wayland 下 XOpenDisplay 失败则如实报注册失败）----
Display*& xDisplay() { static Display* d = nullptr; return d; }
bool& xErrorFlag() { static bool f = false; return f; }
int xErrorHandler(Display*, XErrorEvent*) { xErrorFlag() = true; return 0; }
struct XGrab { int keycode; unsigned int mods; };
QMap<int, XGrab>& xGrabs() { static QMap<int, XGrab> g; return g; }
KeySym xKeysym(const QString& k)
{
    if (k.size() == 1)
        return XStringToKeysym(k.toLower().toLatin1().constData());
    if (k == QLatin1String("SPACE")) return XK_space;
    if (k == QLatin1String("PRTSC")) return XK_Print;
    if (k.startsWith(QLatin1Char('F')))
        return XK_F1 + (k.mid(1).toInt() - 1);
    return NoSymbol;
}
unsigned int xModifiers(quint32 m)
{
    unsigned int out = 0;
    if (m & kModControl) out |= ControlMask;
    if (m & kModAlt) out |= Mod1Mask;
    if (m & kModShift) out |= ShiftMask;
    if (m & kModWin) out |= Mod4Mask;
    return out;
}
bool platformRegister(int id, const HotkeySpec& spec)
{
    if (!xDisplay())
        xDisplay() = XOpenDisplay(nullptr);
    if (!xDisplay())
        return false; // Wayland 原生会话等：无 X 连接
    const KeySym sym = xKeysym(spec.mainKey);
    if (sym == NoSymbol)
        return false;
    const int keycode = XKeysymToKeycode(xDisplay(), sym);
    if (!keycode)
        return false;
    const unsigned int mods = xModifiers(spec.modifiers);
    const Window root = DefaultRootWindow(xDisplay());
    auto* oldHandler = XSetErrorHandler(xErrorHandler);
    xErrorFlag() = false;
    // 连同 CapsLock/NumLock 状态一起抓取，避免锁定时热键失效
    for (unsigned int extra : {0u, (unsigned)LockMask, (unsigned)Mod2Mask, (unsigned)(LockMask | Mod2Mask)})
        XGrabKey(xDisplay(), keycode, mods | extra, root, True,
                 GrabModeAsync, GrabModeAsync);
    XSync(xDisplay(), False);
    XSetErrorHandler(oldHandler);
    if (xErrorFlag()) {
        for (unsigned int extra : {0u, (unsigned)LockMask, (unsigned)Mod2Mask, (unsigned)(LockMask | Mod2Mask)})
            XUngrabKey(xDisplay(), keycode, mods | extra, root);
        XSync(xDisplay(), False);
        return false;
    }
    xGrabs()[id] = {keycode, mods};
    return true;
}
void platformUnregister(int id)
{
    if (!xDisplay() || !xGrabs().contains(id))
        return;
    const XGrab g = xGrabs().take(id);
    const Window root = DefaultRootWindow(xDisplay());
    for (unsigned int extra : {0u, (unsigned)LockMask, (unsigned)Mod2Mask, (unsigned)(LockMask | Mod2Mask)})
        XUngrabKey(xDisplay(), g.keycode, g.mods | extra, root);
    XSync(xDisplay(), False);
}
#endif
} // namespace

void HotkeyManager::dispatchHotkey(int id)
{
    if (!m_registered.contains(id))
        return;
    switch (id) {
    case HotkeySnip: emit snipTriggered(); break;
    case HotkeyPinClipboard: emit pinClipboardTriggered(); break;
    case HotkeyTextTranslate: emit textTranslateTriggered(); break;
    case HotkeyOcrClipboard: emit ocrClipboardTriggered(); break;
    default: break;
    }
}

HotkeyManager::HotkeyManager(QObject* parent)
    : QObject(parent)
{
#ifdef Q_OS_MACOS
    g_macManager = this;
#endif
    if (qApp)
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
    // 先把整批解析完：有任何一条无效就整批不生效、旧注册原样保留，
    // 避免改错一个热键把其余已生效的也带丢。
    QMap<int, QString> desiredSeq;   // id -> 原始字符串（空 = 禁用）
    QMap<int, HotkeySpec> desired;   // id -> 解析结果（仅非空且有效）
    QStringList failed;
    for (const auto& [id, seq] : hotkeys) {
        desiredSeq[id] = seq;
        if (seq.trimmed().isEmpty())
            continue; // 留空 = 禁用该热键，不算失败
        const HotkeySpec spec = parseHotkey(seq);
        if (!spec.valid())
            failed << seq;
        else
            desired[id] = spec;
    }
    if (!failed.isEmpty())
        return failed;

#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && !defined(Q_OS_LINUX)
    m_registered.clear();
    m_registeredSeqs.clear();
    for (auto it = desiredSeq.constBegin(); it != desiredSeq.constEnd(); ++it) {
        if (!it.value().trimmed().isEmpty())
            failed << it.value();
    }
    return failed;
#elif defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
    // 与 Windows 相同的原子切换语义：未变化不动，失败回滚旧组合。
    const QMap<int, QString> oldSeqs = m_registeredSeqs;
    QMap<int, HotkeySpec> oldSpecs;
    for (auto it = oldSeqs.constBegin(); it != oldSeqs.constEnd(); ++it)
        oldSpecs[it.key()] = parseHotkey(it.value());
    QList<int> unregisteredOld;
    for (auto it = oldSpecs.constBegin(); it != oldSpecs.constEnd(); ++it) {
        const auto dit = desired.constFind(it.key());
        if (dit != desired.constEnd() && dit.value() == it.value()
            && dit.value().mainKey == it.value().mainKey)
            continue;
        platformUnregister(it.key());
        unregisteredOld.append(it.key());
    }
    QList<int> newlyRegistered;
    QString failedSeq;
    for (auto it = desired.constBegin(); it != desired.constEnd(); ++it) {
        const auto oit = oldSpecs.constFind(it.key());
        if (oit != oldSpecs.constEnd() && oit.value() == it.value()
            && oit.value().mainKey == it.value().mainKey)
            continue;
        if (!platformRegister(it.key(), it.value())) {
            failedSeq = desiredSeq.value(it.key());
            break;
        }
        newlyRegistered.append(it.key());
    }
    if (!failedSeq.isEmpty()) {
        for (const int id : std::as_const(newlyRegistered))
            platformUnregister(id);
        m_registered.clear();
        m_registeredSeqs.clear();
        for (auto it = oldSpecs.constBegin(); it != oldSpecs.constEnd(); ++it) {
            if (unregisteredOld.contains(it.key())
                && !platformRegister(it.key(), it.value())) {
                failed << oldSeqs.value(it.key());
                continue;
            }
            m_registered.append(it.key());
            m_registeredSeqs[it.key()] = oldSeqs.value(it.key());
        }
        failed.prepend(failedSeq);
        return failed;
    }
    m_registered.clear();
    m_registeredSeqs.clear();
    for (auto it = desired.constBegin(); it != desired.constEnd(); ++it) {
        m_registered.append(it.key());
        m_registeredSeqs[it.key()] = desiredSeq.value(it.key());
    }
    return failed;
#else
    // 原子切换：与旧注册完全相同的条目不动；其余先注销旧的再试注册新的，
    // 任一新组合注册失败（被占用等）就注销本批已注册的、把旧的逐个恢复。
    const QMap<int, QString> oldSeqs = m_registeredSeqs;
    QMap<int, HotkeySpec> oldSpecs;
    for (auto it = oldSeqs.constBegin(); it != oldSeqs.constEnd(); ++it)
        oldSpecs[it.key()] = parseHotkey(it.value());

    QList<int> unregisteredOld; // 本批注销掉的旧 id（回滚时要恢复）
    for (auto it = oldSpecs.constBegin(); it != oldSpecs.constEnd(); ++it) {
        const auto dit = desired.constFind(it.key());
        if (dit != desired.constEnd() && dit.value() == it.value())
            continue; // 未变化，保持注册不动
        UnregisterHotKey(nullptr, it.key());
        unregisteredOld.append(it.key());
    }

    QList<int> newlyRegistered;
    QString failedSeq;
    for (auto it = desired.constBegin(); it != desired.constEnd(); ++it) {
        const auto oit = oldSpecs.constFind(it.key());
        if (oit != oldSpecs.constEnd() && oit.value() == it.value())
            continue; // 未变化，上面没有注销它
        if (!RegisterHotKey(nullptr, it.key(),
                            it.value().modifiers | MOD_NOREPEAT, it.value().vk)) {
            failedSeq = desiredSeq.value(it.key());
            break;
        }
        newlyRegistered.append(it.key());
    }

    if (!failedSeq.isEmpty()) {
        // 回滚：撤掉本批新注册，恢复被注销的旧注册，记录恢复为旧状态。
        for (const int id : std::as_const(newlyRegistered))
            UnregisterHotKey(nullptr, id);
        m_registered.clear();
        m_registeredSeqs.clear();
        for (auto it = oldSpecs.constBegin(); it != oldSpecs.constEnd(); ++it) {
            const int id = it.key();
            if (unregisteredOld.contains(id)
                && !RegisterHotKey(nullptr, id,
                                   it.value().modifiers | MOD_NOREPEAT, it.value().vk)) {
                // 极小概率：回滚瞬间旧组合被别的程序抢走，该条确实丢失，如实上报
                failed << oldSeqs.value(id);
                continue;
            }
            m_registered.append(id);
            m_registeredSeqs[id] = oldSeqs.value(id);
        }
        failed.prepend(failedSeq);
        return failed;
    }

    m_registered.clear();
    m_registeredSeqs.clear();
    for (auto it = desired.constBegin(); it != desired.constEnd(); ++it) {
        m_registered.append(it.key());
        m_registeredSeqs[it.key()] = desiredSeq.value(it.key());
    }
    return failed;
#endif
}

void HotkeyManager::unregisterAll()
{
#ifdef Q_OS_WIN
    for (const int id : std::as_const(m_registered))
        UnregisterHotKey(nullptr, id);
#elif defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
    for (const int id : std::as_const(m_registered))
        platformUnregister(id);
#endif
    m_registered.clear();
    m_registeredSeqs.clear();
}

bool HotkeyManager::nativeEventFilter(const QByteArray& eventType, void* message,
                                      qintptr* /*result*/)
{
#ifdef Q_OS_LINUX
    if (eventType != QByteArrayLiteral("xcb_generic_event_t") || !message)
        return false;
    const auto* ev = static_cast<xcb_key_press_event_t*>(message);
    if ((ev->response_type & 0x7f) != XCB_KEY_PRESS)
        return false;
    const unsigned int state = ev->state & (ControlMask | Mod1Mask | ShiftMask | Mod4Mask);
    for (auto it = xGrabs().constBegin(); it != xGrabs().constEnd(); ++it) {
        if (it.value().keycode == ev->detail && it.value().mods == state
            && m_registered.contains(it.key())) {
            dispatchHotkey(it.key());
            return true;
        }
    }
    return false;
#elif !defined(Q_OS_WIN)
    Q_UNUSED(eventType);
    Q_UNUSED(message);
    return false;
#else
    if (eventType != QByteArrayLiteral("windows_generic_MSG") || !message)
        return false;
    const MSG* msg = static_cast<MSG*>(message);
    if (msg->message != WM_HOTKEY)
        return false;
    const int id = int(msg->wParam);
    // 只响应本管理器已注册的 id，避免误吞其他来源的 WM_HOTKEY。
    if (!m_registered.contains(id))
        return false;
    switch (id) {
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
#endif
}
