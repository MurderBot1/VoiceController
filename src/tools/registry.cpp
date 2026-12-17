#include "tools/registry.h"

#include <algorithm>

namespace vc::tools {

void Registry::add(Tool t) {
    std::lock_guard<std::mutex> lk(*mu_);
    auto p = std::make_shared<Tool>(std::move(t));
    for (auto& e : tools_)
        if (e->name == p->name) { retired_.push_back(e); e = p; return; }
    tools_.push_back(std::move(p));
}

const Tool* Registry::find(const std::string& name) const {
    std::lock_guard<std::mutex> lk(*mu_);
    for (auto& t : tools_) if (t->name == name && (!t->available || t->available())) return t.get();
    return nullptr;
}

size_t Registry::size() const {
    std::lock_guard<std::mutex> lk(*mu_);
    return tools_.size();
}

std::vector<ToolInfo> Registry::list() const {
    std::lock_guard<std::mutex> lk(*mu_);
    std::vector<ToolInfo> out;
    for (auto& t : tools_) out.push_back({t->name, t->description, t->source, t->parameters, t->tier, !t->available || t->available()});
    return out;
}

std::vector<agent::ToolSpec> Registry::specs() const {
    std::vector<agent::ToolSpec> out;
    std::lock_guard<std::mutex> lk(*mu_);
    for (auto& t : tools_) if (!t->available || t->available()) out.push_back({t->name, t->description, t->parameters});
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
    std::lock_guard<std::mutex> lk(*mu_);
    size_t removed = 0;
    for (auto it = tools_.begin(); it != tools_.end();) {
        if ((*it)->source == source) { retired_.push_back(*it); it = tools_.erase(it); ++removed; }
        else ++it;
    }
    return removed;
}

}  // namespace vc::tools
