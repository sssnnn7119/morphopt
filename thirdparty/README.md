# Native dependencies

MorphOpt uses the source copies below for NPZ archives, JSON documents and the terminal interface.
The source distribution includes this directory.

| Library | Version | Purpose | License |
| --- | --- | --- | --- |
| [FTXUI](https://github.com/ArthurSonzogni/FTXUI/tree/v6.1.9) | 6.1.9 | Terminal widgets and input | [MIT](../NOTICE.txt) |
| libzip | 1.11.4 | Read and write ZIP entries in NumPy archives | [License](libzip/LICENSE) |
| zlib | 1.3.1 | Deflate compression and CRC checks | [License](zlib/LICENSE) |
| nlohmann/json | 3.12.0 | Read and write JSON documents | [License](nlohmann/LICENSE.MIT) |

When updating a library, refresh [NOTICE.txt](../NOTICE.txt) from the
license files for the executable and Python distributions.
