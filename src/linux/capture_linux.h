#pragma once
// Pieces of the Linux capture backend: X11 (capture_linux.cpp), the XDG desktop portal for Wayland
// (capture_portal.cpp), the MP4 encoder (capture_encode.cpp).
#include <memory>
#include <string>

#include "posix/capture_backend.h"

namespace vc::capture::posix {

// What the speakers play: PulseAudio's (or PipeWire's) monitor of the default output. Null with `error` set.
std::unique_ptr<AudioStream> open_system_audio(std::string& error);

bool decode_png_file(const std::filesystem::path& p, Image& out);

// Wayland: the desktop asks the user (the first time, or every time) and hands over only what was agreed to.
bool portal_available(bool recording, std::string& error);
bool portal_screenshot(bool interactive, Image& out, std::string& error, const std::atomic<bool>* cancel);
Source portal_source(const Target& t, const SourceOptions& o);

// The XDG user directory `key` ("XDG_VIDEOS_DIR") from the text of user-dirs.dirs; empty if it is not set there.
std::string parse_user_dir(const std::string& config, const std::string& key, const std::string& home);

}  // namespace vc::capture::posix
