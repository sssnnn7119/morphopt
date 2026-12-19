# NPZ archive dependencies

This directory contains the standalone source copies for the NPZ archive code.
The main build reuses the static libraries provided by the TorchFEA tag in
[`cmake/Dependencies.cmake`](../cmake/Dependencies.cmake). The source distribution
excludes these duplicate copies.

| Library | Version | Purpose | License |
| --- | --- | --- | --- |
| libzip | 1.11.4 | Read and write ZIP entries in NumPy archives | [License](libzip/LICENSE) |
| zlib | 1.3.1 | Deflate compression and CRC checks | [License](zlib/LICENSE) |

When updating either library, refresh [NOTICE.txt](../NOTICE.txt) from both
license files for the executable and Python distributions.
