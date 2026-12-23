# libarchive (reading 7z, rar, tar, zip, cab, iso, ...) with the compression libraries it needs, all from pinned release
# archives and linked statically. Every filter the app enables must be compiled in: libarchive otherwise runs a program
# such as "gzip -d" from the PATH. On Windows zlib is the copy bundled with libgit2, so there is only one in the exe;
# macOS and Linux use the system's.
FetchContent_Declare(libarchive
    URL https://github.com/libarchive/libarchive/releases/download/v3.8.12/libarchive-3.8.12.tar.gz
    URL_HASH SHA256=6f7a14d9988277aa115ef9b6c83a4aaae8e0ff0aa5861ed1e743dbd81f4d7454
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR do-not-add)  # these are all added below with EXCLUDE_FROM_ALL, so only what we link is built
FetchContent_Declare(bzip2
    URL https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz
    URL_HASH SHA256=ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR do-not-add)
FetchContent_Declare(xz
    URL https://github.com/tukaani-project/xz/releases/download/v5.8.5/xz-5.8.5.tar.gz
    URL_HASH SHA256=7393bd41ebac79c9817547f27b599a55db5574978f5902453f5a9e6665fec789
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR do-not-add)
FetchContent_Declare(zstd
    URL https://github.com/facebook/zstd/releases/download/v1.6.0/zstd-1.6.0.tar.gz
    URL_HASH SHA256=2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR do-not-add)
FetchContent_Declare(lz4
    URL https://github.com/lz4/lz4/releases/download/v1.11.1/lz4-1.11.1.tar.gz
    URL_HASH SHA256=683fed08a844ad012196381e40badf80c0bbe4962959761416d41c9e67d77ec7
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR do-not-add)

function(vc_add_libarchive)
    FetchContent_MakeAvailable(libarchive bzip2 xz zstd lz4)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
    set(CMAKE_WARN_DEPRECATED OFF)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)
    if(NOT WIN32)
        set(CMAKE_C_STANDARD 11)  # libgit2 leaves 90 in the cache, which hides types these libraries look for
        set(CMAKE_C_EXTENSIONS ON)
    endif()

    set(b ${bzip2_SOURCE_DIR})
    add_library(vc_bzip2 STATIC EXCLUDE_FROM_ALL ${b}/blocksort.c ${b}/huffman.c ${b}/crctable.c ${b}/randtable.c
        ${b}/compress.c ${b}/decompress.c ${b}/bzlib.c)
    target_include_directories(vc_bzip2 PUBLIC ${b})
    target_compile_definitions(vc_bzip2 PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_target_properties(vc_bzip2 PROPERTIES POSITION_INDEPENDENT_CODE ON)

    set(XZ_NLS OFF)  # translations of the command line tools, which are not built
    set(XZ_DOC OFF)
    add_subdirectory(${xz_SOURCE_DIR} ${xz_BINARY_DIR} EXCLUDE_FROM_ALL)
    set(ZSTD_BUILD_PROGRAMS OFF)
    set(ZSTD_BUILD_SHARED OFF)
    set(ZSTD_BUILD_STATIC ON)
    add_subdirectory(${zstd_SOURCE_DIR}/build/cmake ${zstd_BINARY_DIR} EXCLUDE_FROM_ALL)
    set(LZ4_BUILD_CLI OFF)
    set(LZ4_BUILD_LEGACY_LZ4C OFF)
    add_subdirectory(${lz4_SOURCE_DIR}/build/cmake ${lz4_BINARY_DIR} EXCLUDE_FROM_ALL)

    # Point libarchive's find modules at the targets above. Their link tests cannot run before those are built, so
    # the answers are given here.
    function(vc_preset name value)
        set(${name} "${value}" CACHE INTERNAL "")
    endfunction()
    if(WIN32)
        vc_preset(ZLIB_INCLUDE_DIR ${libgit2_SOURCE_DIR}/deps/zlib)
        vc_preset(ZLIB_LIBRARY vc_libgit2)
    else()
        find_package(ZLIB REQUIRED)
    endif()
    vc_preset(BZIP2_INCLUDE_DIR ${b})
    vc_preset(BZIP2_LIBRARIES vc_bzip2)
    vc_preset(BZIP2_NEED_PREFIX 1)
    vc_preset(LIBLZMA_INCLUDE_DIR ${xz_SOURCE_DIR}/src/liblzma/api)
    vc_preset(LIBLZMA_LIBRARY liblzma)
    vc_preset(LIBLZMA_HAS_AUTO_DECODER 1)
    vc_preset(LIBLZMA_HAS_EASY_ENCODER 1)
    vc_preset(LIBLZMA_HAS_LZMA_PRESET 1)
    vc_preset(ZSTD_INCLUDE_DIR ${zstd_SOURCE_DIR}/lib)
    vc_preset(ZSTD_LIBRARY libzstd_static)
    vc_preset(HAVE_LIBZSTD 1)
    vc_preset(HAVE_ZSTD_compressStream 1)
    vc_preset(HAVE_ZSTD_minCLevel 1)
    vc_preset(LZ4_INCLUDE_DIR ${lz4_SOURCE_DIR}/lib)
    vc_preset(LZ4_LIBRARY lz4_static)

    foreach(off TEST INSTALL TAR CPIO CAT UNZIP WERROR ACL XATTR ICONV LIBXML2 EXPAT PCREPOSIX PCRE2POSIX LIBB2 OPENSSL
            NETTLE MBEDTLS LZO)
        set(ENABLE_${off} OFF)
    endforeach()
    if(NOT WIN32)
        set(ENABLE_ICONV ON)  # part of the C library (Linux) or the system (macOS): old zip names are CP437
        if(NOT APPLE)
            set(ENABLE_OPENSSL ON)  # AES-encrypted zips; Windows and macOS have this built in
        endif()
    endif()
    add_subdirectory(${libarchive_SOURCE_DIR} ${libarchive_BINARY_DIR} EXCLUDE_FROM_ALL)
    add_library(vc_libarchive INTERFACE)
    target_link_libraries(vc_libarchive INTERFACE archive_static)
    target_include_directories(vc_libarchive SYSTEM INTERFACE ${libarchive_SOURCE_DIR}/libarchive)
    target_compile_definitions(vc_libarchive INTERFACE LIBARCHIVE_STATIC)
endfunction()
vc_add_libarchive()
