#pragma once

namespace freeink {
class SecureHttpClient;
}

namespace tlstrust {

inline const char* rootCaBundle() { return ""; }
inline void ensureClockForTls() {}
inline void configureClient(freeink::SecureHttpClient&) {}

}  // namespace tlstrust
