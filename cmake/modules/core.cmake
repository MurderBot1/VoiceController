# Portable core::Assistant + service adapters (see docs/agents/A04-core-refactor.md).
# Only added once the non-Windows speech, audio, provisioning and hotkey implementations exist (A02/A05/A06/A07/A08);
# until then the Unix build stays green without core/assistant.cpp.
set(_vc_core_ready FALSE)
if(EXISTS "${CMAKE_SOURCE_DIR}/src/posix/speech_engine_unix.cpp"
   AND EXISTS "${CMAKE_SOURCE_DIR}/src/posix/provision_unix.cpp"
   AND EXISTS "${CMAKE_SOURCE_DIR}/src/posix/gpu_detect_unix.cpp"
   AND EXISTS "${CMAKE_SOURCE_DIR}/src/posix/recorder_miniaudio.cpp"
   AND EXISTS "${CMAKE_SOURCE_DIR}/src/posix/player_miniaudio.cpp"
   AND (EXISTS "${CMAKE_SOURCE_DIR}/src/mac/hotkey_mac.mm" OR EXISTS "${CMAKE_SOURCE_DIR}/src/linux/hotkey_linux.cpp"))
    set(_vc_core_ready TRUE)
endif()
if(_vc_core_ready)
    list(APPEND VC_UNIX_SOURCES src/core/assistant.cpp src/core/services.cpp)
endif()
