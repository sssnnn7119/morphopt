add_library(morphopt_zlib STATIC
    adler32.c compress.c crc32.c deflate.c gzclose.c gzlib.c gzread.c gzwrite.c
    infback.c inffast.c inflate.c inftrees.c trees.c uncompr.c zutil.c
)
target_include_directories(morphopt_zlib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
if(UNIX)
    target_compile_definitions(morphopt_zlib PRIVATE HAVE_UNISTD_H)
endif()
