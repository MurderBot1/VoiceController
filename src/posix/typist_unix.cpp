// macOS/Linux Typist: types through the platform's type_text tool; line breaks are Shift+Enter (as on Windows, so a
// dictated new line does not send a chat message). Password detection exists on macOS only.
#include <nlohmann/json.hpp>

#include "dictation/dictation.h"
#include "posix/foreground.h"
#include "tools/registry.h"

#ifdef __APPLE__
#include "mac/typist_mac.h"
#endif

namespace vc::dictation {
namespace {

constexpr size_t kChunk = 1500;  // type_text takes at most 2000 characters

class UnixTypist : public Typist {
public:
    explicit UnixTypist(tools::Registry& r) : registry_(r) {}
    std::uint64_t focus_id() override { return platform::foreground_window().window; }

    bool focus_is_password() override {
#ifdef __APPLE__
        return mac_focus_is_password();
#else
        return false;
#endif
    }

    bool type(const std::string& utf8, std::string* error) override {
        size_t start = 0;
        while (start <= utf8.size()) {
            size_t end = utf8.find('\n', start);
            const bool more = end != std::string::npos;
            if (!more) end = utf8.size();
            while (start < end) {
                size_t stop = std::min(end, start + kChunk);
                while (stop < end && stop > start && (static_cast<unsigned char>(utf8[stop]) & 0xC0) == 0x80) --stop;
                if (!call("type_text", "text", utf8.substr(start, stop - start), error)) return false;
                start = stop;
            }
            if (!more) break;
            if (!call("press_hotkey", "keys", "shift+enter", error)) return false;
            start = end + 1;
        }
        return true;
    }

private:
    bool call(const char* name, const char* arg, const std::string& value, std::string* error) {
        const tools::Tool* tool = registry_.find(name);
        std::string result = "Error: typing is not available";
        if (tool) result = tool->run(nlohmann::json{{arg, value}});
        if (result.rfind("Error", 0) != 0) return true;
        if (error) *error = result;
        return false;
    }

    tools::Registry& registry_;
};

}  // namespace

std::unique_ptr<Typist> make_typist(tools::Registry& registry) { return std::make_unique<UnixTypist>(registry); }

}  // namespace vc::dictation
