# miniz 3.1.2, pinned static source dependency

Upstream: https://github.com/richgel999/miniz

Exact commit: `77d0dce8627735138c51770d1799a1ef48f2117d` (release 3.1.2).
The unmodified upstream files were fetched from the raw URLs for this commit.
Their SHA-256 values are recorded in `UPSTREAM_SHA256.txt`. The upstream
`LICENSE` is retained and must be shipped in the third-party notices.

NskTSH compiles `miniz.c`, `miniz_tdef.c`, `miniz_tinfl.c`, and `miniz_zip.c`
as a static C library. Public compile definitions are `MINIZ_NO_STDIO`,
`MINIZ_NO_TIME`, and `MINIZ_NO_ZLIB_COMPATIBLE_NAMES`. Archive I/O therefore
uses the application's bounded Qt callbacks and supports Unicode paths.
The small `miniz_export.h` is an NskTSH static-build replacement for the
upstream CMake-generated export header; it is not an upstream modification.

ProjectArchive uses ZIP64, a canonical compact JSON manifest, per-entry
SHA-256 and ZIP CRC checks. Its miniz allocation callbacks cap concurrent
library allocation at 64 MiB before central-directory parsing. This is a
library allocation cap, not a bound on the application's complete process.
