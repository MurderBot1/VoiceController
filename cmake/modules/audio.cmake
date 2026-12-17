# Audio capture and playback for macOS/Linux (miniaudio, vendored single header in third_party/miniaudio/).
# Included automatically on non-Windows; appends to VC_UNIX_SOURCES / VC_UNIX_LIBS / VC_UNIX_DEFS.

list(APPEND VC_UNIX_SOURCES
    src/posix/recorder_miniaudio.cpp
    src/posix/player_miniaudio.cpp)

# Keep miniaudio to device I/O only: no decoders/encoders, no node graph/engine/generation/resource manager.
list(APPEND VC_UNIX_DEFS
    MA_NO_DECODING
    MA_NO_ENCODING
    MA_NO_WAV
    MA_NO_FLAC
    MA_NO_MP3
    MA_NO_GENERATION
    MA_NO_RESOURCE_MANAGER
    MA_NO_NODE_GRAPH
    MA_NO_ENGINE)

# On Linux the backends (PulseAudio/ALSA/JACK) are dlopen'd at runtime, so no audio dev packages are needed.
# On macOS the system frameworks are linked directly.
list(APPEND VC_UNIX_LIBS Threads::Threads ${CMAKE_DL_LIBS} m)
if(APPLE)
    list(APPEND VC_UNIX_LIBS
        "-framework CoreAudio"
        "-framework AudioToolbox"
        "-framework AudioUnit"
        "-framework CoreFoundation")
endif()
