// macOS side of the file tools (tools/file_platform.h): the Trash, "open with the default app" and the clipboard, all
// through AppKit and Foundation.
#import <AppKit/AppKit.h>

#include "tools/file_platform.h"

namespace vc::tools::fileplatform {
namespace fs = std::filesystem;

namespace {

NSURL* url_of(const fs::path& p) {
    NSString* s = [[NSFileManager defaultManager] stringWithFileSystemRepresentation:p.c_str() length:p.native().size()];
    return s ? [NSURL fileURLWithPath:s] : nil;
}

}  // namespace

std::string recycle(const std::vector<fs::path>& paths) {
    @autoreleasepool {
        size_t done = 0;
        for (const auto& p : paths) {
            NSError* error = nil;
            NSURL* url = url_of(p);
            // Fails on volumes without a Trash; never deletes for good.
            if (!url || ![[NSFileManager defaultManager] trashItemAtURL:url resultingItemURL:nil error:&error]) {
                const char* why = error ? error.localizedDescription.UTF8String : "unreadable name";
                return "Error: " + p.string() + " cannot go to the Trash (" + (why ? why : "unknown error") +
                       "), so it was not deleted" +
                       (done ? "; " + std::to_string(done) + " item(s) before it were moved there" : std::string());
            }
            ++done;
        }
        return "Moved " + std::to_string(done) + " item(s) to the Trash";
    }
}

bool open_item(const fs::path& p) {
    @autoreleasepool {
        NSURL* url = url_of(p);
        return url && [[NSWorkspace sharedWorkspace] openURL:url];
    }
}

bool read_clipboard(std::string& text, std::string& error) {
    @autoreleasepool {
        NSPasteboard* board = [NSPasteboard generalPasteboard];
        if (!board) {
            error = "Error: could not read the clipboard";
            return false;
        }
        const char* s = [board stringForType:NSPasteboardTypeString].UTF8String;
        if (s) text = s;
        return true;
    }
}

bool write_clipboard(const std::string& text, std::string& error) {
    @autoreleasepool {
        NSString* s = [NSString stringWithUTF8String:text.c_str()];
        NSPasteboard* board = [NSPasteboard generalPasteboard];
        if (s && board) {
            [board clearContents];
            if ([board setString:s forType:NSPasteboardTypeString]) return true;
        }
        error = "Error: could not write the clipboard";
        return false;
    }
}

}  // namespace vc::tools::fileplatform
