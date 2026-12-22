// macOS/Linux Typist: types through the platform's type_text tool. Password detection exists on macOS only.
#include <nlohmann/json.hpp>

#include "dictation/dictation.h"
#include "tools/registry.h"

#ifdef __APPLE__
#include "mac/typist_mac.h"
#endif

namespace vc::dictation {
namespace {

class UnixTypist : public Typist {
public:
    explicit UnixTypist(tools::Registry& r) : registry_(r) {}
    std::uint64_t focus_id() override { return 0; }  // no portable way to ask

    bool focus_is_password() override {
#ifdef __APPLE__
        return mac_focus_is_password();
#else
        return false;
#endif
    }

    bool type(const std::string& utf8, std::string* error) override {
        const tools::Tool* tool = registry_.find("type_text");
        std::string result = "Error: typing is not available";
        if (tool) result = tool->run(nlohmann::json{{"text", utf8}});
        if (result.rfind("Error", 0) != 0) return true;
        if (error) *error = result;
        return false;
    }

private:
    tools::Registry& registry_;
};

}  // namespace

std::unique_ptr<Typist> make_typist(tools::Registry& registry) { return std::make_unique<UnixTypist>(registry); }

}  // namespace vc::dictation
