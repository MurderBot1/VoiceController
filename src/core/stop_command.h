#pragma once
// Recognises a spoken "stop" that should halt running conversations instead of going to the AI.
#include <cctype>
#include <string>

namespace vc::core {

// Lower case words without punctuation or a leading "please"/"okay".
inline std::string stop_words(const std::string& text) {
    std::string n;
    for (unsigned char c : text) {
        if (std::isalnum(c)) n += (char)std::tolower(c);
        else if (std::isspace(c) || c == ',' || c == '-') { if (!n.empty() && n.back() != ' ') n += ' '; }
    }
    while (!n.empty() && n.back() == ' ') n.pop_back();
    for (const char* prefix : {"please ", "okay ", "ok ", "hey "})
        if (n.rfind(prefix, 0) == 0) n.erase(0, std::string(prefix).size());
    if (n.size() > 7 && n.compare(n.size() - 7, 7, " please") == 0) n.erase(n.size() - 7);
    return n;
}

// "Stop everything" also ends a screen recording that a bare "stop" would leave running.
inline bool is_stop_everything(const std::string& text) {
    const std::string n = stop_words(text);
    return n == "stop everything" || n == "stop all" || n == "cancel everything";
}

// Only whole utterances match: "stop the music" or "cancel my meeting" are ordinary requests.
inline bool is_stop_command(const std::string& text) {
    const std::string n = stop_words(text);
    for (const char* s : {"stop", "stop stop", "stop it", "stop that", "stop now", "stop everything", "stop all", "stop talking",
                          "cancel", "cancel that", "cancel it", "cancel everything", "abort", "never mind", "nevermind"})
        if (n == s) return true;
    return false;
}

}  // namespace vc::core
