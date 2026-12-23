#pragma once
// The few things the file tools (file_manage.cpp) need that differ per OS. Windows implements them in file_manage.cpp,
// macOS and Linux in src/posix, src/mac and src/linux.
#include <filesystem>
#include <string>
#include <vector>

namespace vc::tools::fileplatform {

#ifdef _WIN32
inline constexpr const char* kTrash = "Recycle Bin";
inline constexpr const char* kFileManager = "Explorer";
inline constexpr const char* kSystemWrite = "writing into Windows or Program Files is not allowed";
#else
inline constexpr const char* kTrash = "Trash";
inline constexpr const char* kFileManager = "the file manager";
inline constexpr const char* kSystemWrite = "writing into system folders is not allowed";
#endif

// Moves the items to the trash, never deleting anything permanently. Returns the text for the model.
std::string recycle(const std::vector<std::filesystem::path>& paths);
// Opens an existing file or folder with whatever the desktop uses for it. Returns false if it could not.
bool open_item(const std::filesystem::path& p);
// Whether open_item may run without asking: true for folders and documents, false for anything that runs.
bool opens_without_asking(const std::filesystem::path& p);

#ifndef _WIN32
// The text on the clipboard (empty if it holds none). Both return false with `error` set when it cannot be reached.
bool read_clipboard(std::string& text, std::string& error);
bool write_clipboard(const std::string& text, std::string& error);
#endif

}  // namespace vc::tools::fileplatform
