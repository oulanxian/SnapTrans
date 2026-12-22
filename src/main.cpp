#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QMutex>
#include <QMutexLocker>
#include <QtGlobal>

#include <windows.h>

#include "appcontroller.h"
#include "appsettings.h"
#include "uistyle.h"

static void logMessageHandler(QtMsgType type, const QMessageLogContext&, const QString& msg)
{
    static QMutex mutex;
    QMutexLocker lock(&mutex);
    static QFile file;
    static bool tried = false;
    if (!tried) {
        tried = true;
        file.setFileName(AppSettings().logPath());
        file.open(QIODevice::Append | QIODevice::Text);
    }
    if (file.isOpen()) {
        file.write(QStringLiteral("[%1] %2\n")
                       .arg(QDateTime::currentDateTime().toString(Qt::ISODate), msg)
                       .toUtf8());
        file.flush();
    }
    Q_UNUSED(type);
}

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("SnapTrans"));
    QApplication::setOrganizationName(QStringLiteral("SnapTrans"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    // 统一所有界面的视觉风格（Fusion + 浅色主题 + 圆角卡片）
    UiStyle::apply(app);
    QApplication::setWindowIcon(UiStyle::appIcon());
    // 托盘常驻程序：关闭文字翻译 / OCR / 设置 / 结果面板等窗口时不应退出进程
    QApplication::setQuitOnLastWindowClosed(false);

    qInstallMessageHandler(logMessageHandler);

    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\SnapTrans_SingleInstance");
    if (single && GetLastError() == ERROR_ALREADY_EXISTS) {
        QMessageBox::information(nullptr, QStringLiteral("SnapTrans"),
                                 QStringLiteral("SnapTrans 已在运行，请查看系统托盘。"));
        return 0;
    }

    AppController controller;
    controller.start();
    return app.exec();
}
