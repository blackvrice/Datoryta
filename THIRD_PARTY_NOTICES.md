# Third-Party Notices

Datoryta 0.1.0 contains **no third-party source code** in its library or CLI. It links against these SDKs, distributed
as separate packages and pinned by version and SHA-256 in `datoryta.lock.json`:

| SDK | Version | License | Used for |
|---|---|---|---|
| Axiontela | 0.3.0 | MIT | UUID, UTF-8, SHA-256, error interop |
| Compressoryta | 0.1.0 | MIT | CRC-32C, LZ4, Zstandard |
| Archivoryta | 0.1.0 | MIT | backup packages (optional) |
| Serivexa | 0.2.0 | MIT | CLI JSON; required by Archivoryta's package configuration |

Compressoryta 0.1.0 compiles the libraries below into its own library. Any binary that links Datoryta (including the
packaged `datoryta` CLI) therefore contains them too, and their notices must be reproduced. The license texts are in
`licenses/Compressoryta/` of the Datoryta binary package:

| Library | Version | Upstream | License |
|---|---|---|---|
| LZ4 | 1.11.1 | https://github.com/lz4/lz4 | BSD-2-Clause |
| Zstandard | 1.6.0 | https://github.com/facebook/zstd | BSD-3-Clause (used under BSD-3-Clause) |
| zlib | 1.4 | https://github.com/madler/zlib | Zlib |
| xxHash | 0.8.4 | https://github.com/Cyan4973/xxHash | BSD-2-Clause |

Test-only, not part of any binary package:

| Library | License | Location |
|---|---|---|
| doctest | MIT | `tests/third_party/doctest/` |
