"""Build freeink-sdk's OpdsImplicitAuth.cpp with CrossDeck's verified TLS trust bundle.

Keeps the pinned freeink-sdk submodule clean by compiling a patched copy in
$BUILD_DIR/patched/OpdsImplicitAuth.cpp (same AddBuildMiddleware pattern as
scripts/patch_arduino_dns.py and scripts/patch_wolfssl.py).
"""

from pathlib import Path

INCLUDE_ANCHOR = "#include <SecureHttpClient.h>"
INCLUDE_PATCHED = (
    "#include <SecureHttpClient.h>\n"
    "\n"
    "namespace tlstrust {\n"
    "void configureClient(freeink::SecureHttpClient& http);\n"
    "}"
)

BEFORE = "    http.setInsecure();"
AFTER = "    tlstrust::configureClient(http);"


def patch_source(source: str) -> str:
    if BEFORE not in source:
        if "setInsecure(" not in source and (
            "setCACert(" in source or "tlstrust::configureClient(" in source
        ):
            return source
        raise RuntimeError(
            "Review scripts/patch_opds_tls.py for this freeink-sdk OpdsImplicitAuth.cpp version"
        )
    if source.count(INCLUDE_ANCHOR) != 1 or source.count(BEFORE) != 1:
        raise RuntimeError(
            "Review scripts/patch_opds_tls.py: expected exactly one SecureHttpClient include and setInsecure() call"
        )
    patched = source.replace(INCLUDE_ANCHOR, INCLUDE_PATCHED, 1).replace(BEFORE, AFTER, 1)
    if "setInsecure(" in patched:
        raise RuntimeError("scripts/patch_opds_tls.py left a setInsecure() call in OpdsImplicitAuth.cpp")
    return patched


def patch_opds_implicit_auth(env, node):
    project_dir = Path(env.subst("$PROJECT_DIR"))
    upstream = (project_dir / "freeink-sdk/libs/network/Opds/src/OpdsImplicitAuth.cpp").resolve()
    if Path(node.srcnode().get_abspath()).resolve() != upstream:
        return node
    patched = patch_source(upstream.read_text(encoding="utf-8"))
    target = Path(env.subst("$BUILD_DIR")) / "patched/OpdsImplicitAuth.cpp"
    if not target.is_file() or target.read_text(encoding="utf-8") != patched:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(patched, encoding="utf-8")
        print(f"Patched OPDS implicit auth TLS verification: {target}")
    return env.File(str(target))


if "Import" in globals():
    Import("env")  # noqa: F821
    env.AddBuildMiddleware(patch_opds_implicit_auth, "*OpdsImplicitAuth.cpp")  # noqa: F821
