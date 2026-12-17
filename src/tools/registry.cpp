#include "tools/registry.h"

#include <algorithm>

namespace vc::tools {

void Registry::add(Tool t) {
    for (auto& e : tools_)
        if (e.name == t.name) { e = std::move(t); return; }
    tools_.push_back(std::move(t));
}

const Tool* Registry::find(const std::string& name) const {
    for (auto& t : tools_) if (t.name == name && (!t.available || t.available())) return &t;
    return nullptr;
}

std::vector<agent::ToolSpec> Registry::specs() const {
    std::vector<agent::ToolSpec> out;
    for (auto& t : tools_) if (!t.available || t.available()) out.push_back({t.name, t.description, t.parameters});
    return out;
}

json schema_object(const json& properties, const std::vector<std::string>& required) {
    json s = {{"type", "object"}, {"properties", properties.is_null() ? json::object() : properties}};
    if (!required.empty()) s["required"] = required;
    return s;
}
json prop_string(const std::string& d) { return {{"type", "string"}, {"description", d}}; }
json prop_int(const std::string& d) { return {{"type", "integer"}, {"description", d}}; }
json prop_enum(const std::string& d, const std::vector<std::string>& v) { return {{"type", "string"}, {"description", d}, {"enum", v}}; }

std::string summarize_call(const std::string& name, const json& args) {
    std::string s = name + "(";
    bool first = true;
    if (args.is_object())
        for (auto it = args.begin(); it != args.end(); ++it) {
            if (!first) s += ", ";
            first = false;
            std::string v = it.value().is_string() ? "'" + it.value().get<std::string>() + "'" : it.value().dump();
            if (v.size() > 48) v = v.substr(0, 45) + "...";
            s += it.key() + "=" + v;
        }
    return s + ")";
}

size_t Registry::remove_source(const std::string& source) {
    size_t before = tools_.size();
    tools_.erase(std::remove_if(tools_.begin(), tools_.end(), [&](const Tool& t) { return t.source == source; }), tools_.end());
    return before - tools_.size();
}

}  // namespace vc::tools
