# libgit2, built from a pinned source archive and linked statically, so the developer tools need no installed git.
# Network: HTTPS only (WinHTTP on Windows, SecureTransport on macOS, the system's OpenSSL loaded at run time on Linux).
# No SSH: libgit2 could only offer it through another library or by launching the ssh program.
FetchContent_Declare(libgit2
    URL https://github.com/libgit2/libgit2/archive/refs/tags/v1.9.8.tar.gz
    URL_HASH SHA256=392a850a06ae1810364c0bbdf0c7c25c969a0b9191455a44c256b8c65d4fa4ff
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR do-not-add)  # added below with EXCLUDE_FROM_ALL, so only what we link is built

function(vc_add_libgit2)
    FetchContent_MakeAvailable(libgit2)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)  # its option() calls keep the values below
    set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)  # CMAKE_MSVC_RUNTIME_LIBRARY applies
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTS OFF)
    set(BUILD_CLI OFF)
    set(STATIC_CRT ON)
    set(USE_SSH OFF)
    set(USE_NTLMCLIENT OFF)
    set(USE_GSSAPI OFF)
    set(REGEX_BACKEND builtin)
    set(USE_HTTP_PARSER builtin)
    if(WIN32)
        set(USE_HTTPS WinHTTP)
        set(USE_BUNDLED_ZLIB ON)
    elseif(APPLE)
        set(USE_HTTPS SecureTransport)
    else()
        set(USE_HTTPS OpenSSL-Dynamic)
    endif()
    add_subdirectory(${libgit2_SOURCE_DIR} ${libgit2_BINARY_DIR} EXCLUDE_FROM_ALL)
    add_library(vc_libgit2 INTERFACE)
    target_link_libraries(vc_libgit2 INTERFACE libgit2package)
    target_include_directories(vc_libgit2 SYSTEM INTERFACE ${libgit2_SOURCE_DIR}/include)
endfunction()
vc_add_libgit2()
