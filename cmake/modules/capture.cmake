# Screenshots, screen recording and screen reading on macOS/Linux (src/posix/capture_unix.cpp).
# macOS uses ScreenCaptureKit, AVFoundation and Vision. Linux has no system encoder or OCR to rely on, so they are
# compiled into the app from the pinned sources below (see THIRD_PARTY_NOTICES.md).

list(APPEND VC_UNIX_SOURCES
    src/posix/capture_unix.cpp
    src/tools/screen_text.cpp)

# Headless tests (encoders, OCR, target choice; screenshots and recording on an Xvfb display).
function(_vc_capture_define_tests)
    if(TARGET vc_unix_platform AND NOT TARGET vc_capture_tests)
        add_executable(vc_capture_tests tests/test_main.cpp tests/unix/test_capture.cpp)
        target_link_libraries(vc_capture_tests PRIVATE vc_unix_platform)
        target_include_directories(vc_capture_tests PRIVATE tests)
        add_test(NAME vc_capture_tests COMMAND vc_capture_tests)
        set_tests_properties(vc_capture_tests PROPERTIES TIMEOUT 300)
    endif()
endfunction()
cmake_language(DEFER CALL _vc_capture_define_tests)

if(APPLE)
    enable_language(OBJCXX)
    list(APPEND VC_UNIX_SOURCES src/mac/capture_mac.mm)
    set_source_files_properties(src/mac/capture_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    list(APPEND VC_UNIX_LIBS
        "-weak_framework ScreenCaptureKit" "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo"
        "-framework Vision" "-framework ImageIO" "-framework CoreGraphics" "-framework AppKit" "-framework Foundation")
    return()
endif()

include(FetchContent)

# ---- single headers: H.264 encoder, MP4 container (both CC0), PNG/JPEG (public domain / MIT) -------------------------
set(_vc_cap_inc "${CMAKE_BINARY_DIR}/generated/third_party")
function(_vc_cap_header name url hash)
    if(NOT EXISTS "${_vc_cap_inc}/${name}")
        file(DOWNLOAD "${url}" "${_vc_cap_inc}/${name}.tmp" EXPECTED_HASH SHA256=${hash} TLS_VERIFY ON)
        file(RENAME "${_vc_cap_inc}/${name}.tmp" "${_vc_cap_inc}/${name}")
    endif()
endfunction()
set(_vc_raw https://raw.githubusercontent.com)
set(_vc_stb ${_vc_raw}/nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7)
_vc_cap_header(minih264e.h ${_vc_raw}/lieff/minih264/5d2b0058143ae225a7eb9664bba1f7324ab4a098/minih264e.h
    2e1741fd7eebd067d44410d089f7616f7283766fe79304d202a6ee94a4f7d365)
_vc_cap_header(minimp4.h ${_vc_raw}/lieff/minimp4/06f20cb7a5bb6efd3899eb7e1ff920782cb98392/minimp4.h
    e627cd11f72760bfe68f80a2c314afb3014496464c30a72e40db731f8f388691)
_vc_cap_header(stb_image.h ${_vc_stb}/stb_image.h dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020)
_vc_cap_header(stb_image_write.h ${_vc_stb}/stb_image_write.h 5d89edc8bffd848f3e138b2a1dbec67aadbed591894bde16ade7c83dc233af9b)
_vc_cap_header(eng.traineddata ${_vc_raw}/tesseract-ocr/tessdata_fast/87416418657359cb625c412a48b6e1d6d41c29bd/eng.traineddata
    7d4322bd2a7749724879683fc3912cb542f19906c83bcc1a52132556427170b2)

# ---- sources built here: AAC encoder (Apache 2.0), Leptonica (BSD), Tesseract (Apache 2.0) ---------------------------
# Their own build files are not used (SOURCE_SUBDIR names a folder that does not exist).
FetchContent_Declare(vc_voaac
    URL https://github.com/mstorsjo/vo-aacenc/archive/a277487e051e92e99a532294eed3c673f4d879f2.tar.gz
    URL_HASH SHA256=e67b2461d63d47de8e3b2be23bb151c29017e0b5939ef9eca0a32e249e6a3b96
    SOURCE_SUBDIR vc-none)
FetchContent_Declare(vc_leptonica
    URL https://github.com/DanBloomberg/leptonica/releases/download/1.87.0/leptonica-1.87.0.tar.gz
    URL_HASH SHA256=c73363397f96eb1295602bf44d708a994ad42046c791bf03ea0505d829bdb6a7
    SOURCE_SUBDIR vc-none)
FetchContent_Declare(vc_tesseract
    URL https://github.com/tesseract-ocr/tesseract/archive/refs/tags/5.5.0.tar.gz
    URL_HASH SHA256=f2fb34ca035b6d087a42875a35a7a5c4155fa9979c6132365b1e5a28ebc3fc11
    SOURCE_SUBDIR vc-none)
FetchContent_MakeAvailable(vc_voaac vc_leptonica vc_tesseract)

set(_vo ${vc_voaac_SOURCE_DIR})
set(_vo_src "")
foreach(_f aac_rom aacenc aacenc_core adj_thr band_nrg bit_cnt bitbuffer bitenc block_switch channel_map dyn_bits grp_data
        interface line_pe memalign ms_stereo pre_echo_control psy_configuration psy_main qc_main quantize sf_estim
        spreading stat_bits tns transform)
    list(APPEND _vo_src ${_vo}/aacenc/src/${_f}.c)
endforeach()
add_library(vc_voaacenc STATIC ${_vo_src} ${_vo}/common/cmnMemory.c ${_vo}/aacenc/basic_op/basicop2.c
    ${_vo}/aacenc/basic_op/oper_32b.c)
target_include_directories(vc_voaacenc
    PUBLIC ${_vo}/common/include
    PRIVATE ${_vo}/aacenc/inc ${_vo}/aacenc/basic_op)
target_compile_options(vc_voaacenc PRIVATE -w)
target_compile_definitions(vc_voaacenc PRIVATE __unused=)
set_target_properties(vc_voaacenc PROPERTIES C_STANDARD 99 C_EXTENSIONS ON)

set(_lept ${vc_leptonica_SOURCE_DIR}/src)
set(_lept_gen "${CMAKE_BINARY_DIR}/generated/leptonica")
# No image file libraries: pictures are handed over in memory.
file(WRITE "${_lept_gen}/config_auto.h.in" "#define HAVE_LIBJPEG 0\n#define HAVE_LIBTIFF 0\n#define HAVE_LIBPNG 0\n#define HAVE_LIBZ 0\n#define HAVE_LIBGIF 0\n#define HAVE_LIBUNGIF 0\n#define HAVE_LIBWEBP 0\n#define HAVE_LIBWEBP_ANIM 0\n#define HAVE_LIBJP2K 0\n#define HAVE_FMEMOPEN 1\n")
configure_file("${_lept_gen}/config_auto.h.in" "${_lept_gen}/config_auto.h" COPYONLY)
file(WRITE "${_lept_gen}/endianness.h.in" "#if !defined(L_LITTLE_ENDIAN) && !defined(L_BIG_ENDIAN)\n#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__\n#define L_BIG_ENDIAN\n#else\n#define L_LITTLE_ENDIAN\n#endif\n#endif\n")
configure_file("${_lept_gen}/endianness.h.in" "${_lept_gen}/endianness.h" COPYONLY)
file(GLOB _lept_src ${_lept}/*.c)
add_library(vc_leptonica STATIC ${_lept_src})
target_include_directories(vc_leptonica PUBLIC ${_lept} ${_lept_gen})
target_compile_definitions(vc_leptonica PRIVATE HAVE_CONFIG_H)
target_compile_options(vc_leptonica PRIVATE -w)
set_target_properties(vc_leptonica PROPERTIES C_STANDARD 99 C_EXTENSIONS ON)

set(_tess ${vc_tesseract_SOURCE_DIR})
set(_tess_gen "${CMAKE_BINARY_DIR}/generated/tesseract-gen")
set(GENERIC_MAJOR_VERSION 5)
set(GENERIC_MINOR_VERSION 5)
set(GENERIC_MICRO_VERSION 0)
set(PACKAGE_VERSION 5.5.0)
configure_file(${_tess}/include/tesseract/version.h.in ${_tess_gen}/tesseract/version.h @ONLY)
set(_tess_src "")
foreach(_d api ccmain ccstruct ccutil classify cutil dict lstm textord viterbi wordrec)
    file(GLOB _g ${_tess}/src/${_d}/*.cpp)
    list(APPEND _tess_src ${_g})
endforeach()
set(_arch ${_tess}/src/arch)
list(APPEND _tess_src ${_arch}/dotproduct.cpp ${_arch}/simddetect.cpp ${_arch}/intsimdmatrix.cpp)
set(_tess_defs GRAPHICS_DISABLED FAST_FLOAT)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    # Chosen at run time by simddetect, so the app still runs on processors without them.
    list(APPEND _tess_defs HAVE_SSE4_1 HAVE_AVX HAVE_AVX2 HAVE_FMA)
    list(APPEND _tess_src ${_arch}/dotproductsse.cpp ${_arch}/intsimdmatrixsse.cpp ${_arch}/dotproductavx.cpp
        ${_arch}/intsimdmatrixavx2.cpp ${_arch}/dotproductfma.cpp)
    set_source_files_properties(${_arch}/dotproductsse.cpp ${_arch}/intsimdmatrixsse.cpp PROPERTIES COMPILE_OPTIONS "-msse4.1")
    set_source_files_properties(${_arch}/dotproductavx.cpp PROPERTIES COMPILE_OPTIONS "-mavx")
    set_source_files_properties(${_arch}/intsimdmatrixavx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2")
    set_source_files_properties(${_arch}/dotproductfma.cpp PROPERTIES COMPILE_OPTIONS "-mfma")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    list(APPEND _tess_defs HAVE_NEON)
    list(APPEND _tess_src ${_arch}/dotproductneon.cpp ${_arch}/intsimdmatrixneon.cpp)
endif()
add_library(vc_tesseract STATIC ${_tess_src})
target_include_directories(vc_tesseract
    PUBLIC ${_tess}/include ${_tess_gen}
    PRIVATE ${_tess}/src/arch ${_tess}/src/ccmain ${_tess}/src/ccstruct ${_tess}/src/ccutil ${_tess}/src/classify
            ${_tess}/src/cutil ${_tess}/src/dict ${_tess}/src/lstm ${_tess}/src/textord ${_tess}/src/viterbi
            ${_tess}/src/wordrec ${_tess}/src/viewer ${_tess}/src/api)
target_compile_definitions(vc_tesseract PRIVATE ${_tess_defs})
# Optimised also in Debug builds: unoptimised recognition takes minutes.
target_compile_options(vc_tesseract PRIVATE -w -O2)
target_link_libraries(vc_tesseract PUBLIC vc_leptonica Threads::Threads)

# ---- the Linux sources and system libraries ----------------------------------------------------------------------------
list(APPEND VC_UNIX_SOURCES
    src/linux/capture_linux.cpp
    src/linux/capture_encode.cpp
    src/linux/capture_portal.cpp
    src/linux/capture_ocr.cpp)
set_source_files_properties(src/linux/capture_ocr.cpp PROPERTIES
    COMPILE_DEFINITIONS "VC_ENG_TRAINEDDATA=\"${_vc_cap_inc}/eng.traineddata\""
    OBJECT_DEPENDS "${_vc_cap_inc}/eng.traineddata")
set(_vc_cap_c src/linux/capture_h264.c src/linux/capture_mp4.c src/linux/capture_stb.c)
list(APPEND VC_UNIX_SOURCES ${_vc_cap_c})
set_source_files_properties(src/linux/capture_encode.cpp PROPERTIES INCLUDE_DIRECTORIES "${_vc_cap_inc}")
set_source_files_properties(${_vc_cap_c} PROPERTIES INCLUDE_DIRECTORIES "${_vc_cap_inc}" COMPILE_OPTIONS "-w;-std=gnu11;-O2")
list(APPEND VC_UNIX_LIBS vc_voaacenc vc_tesseract ${CMAKE_DL_LIBS})

find_package(X11 QUIET)
if(X11_FOUND)
    list(APPEND VC_UNIX_DEFS VC_HAVE_X11)
    list(APPEND VC_UNIX_LIBS ${X11_LIBRARIES})
    if(X11_XShm_FOUND AND X11_Xext_LIB)
        list(APPEND VC_UNIX_DEFS VC_HAVE_XSHM)
        list(APPEND VC_UNIX_LIBS ${X11_Xext_LIB})
    endif()
endif()

# Wayland recording needs only PipeWire's headers here; the library itself is loaded from the system at run time.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(VC_PIPEWIRE QUIET libpipewire-0.3)
    # Older GLib keeps gio/gunixfdlist.h (the portal hands over a file descriptor) in a separate include folder.
    pkg_check_modules(VC_GIO_UNIX QUIET gio-unix-2.0)
    foreach(_dir ${VC_GIO_UNIX_INCLUDE_DIRS})
        # Only that folder: the list can name /usr/include itself, which breaks the C++ headers when added again.
        if(_dir MATCHES "gio-unix-2\\.0$")
            set_property(SOURCE src/linux/capture_portal.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${_dir}")
        endif()
    endforeach()
endif()
if(VC_PIPEWIRE_FOUND)
    list(APPEND VC_UNIX_DEFS VC_HAVE_PIPEWIRE)
    set_property(SOURCE src/linux/capture_portal.cpp APPEND PROPERTY INCLUDE_DIRECTORIES ${VC_PIPEWIRE_INCLUDE_DIRS})
else()
    message(STATUS "libpipewire-0.3 headers not found: screen recording on Wayland is left out")
endif()
