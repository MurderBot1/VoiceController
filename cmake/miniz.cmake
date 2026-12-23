# miniz (zip writing), from a pinned release. Its zlib-style names are off: libgit2 carries its own zlib.
FetchContent_Declare(miniz
    URL https://github.com/richgel999/miniz/releases/download/3.1.2/miniz-3.1.2.zip
    URL_HASH SHA256=f0446d863f9c19926ad9483c523fdc42e42b8d4a6a431d27e09d49c79a140d9a
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(miniz)
add_library(vc_miniz STATIC ${miniz_SOURCE_DIR}/miniz.c)
if(NOT WIN32)
    set_target_properties(vc_miniz PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)  # not the 90 libgit2 leaves in the cache
endif()
target_include_directories(vc_miniz SYSTEM PUBLIC ${miniz_SOURCE_DIR})
target_compile_definitions(vc_miniz PUBLIC MINIZ_NO_ZLIB_COMPATIBLE_NAMES PRIVATE _CRT_SECURE_NO_WARNINGS)
