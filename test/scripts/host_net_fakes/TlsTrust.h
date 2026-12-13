#pragma once

// Host fake of lib/TlsTrust: configures a (fake) CA bundle so the fake transport can
// record that every request was made with peer verification on.

#include <SecureHttpClient.h>

namespace tlstrust {

inline const char* rootCaBundle() { return "-----BEGIN FAKE TEST ROOT-----"; }
inline void ensureClockForTls() {}
inline void configureClient(freeink::SecureHttpClient& http) { http.setCACert(rootCaBundle()); }

}  // namespace tlstrust
