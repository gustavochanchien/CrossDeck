from pathlib import Path

Import("env")


PROJECT_DIR = Path(env.subst("$PROJECT_DIR"))
MARKER = "/* CrossPoint wolfSSL compatibility overrides */"
OVERRIDES = f"""

{MARKER}
#undef NO_DH
#ifndef HAVE_FFDHE_2048
#define HAVE_FFDHE_2048
#endif
/* MEMFIX-PORT: 8192 handles up to RSA-4096 keys (the public-CA maximum,
   ISRG Root X1 included) with half the per-bignum heap of 16384: with
   WOLFSSL_SMALL_STACK each fast-math temp is FP_MAX_BITS/8 * 2 bytes on the
   heap, and TLS cert verification allocates dozens at once. */
#undef FP_MAX_BITS
#define FP_MAX_BITS 8192
/* Allow peers that serve cross-signed chains with an untrusted/retired root at
   the top (e.g. archive.org sending Go Daddy Class 2 CA above Go Daddy Root G2,
   or SSL.com/Let's Encrypt cross-signed chains) to validate against any trusted
   root in TlsTrust while still strictly verifying the peer cert and chain. */
#ifndef WOLFSSL_ALT_CERT_CHAINS
#define WOLFSSL_ALT_CERT_CHAINS
#endif
/* SHA-384 (built from sha512.c, so SHA-512 comes with it). P-384 issuers sign
   with ecdsa-with-SHA384: Let's Encrypt YE1/YE2 under Root YE / ISRG Root X2
   (api.mangadex.org) and Google Trust Services WE1 under GTS Root R4
   (gutendex.com). Without it those handshakes fail with HASH_TYPE_E (-232).
   The truncated SHA-512/224 and SHA-512/256 variants are not used by TLS. */
#ifndef WOLFSSL_SHA512
#define WOLFSSL_SHA512
#endif
#ifndef WOLFSSL_SHA384
#define WOLFSSL_SHA384
#endif
#ifndef WOLFSSL_NOSHA512_224
#define WOLFSSL_NOSHA512_224
#endif
#ifndef WOLFSSL_NOSHA512_256
#define WOLFSSL_NOSHA512_256
#endif
/* Verify P-384 signatures with single-precision math, as P-256 already is
   (WOLFSSL_HAVE_SP_ECC in platformio.ini). The Let's Encrypt ECDSA chain needs
   three P-384 verifies; on fast-math bignums that made the ESP32-C3 handshake
   with api.mangadex.org take ~9 s, and its edge closes any connection whose
   handshake is not done ~5 s after connect, so the request hit a closed socket
   (status -1). With SP P-384 the same handshake measured ~4.0 s on an X3. */
#if defined(WOLFSSL_HAVE_SP_ECC) && !defined(WOLFSSL_SP_384)
#define WOLFSSL_SP_384
#endif
/* Arduino-wolfSSL always defines DEBUG_WOLFSSL, but SecureClient turns the
   trace on only in FREEINK_WOLFSSL_DEBUG builds. Drop it otherwise so the trace
   code and strings are not linked. Set the flag for all sources (build_flags),
   not just SecureNet, to keep the trace. */
#ifndef FREEINK_WOLFSSL_DEBUG
#undef DEBUG_WOLFSSL
#endif
"""


def patch_user_settings(path: Path) -> None:
    text = path.read_text()
    if MARKER in text:
        text = text.split(MARKER, 1)[0].rstrip()
    path.write_text(text + OVERRIDES + "\n")
    print(f"Patched wolfSSL settings: {path.relative_to(PROJECT_DIR)}")


def ensure_wolfssl_settings(env, require_found=False) -> None:
    libdeps_dir = Path(env.subst("$PROJECT_LIBDEPS_DIR"))
    active_settings = libdeps_dir / env.subst("$PIOENV") / "Arduino-wolfSSL/src/user_settings.h"
    if not active_settings.is_file():
        if require_found:
            raise RuntimeError(f"Arduino-wolfSSL user_settings.h not found at {active_settings}")
        return
    patch_user_settings(active_settings)


def _ensure_wolfssl_before_link(source, target, env):
    ensure_wolfssl_settings(env, require_found=True)


ensure_wolfssl_settings(env, require_found=False)
env.AddPreAction("$BUILD_DIR/${PROGNAME}.elf", _ensure_wolfssl_before_link)


# SecureClient::reserveFullRecord() grows the input buffer once per download
# connection. Stock wolfSSL frees it again after every record, so these patches
# keep a reserved buffer until wolfSSL_free(), and free an empty buffer before
# growing it so a 16KB record does not need both blocks at once.
SHRINK_BEFORE = """    if (!forcedFree && (usedLength > STATIC_BUFFER_LEN ||
            ssl->buffers.clearOutputBuffer.length > 0))
        return;
"""

SHRINK_AFTER = SHRINK_BEFORE + """
#ifdef FREEINK_WOLFSSL_RETAIN_INPUT_BUFFER
    /* Keep only SecureClient's reservation; must equal kFullRecordCapacity. */
    if (!forcedFree && usedLength == 0 &&
            ssl->buffers.inputBuffer.bufferSize == MAX_RECORD_SIZE + 256 + 64) {
        ForceZero(ssl->buffers.inputBuffer.buffer,
            ssl->buffers.inputBuffer.length);
        ssl->buffers.inputBuffer.idx = 0;
        ssl->buffers.inputBuffer.length = 0;
        return;
    }
#endif
"""

GROW_BEFORE = """    if (usedLength < 0 || size < 0) {
        WOLFSSL_MSG("GrowInputBuffer() called with negative number");
        return BAD_FUNC_ARG;
    }
"""

GROW_AFTER = GROW_BEFORE + """
#ifdef FREEINK_WOLFSSL_RELEASE_EMPTY_INPUT_BUFFER
    /* Free a fully read buffer first, so the old and new blocks do not coexist. */
    if (usedLength == 0 && ssl->buffers.inputBuffer.dynamicFlag &&
            ssl->buffers.inputBuffer.idx == ssl->buffers.inputBuffer.length)
        ShrinkInputBuffer(ssl, FORCED_FREE);
#endif
"""

# The retained size above must match the SDK's reservation size.
SDK_CAPACITY = "constexpr int kFullRecordCapacity = (1 << 14) + 256 + 64;"
SDK_CLIENT = PROJECT_DIR / "freeink-sdk/libs/network/SecureNet/src/SecureClient.cpp"


def patch_internal(env, node):
    upstream = Path(node.srcnode().get_abspath()).resolve()
    library = upstream.parents[2]
    if upstream.parent.parent.name != "src" or upstream.parent.name != "src" or library.name != "Arduino-wolfSSL":
        return node
    source = upstream.read_text(encoding="utf-8")
    version = (library / "library.properties").read_text(encoding="utf-8")
    if "\nversion=5.7.2\n" not in version or source.count(SHRINK_BEFORE) != 1 or source.count(GROW_BEFORE) != 1:
        raise RuntimeError("Review the wolfSSL input buffer patch for this wolfSSL version")
    if SDK_CAPACITY not in SDK_CLIENT.read_text(encoding="utf-8"):
        raise RuntimeError("Review the wolfSSL input buffer patch for this SDK's kFullRecordCapacity")

    patched = source.replace(SHRINK_BEFORE, SHRINK_AFTER).replace(GROW_BEFORE, GROW_AFTER)
    target = Path(env.subst("$BUILD_DIR")) / "patched/wolfssl_internal.c"
    if not target.is_file() or target.read_text(encoding="utf-8") != patched:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(patched, encoding="utf-8")
        print(f"Patched wolfSSL input buffer: {target}")
    return env.File(str(target))


env.AddBuildMiddleware(patch_internal, "*internal.c")
