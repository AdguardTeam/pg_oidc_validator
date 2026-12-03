# Runtime dependencies

This document describes what the release archive needs at run time, how the
requirements were measured, and why each dependency is linked the way it is.

## Supported runtime

The release archive targets Linux on `amd64` and `arm64` with:

- glibc 2.38 or newer (Debian 13 trixie baseline).
- OpenSSL 3.x (`libcrypto.so.3`).
- A libcurl with the OpenSSL ABI namespace (`CURL_OPENSSL_4`), such as the
  Debian 13 `libcurl4t64` package.
- PostgreSQL 18 or newer with the OAuth validator API.

One archive is published per CPU architecture. The runtime ABI floor is the
same for both.

The module is a shared library loaded into the PostgreSQL server process. It
does not start a service and does not listen on a port.

## Direct dependencies

The following table comes from `readelf -d` and `readelf --version-info` on a
release artifact.

| SONAME | Debian package | Purpose |
| --- | --- | --- |
| `libcurl.so.4` | `libcurl4t64` | OIDC discovery and JWKS retrieval |
| `libcrypto.so.3` | `libssl3t64` | JWT signature verification |
| `libgcc_s.so.1` | `libgcc-s1` | Compiler helper routines |
| `libc.so.6` | `libc6` | C library |
| `ld-linux-*.so.*` | `libc6` | Dynamic loader reference |

Notes:

- There is no `libstdc++.so.6` dependency. The module links the C++ runtime
  statically, so the archive contains no `GLIBCXX_` or `CXXABI_` symbol
  versions.
- There is no `libssl.so.3` dependency. The module uses libcrypto only.
  PostgreSQL already loads libcrypto for TLS, and the module links
  `-lcrypto` explicitly so the loader uses that same copy.
- jwt-cpp and picojson are header-only. They are compiled into the module
  and add no runtime dependency.
- The `CURL_OPENSSL_4` symbol version is an ABI requirement. A libcurl built
  against a different TLS backend uses a different symbol version and does
  not satisfy the module.

## Package installation

On Debian and Ubuntu, install the runtime packages with:

```sh
apt-get install -y --no-install-recommends ca-certificates libcurl4t64
```

`libcurl4t64` pulls its own transitive dependencies, including `libssl3t64`,
`libnghttp2-14`, `libldap-2.5-0`, `libssh2-1`, and `libzstd1`. These are
normal system packages and are not bundled in the archive.

The CloudNativePG PostgreSQL image does not contain `libcurl4t64`. The OCI
extension image ships `libcurl.so.4` and its missing transitive libraries in
its `system` directory, so a CloudNativePG deployment needs no package
installation. See [CNPG.md](CNPG.md) for the exact list and for the
`ld_library_path` setting.

The release archive does not bundle libraries. Install `libcurl4t64` on hosts
that use the archive.

## C++ runtime

The module is written in C++23 but does not expose the C++ standard library
across the PostgreSQL ABI. The build links libstdc++ statically
(`-static-libstdc++`) and exports only three symbols:

- `Pg_magic_func`
- `_PG_init`
- `_PG_oauth_validator_module_init`

The linker version script in `src/pg_oidc_validator.map` hides every other
symbol. This prevents C++ template symbols from colliding with other
extensions in the same server process.

`USE_LIBCXX=1` replaces the static GNU C++ runtime with static libc++ and
libc++abi. Release builds use the default GNU toolchain.

## Static linking evaluation

| Dependency | Decision | Reason |
| --- | --- | --- |
| jwt-cpp, picojson | Compiled in | Header-only, no runtime library exists |
| libstdc++ | Static | Removes a C++ runtime ABI requirement |
| libcurl | Dynamic | Static curl needs many codec, HTTP/2, LDAP, and SSH libraries; dynamic `libcurl4t64` receives security updates from the distribution |
| OpenSSL | Dynamic | PostgreSQL must use one libcrypto copy in the process; bundling a second copy risks duplicate crypto state and conflicting versions |
| glibc | Dynamic | Static glibc in a plugin is unsupported and unsafe |

The archive does not contain PostgreSQL, compilers, headers, test binaries,
or system libraries. The OCI extension image contains the additional runtime
libraries described in [CNPG.md](CNPG.md).

## Audit commands

Run these commands on an extracted archive:

```sh
so=lib/pg_oidc_validator.so
readelf -d "$so" | grep NEEDED
readelf --version-info "$so" | grep -E 'GLIBC_|OPENSSL_|CURL_'
readelf -d "$so" | grep -E 'RPATH|RUNPATH'
nm -D --defined-only "$so"
ldd -r "$so"
```

`ldd -r` reports PostgreSQL symbols as undefined. This is expected: the
server executable resolves them when it loads the module. A `not found` line
for a shared library is a packaging defect.

The release pipeline runs `ci/verify-artifact.sh`, which enforces:

- the expected architecture and SONAME list;
- a glibc symbol floor no higher than 2.41;
- the `CURL_OPENSSL_4` ABI;
- no dynamic C++ runtime versions;
- no RPATH or RUNPATH;
- only the three exported symbols;
- an archive size below 2 MiB.

The packaged artifact is then loaded by the PostgreSQL binary in the pinned
CloudNativePG image. That load is the ABI test: the module magic, the OAuth
validator magic, and every dynamic symbol must resolve.

## Measured values

For `pg_oidc_validator` 1.1.0-adg.3, built on Debian 13 with GCC 14 and
PostgreSQL 18.7 headers:

- Uncompressed `lib/pg_oidc_validator.so`: 462,072 bytes on `arm64`.
- Compressed archive: about 188 KiB.
- Highest glibc symbol version: `GLIBC_2.38`.
- OpenSSL symbol version: `OPENSSL_3.0.0`.
- libcurl symbol version: `CURL_OPENSSL_4`.
