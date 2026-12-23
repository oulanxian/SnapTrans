#pragma once

// 崩溃捕获：程序闪退时把现场留在磁盘上，便于事后定位。
//   Windows：SEH 未处理异常过滤器 → 写 minidump（dbghelp）到 <配置目录>/crash/，
//            并向 log.txt 追加一行 [CRASH]（异常码 / 地址）；
//   Unix：SIGSEGV / SIGABRT / SIGFPE / SIGBUS / SIGILL 处理器，
//            用 backtrace 把调用栈写进 log.txt（信号安全，不触碰 Qt 堆）。
// 日志路径在 install() 时解析并缓存（便携模式 = exe 同目录 log.txt）。
namespace CrashLog {
void install();
}
