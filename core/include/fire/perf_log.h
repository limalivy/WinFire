//
//  perf_log.h — 内核耗时统计日志钩子（平台无关，纯 C++17）
//
//  core 不得依赖平台 API/日志设施；Windows 层（TSF）在 Debug 构建下经
//  set_perf_log_fn 注入 sink，把内核关键路径（handle_key / 候选刷新 /
//  二三组词组合查询等）的耗时转发到 FIRE_LOG 文件日志。
//  未注入 sink（Release / 单元测试）时 perf_logf 只做一次空指针判断，零副作用。
//
//  计时用 std::chrono::steady_clock（单调、微秒级），耗时统一格式 %.3f ms。
//
#pragma once

#include <chrono>
#include <cstdarg>
#include <cstdio>

namespace fire {

// 平台注入的日志 sink：接收 UTF-8 单行文本（调用方保证不含换行符）。
using PerfLogFn = void (*)(const char* msg);

// 注入/撤销 sink（传 nullptr 关闭）。平台层在引擎初始化时调用一次。
inline PerfLogFn g_perf_log_fn = nullptr;
inline void set_perf_log_fn(PerfLogFn fn) { g_perf_log_fn = fn; }

// steady_clock 毫秒（double）。两次调用相减即为耗时。
inline double perf_now_ms() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// 耗时日志：无 sink 时直接返回（不格式化，零开销）。
inline void perf_logf(const char* fmt, ...) {
    if (!g_perf_log_fn) return;
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    g_perf_log_fn(buf);
}

}  // namespace fire
