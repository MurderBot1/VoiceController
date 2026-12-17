# macOS global push-to-talk: CGEventTap listener + Accessibility / Input Monitoring permission helper.
# Included automatically by CMakeLists.txt on non-Windows; guarded so Linux builds ignore it.
if(APPLE AND NOT WIN32)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
    set(CMAKE_OBJCXX_EXTENSIONS OFF)

    list(APPEND VC_UNIX_SOURCES
        src/mac/hotkey_mac.mm
        src/mac/permissions_mac.mm)

    find_library(VC_FRAMEWORK_APPLICATION_SERVICES ApplicationServices REQUIRED)
    find_library(VC_FRAMEWORK_CORE_GRAPHICS CoreGraphics REQUIRED)
    find_library(VC_FRAMEWORK_CORE_FOUNDATION CoreFoundation REQUIRED)
    list(APPEND VC_UNIX_LIBS
        ${VC_FRAMEWORK_APPLICATION_SERVICES}
        ${VC_FRAMEWORK_CORE_GRAPHICS}
        ${VC_FRAMEWORK_CORE_FOUNDATION})
    list(APPEND VC_UNIX_DEFS VC_HAS_HOTKEY_MAC=1)
endif()
