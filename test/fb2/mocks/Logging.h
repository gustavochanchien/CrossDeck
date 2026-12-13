#pragma once

#include <cstdio>

// Errors print so a failing conversion test shows why; info/debug stay quiet.
#define LOG_ERR(tag, fmt, ...) std::fprintf(stderr, "[%s] " fmt "\n", tag __VA_OPT__(, ) __VA_ARGS__)
#define LOG_INF(...)
#define LOG_DBG(...)
