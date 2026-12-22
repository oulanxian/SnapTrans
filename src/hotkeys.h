#pragma once
#include <QAbstractNativeEventFilter>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>

// 全局热键编号（与 RegisterHotKey 的 id 一一对应）
enum HotkeyId {
    HotkeySnip = 1,
    HotkeyPinClipboard = 2,
    HotkeyTextTranslate = 3,
    HotkeyOcrClipboard = 4,
};

// 全局热键：RegisterHotKey + 原生消息过滤
class HotkeyManager : public QObject, public QAbstractNativeEventFilter
{
    Q_OBJECT
public:
    explicit HotkeyManager(QObject* parent = nullptr);
    ~HotkeyManager() override;

    // 批量注册 {HotkeyId, 热键字符串}；字符串为空表示禁用（不算失败）。
    // 返回注册失败（无效或被占用）的热键列表，全部成功返回空。
    QStringList registerAll(const QList<QPair<int, QString>>& hotkeys);
    void unregisterAll();
    Q_INVOKABLE void dispatchHotkey(int id);

signals:
    void snipTriggered();
    void pinClipboardTriggered();
    void textTranslateTriggered();
    void ocrClipboardTriggered();

protected:
    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

private:
    QList<int> m_registered;
    // id -> 当前已注册的热键字符串；重注册失败回滚时据此恢复旧组合
    QMap<int, QString> m_registeredSeqs;
};
