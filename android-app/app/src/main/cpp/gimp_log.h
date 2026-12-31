#pragma once

#include <android/log.h>

#define GIMP_LOG_TAG "GimpAndroid"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  GIMP_LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN,  GIMP_LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, GIMP_LOG_TAG, __VA_ARGS__)
#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, GIMP_LOG_TAG, __VA_ARGS__)
