#include "app/secrets_file.h"

#include <fstream>
#include <nlohmann/json.hpp>

#include "util.h"

namespace vc::secrets::file {
using nlohmann::json;
namespace fs = std::filesystem;

fs::path store_path(const fs::path& dir) { return dir / "secrets.json"; }

namespace {
json load(const fs::path& dir) {
    std::string text;
    if (!read_text_file(store_path(dir), text)) return json::object();
    json j = json::parse(text, nullptr, false);
    return j.is_object() ? j : json::object();
}

bool save(const fs::path& dir, const json& j) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::path final_path = store_path(dir);
    fs::path tmp = final_path;
    tmp += ".tmp";
    {
        std::ofstream create(tmp, std::ios::binary | std::ios::trunc);  // create empty, restrict, then fill
        if (!create) return false;
    }
    // owner read/write only (a no-op subset on Windows, where the file lives in the per-user profile anyway)
    fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << j.dump(2);
        if (!f) return false;
    }
    fs::rename(tmp, final_path, ec);
    return !ec;
}
}  // namespace

bool set(const fs::path& dir, const std::string& provider, const std::string& key) {
    json j = load(dir);
    if (key.empty()) j.erase(provider);
    else j[provider] = key;
    return save(dir, j);
}

std::string get(const fs::path& dir, const std::string& provider) {
    json j = load(dir);
    auto it = j.find(provider);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

void remove(const fs::path& dir, const std::string& provider) {
    json j = load(dir);
    if (j.erase(provider)) save(dir, j);
}

}  // namespace vc::secrets::file
