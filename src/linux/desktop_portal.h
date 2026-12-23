#pragma once
// Keyboard and scroll input on Wayland through the desktop's own RemoteDesktop portal
// (org.freedesktop.portal.RemoteDesktop). The desktop asks the user once to allow it. No external programs.
#include <string>

#include "posix/desktop.h"

namespace vc::desk::portal {

// "" on success, otherwise the message without the "Error: " prefix.
std::string key(const tools::uniximpl::Hotkey& h);
std::string type(const std::string& utf8, const StillOk& still_ok);
std::string scroll(const tools::uniximpl::ScrollSpec& s);

}  // namespace vc::desk::portal
