# miniaudio

Vendored single-header audio library used by the macOS/Linux `Recorder` and `Player`.

- Version: v0.11.26 (2026-10-31)
- Upstream: https://github.com/mackron/miniaudio (tag `0.11.26`, file `miniaudio.h`)
- License: public domain or MIT-0 (see the license statement at the end of `miniaudio.h`)
- SHA256 of `miniaudio.h`: `6b376c7fbb1352ba1e0e432ab66069b335ea9405e45cb6c30b97ef0f3c9c3e0e`

Only device I/O is compiled (`MA_NO_DECODING`, `MA_NO_ENCODING`, `MA_NO_GENERATION`, `MA_NO_RESOURCE_MANAGER`,
`MA_NO_NODE_GRAPH`, `MA_NO_ENGINE` are set in `cmake/modules/audio.cmake`). The implementation is compiled once, in
`src/posix/recorder_miniaudio.cpp` (`MINIAUDIO_IMPLEMENTATION`).
