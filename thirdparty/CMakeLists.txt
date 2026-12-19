# Build the native dependencies as position-independent static libraries.
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
add_subdirectory(zlib)

# NPZ files use the ZIP store and deflate methods.
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
foreach(option IN ITEMS ENABLE_COMMONCRYPTO ENABLE_GNUTLS ENABLE_MBEDTLS ENABLE_OPENSSL
                        ENABLE_WINDOWS_CRYPTO ENABLE_BZIP2 ENABLE_LZMA ENABLE_ZSTD
                        BUILD_TOOLS BUILD_REGRESS BUILD_OSSFUZZ BUILD_EXAMPLES BUILD_DOC LIBZIP_DO_INSTALL)
    set(${option} OFF)
endforeach()
add_subdirectory(libzip)
