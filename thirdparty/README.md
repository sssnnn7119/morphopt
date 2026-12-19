# NPZ archive dependencies

MorphOpt builds these C sources as static libraries. The source subsets come
from TorchFEA's vendored dependencies. The CMake files use a local
`morphopt_zlib` target so the archive code builds entirely from this directory.

| Library | Version | Purpose | License |
| --- | --- | --- | --- |
| libzip | 1.11.4 | Read and write ZIP entries in NumPy archives | [License](libzip/LICENSE) |
| zlib | 1.3.1 | Deflate compression and CRC checks | [License](zlib/LICENSE) |

When updating either library, refresh [NOTICE.txt](../NOTICE.txt) from both
license files for the executable and Python distributions.
