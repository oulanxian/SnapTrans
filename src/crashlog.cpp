#include "crashlog.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include <cstdio>
#include <cstring>
#include <string>

#ifdef Q_OS_WIN
// ================================================================ Windows
// SEH 未处理异常过滤器：log.txt 记一行 [CRASH]，并写 minidump 到 crash/。

#include <windows.h>
#include <dbghelp.h>

namespace {

std::wstring g_logPathW;
std::wstring g_crashDirW;
// dbghelp 在 install() 时预加载并解析函数指针：崩溃上下文里 LoadLibrary
// 可能因加载器锁失败（实测 0 字节 dump 的根因）。
using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                          PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION,
                                          PMINIDUMP_CALLBACK_INFORMATION);
MiniDumpWriteDumpFn g_dumpFn = nullptr;

QString resolveLogPath()
{
    // 与 AppSettings::logPath 同规则：便携模式（exe 同目录）优先
    const QString portable = QCoreApplication::applicationDirPath()
                             + QStringLiteral("/log.txt");
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QFile::exists(portable) || appData.isEmpty() ? portable
                                                        : appData + QStringLiteral("/log.txt");
}

void appendLine(const char* line)
{
    if (FILE* f = _wfsopen(g_logPathW.c_str(), L"ab", _SH_DENYNO)) {
        std::fwrite(line, 1, std::strlen(line), f);
        std::fputc('\n', f);
        std::fclose(f);
    }
}

std::string timestamp()
{
    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

} // namespace

LONG WINAPI crashFilter(EXCEPTION_POINTERS* info)
{
    const EXCEPTION_RECORD* er = info ? info->ExceptionRecord : nullptr;
    const DWORD code = er ? er->ExceptionCode : 0;
    const void* addr = er ? er->ExceptionAddress : nullptr;
    char line[180];
    std::snprintf(line, sizeof(line),
                  "[%s] [CRASH] unhandled exception code=0x%08lX addr=%p "
                  "(minidump in crash/)",
                  timestamp().c_str(), static_cast<unsigned long>(code), addr);
    appendLine(line);

    // 写 minidump（dbghelp 已在 install() 预加载，直接用缓存的函数指针）
    if (g_dumpFn && !g_crashDirW.empty()) {
        SYSTEMTIME st{};
        ::GetLocalTime(&st);
        wchar_t name[200];
        std::swprintf(name, 200, L"%s\\SnapTrans_%04d%02d%02d_%02d%02d%02d.dmp",
                      g_crashDirW.c_str(), st.wYear, st.wMonth, st.wDay,
                      st.wHour, st.wMinute, st.wSecond);
        HANDLE file = ::CreateFileW(name, GENERIC_WRITE, 0, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION mei{};
            mei.ThreadId = ::GetCurrentThreadId();
            mei.ExceptionPointers = info;
            mei.ClientPointers = FALSE;
            g_dumpFn(::GetCurrentProcess(), ::GetCurrentProcessId(), file,
                     static_cast<MINIDUMP_TYPE>(MiniDumpWithDataSegs
                                                | MiniDumpWithHandleData
                                                | MiniDumpWithUnloadedModules
                                                | MiniDumpWithIndirectlyReferencedMemory),
                     &mei, nullptr, nullptr);
            ::CloseHandle(file);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH; // 继续系统默认处理（WER 记录仍在）
}

namespace CrashLog {

void install()
{
    const QString log = resolveLogPath();
    const QString crashDir = QFileInfo(log).absolutePath() + QStringLiteral("/crash");
    QDir().mkpath(crashDir);
    g_logPathW = log.toStdWString();
    g_crashDirW = crashDir.toStdWString();
    if (HMODULE dbghelp = ::LoadLibraryW(L"dbghelp.dll"))
        g_dumpFn = reinterpret_cast<MiniDumpWriteDumpFn>(
            ::GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    ::SetUnhandledExceptionFilter(&crashFilter);
}

} // namespace CrashLog

#else
// ================================================================ Unix
// 致命信号处理器：backtrace 写入 log.txt（只做 async-signal-safe 调用）。

#include <csignal>
#include <execinfo.h>
#include <fcntl.h>
#include <unistd.h>

namespace {
std::string g_logPath;
std::string g_crashDir; // 预留：崩溃时无需目录操作
} // namespace

void crashSignal(int sig)
{
    const char prefix[] = "\n[CRASH] fatal signal ";
    char head[64];
    std::snprintf(head, sizeof(head), "%d, backtrace:\n", sig);
    const int fd = ::open(g_logPath.c_str(), O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (fd >= 0) {
        ::write(fd, prefix, sizeof(prefix) - 1);
        ::write(fd, head, std::strlen(head));
        void* frames[64];
        const int n = ::backtrace(frames, 64);
        ::backtrace_symbols_fd(frames, n, fd);
        ::close(fd);
    }
    struct sigaction sa{};
    sa.sa_handler = SIG_DFL;
    ::sigaction(sig, &sa, nullptr);
    ::raise(sig); // 恢复默认行为（core dump / 进程终止）
}

namespace CrashLog {

void install()
{
    // 便携模式（exe 同目录 log.txt）优先，与 AppSettings::logPath 一致
    QString log = QCoreApplication::applicationDirPath() + QStringLiteral("/log.txt");
    if (!QFile::exists(log)) {
        const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (!appData.isEmpty())
            log = appData + QStringLiteral("/log.txt");
    }
    QDir().mkpath(QFileInfo(log).absolutePath());
    g_logPath = log.toStdString();
    g_crashDir.clear();
    const int sigs[] = {SIGSEGV, SIGABRT, SIGFPE, SIGBUS, SIGILL};
    for (int s : sigs) {
        struct sigaction sa{};
        sa.sa_handler = &crashSignal;
        sigemptyset(&sa.sa_mask); // macOS: macro, no ::
        ::sigaction(s, &sa, nullptr);
    }
}

} // namespace CrashLog

#endif
