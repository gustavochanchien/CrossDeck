#pragma once

namespace freeink {
class SecureHttpClient;
}

namespace tlstrust {

// Curated Mozilla NSS root CA bundle (PEM) stored in flash (.rodata).
// Covers Let's Encrypt, DigiCert, Sectigo/USERTrust/COMODO, Google Trust
// Services, Amazon/Starfield, GlobalSign, Microsoft, SSL.com, and GoDaddy
// (~38 KB flash, ~11-12 KB transient wolfSSL CertManager heap during handshake
// — safe within ESP32-C3 RAM limits).
const char* rootCaBundle();

// Ensures the system clock is plausible (via TrustedTime / SNTP) so X.509
// NotBefore/NotAfter validation works on boards without an RTC.
void ensureClockForTls();

// Configures a SecureHttpClient to verify peer certificates and hostnames
// against the curated root CA bundle.
void configureClient(freeink::SecureHttpClient& http);

}  // namespace tlstrust
