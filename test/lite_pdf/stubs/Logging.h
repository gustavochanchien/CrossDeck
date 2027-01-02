#pragma once

inline void litePdfTestLog(const char*, const char*, ...) {}
#define LOG_ERR(...) litePdfTestLog(__VA_ARGS__)
#define LOG_INF(...) litePdfTestLog(__VA_ARGS__)
#define LOG_DBG(...) litePdfTestLog(__VA_ARGS__)
