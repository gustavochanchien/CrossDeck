#pragma once
// The fuzzer drives the parsers through millions of malformed inputs; their
// error logs are expected noise, so they compile to nothing here.
inline void formatFuzzLog(const char*, const char*, ...) {}
#define LOG_ERR(...) formatFuzzLog(__VA_ARGS__)
#define LOG_WRN(...) formatFuzzLog(__VA_ARGS__)
#define LOG_INF(...) formatFuzzLog(__VA_ARGS__)
#define LOG_DBG(...) formatFuzzLog(__VA_ARGS__)
