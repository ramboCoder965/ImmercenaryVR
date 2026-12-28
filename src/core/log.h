#pragma once

#include <cstdarg>
#include <cstdio>

#ifdef __ANDROID__
#include <android/log.h>
#define IM_LOG_TAG "ImmercenaryVR"
#endif

namespace im {

enum class LogLevel {
    Debug,
    Info,
    Warn,
    Error,
};

inline void log_v(LogLevel level, const char* fmt, va_list ap) {
#ifdef __ANDROID__
    int prio = ANDROID_LOG_INFO;
    switch (level) {
        case LogLevel::Debug: prio = ANDROID_LOG_DEBUG; break;
        case LogLevel::Info:  prio = ANDROID_LOG_INFO;  break;
        case LogLevel::Warn:  prio = ANDROID_LOG_WARN;  break;
        case LogLevel::Error: prio = ANDROID_LOG_ERROR; break;
    }
    __android_log_vprint(prio, IM_LOG_TAG, fmt, ap);
#else
    const char* tag = "INFO";
    switch (level) {
        case LogLevel::Debug: tag = "DEBUG"; break;
        case LogLevel::Info:  tag = "INFO";  break;
        case LogLevel::Warn:  tag = "WARN";  break;
        case LogLevel::Error: tag = "ERROR"; break;
    }
    std::fprintf(stderr, "[%s] ", tag);
    std::vfprintf(stderr, fmt, ap);
    std::fprintf(stderr, "\n");
    std::fflush(stderr);
#endif
}

inline void log_msg(LogLevel level, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_v(level, fmt, ap);
    va_end(ap);
}

#define IM_LOGD(...) ::im::log_msg(::im::LogLevel::Debug, __VA_ARGS__)
#define IM_LOGI(...) ::im::log_msg(::im::LogLevel::Info,  __VA_ARGS__)
#define IM_LOGW(...) ::im::log_msg(::im::LogLevel::Warn,  __VA_ARGS__)
#define IM_LOGE(...) ::im::log_msg(::im::LogLevel::Error, __VA_ARGS__)

}  // namespace im
