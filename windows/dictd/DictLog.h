//
//  DictLog.h — fire_dictd.exe 后台查字进程诊断日志（OutputDebugStringW + 文件落盘）
//
//  与 TSF 层 FIRE_LOG 对等：Debug 配置（fire_dictd.vcxproj 已定义 FIRE_DEBUG）下
//  同时输出 OutputDebugStringW（DbgView 可见）与文件（便于事后收集，无需事先开 DbgView）。
//  Release 下编译为空指令，零开销。
//
//  用法：
//    DLOG(L"Init: dict open took %.3fms\n", ms);
//    DLOG_ENTER();
//    计时：DictPerfMs()（QPC，微秒精度），两次调用相减即为耗时。
//
//  行前缀：[dictd][HH:MM:SS.mmm][+Nms][tid=T]
//    - 墙钟时间戳与 TSF 层 FIRE_LOG 同格式，便于卡顿排查时跨进程对齐时间线；
//    - +Nms 为相对进程启动的毫秒。
//
//  日志文件路径（固定）：
//    %LOCALAPPDATA%\WinFire\logs\fire_dictd_<pid>.log
//  常驻进程单写者 + 每行 fflush（不 fclose），进程被强杀也不丢已刷行，
//  且比每行 fopen/fclose 便宜一个量级（HandleRequest 持锁期间的日志不能太贵）。
//
#pragma once

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

#include "Version.h"  // FIRE_VER_STRING（构建期从 VERSION 生成）

namespace firewin {

// QPC 高精度计时（毫秒，double，微秒精度）：GetTickCount64 粒度 ~15ms，
// 测不出 1-2ms 级的 IPC/SQL 耗时。[perf] 耗时统计专用。
// 定义在 FIRE_DEBUG 条件编译外：DictServer.cpp 的计时语句是普通代码
//（非 DLOG 宏参数），Release 下也需可编译（不调用即零成本）。
inline double DictPerfMs() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f = {};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER c = {};
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

#ifdef FIRE_DEBUG

// 毫秒时间戳（相对进程启动），便于看各阶段耗时与请求间隔。
inline ULONGLONG DictLogTick() {
    static ULONGLONG start = GetTickCount64();
    return GetTickCount64() - start;
}

inline DWORD DictLogTid() { return GetCurrentThreadId(); }

// 计算日志文件路径并打开追加句柄：%LOCALAPPDATA%\WinFire\logs\fire_dictd_<pid>.log
inline FILE* OpenDictLogFile() {
    wchar_t base[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    std::wstring dir;
    if (n > 0 && n < MAX_PATH) {
        dir = std::wstring(base) + L"\\WinFire\\logs";
    } else {
        wchar_t temp[MAX_PATH] = {0};
        GetTempPathW(MAX_PATH, temp);
        dir = std::wstring(temp) + L"WinFire_logs";
    }
    CreateDirectoryW(dir.c_str(), nullptr);  // 已存在则忽略错误
    std::wstring path =
        dir + L"\\fire_dictd_" + std::to_wstring(GetCurrentProcessId()) + L".log";
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path.c_str(), L"a, ccs=UTF-8") == 0) return fp;
    return nullptr;
}

// 实际输出：[dictd][HH:MM:SS.mmm][+Nms][tid=T] <msg>
inline void DictLogV(const wchar_t* fmt, ...) {
    wchar_t body[2048];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(body, _countof(body), _TRUNCATE, fmt, args);
    va_end(args);

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[2300];
    _snwprintf_s(line, _countof(line), _TRUNCATE,
                 L"[dictd][%02d:%02d:%02d.%03d][+%lums][tid=%lu] %s",
                 st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                 (unsigned long)DictLogTick(),
                 (unsigned long)DictLogTid(), body);
    OutputDebugStringW(line);

    // 文件落盘：常驻句柄（首次写入时惰性打开）+ 每行 fflush。
    static std::mutex fileMtx;
    static FILE* fp = OpenDictLogFile();  // magic static：多连接线程下只开一次
    {
        std::lock_guard<std::mutex> lock(fileMtx);
        if (fp) {
            fwprintf(fp, L"%s", line);
            fflush(fp);
        }
    }
}

// 版本横幅：每进程一次。打印 WinFire 版本号 + pid，便于日志文件识别。
inline void DictLogBannerOnce() {
    static bool printed = false;
    if (printed) return;
    printed = true;
    DictLogV(L"===== dictd DIAG BANNER ===== WinFire v" _CRT_WIDE(FIRE_VER_STRING)
             L"  pid=%lu =====\n", (unsigned long)GetCurrentProcessId());
}

#else
// Release 模式下 DictLogBannerOnce 为空操作，便于 wWinMain 无条件调用，
// 避免业务代码用 #ifdef 包裹（与下方 DLOG 宏的降级策略一致）。
inline void DictLogBannerOnce() {}
#endif // FIRE_DEBUG

}  // namespace firewin

// ---- 日志宏 ----
#ifdef FIRE_DEBUG
#define DLOG(...) ::firewin::DictLogV(__VA_ARGS__)
#define DLOG_ENTER() ::firewin::DictLogV(L">>> %hs\n", __FUNCTION__)
#else
#define DLOG(...)   ((void)0)
#define DLOG_ENTER() ((void)0)
#endif
