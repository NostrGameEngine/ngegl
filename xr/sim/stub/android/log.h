// Minimal android/log.h stub for desktop test builds.
#ifndef _OXR_SIM_ANDROID_LOG_H
#define _OXR_SIM_ANDROID_LOG_H
#include <stdio.h>
typedef enum android_LogPriority {
    ANDROID_LOG_UNKNOWN = 0, ANDROID_LOG_DEFAULT, ANDROID_LOG_VERBOSE,
    ANDROID_LOG_DEBUG, ANDROID_LOG_INFO, ANDROID_LOG_WARN,
    ANDROID_LOG_ERROR, ANDROID_LOG_FATAL, ANDROID_LOG_SILENT,
} android_LogPriority;
#define __android_log_print(prio, tag, ...) \
    do { printf("[%s] ", tag); printf(__VA_ARGS__); printf("\n"); } while(0)
#endif
