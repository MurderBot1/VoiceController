#include "app/secrets.h"

#include <windows.h>
#include <wincred.h>

#include "util.h"

namespace vc::secrets {
namespace {
std::wstring target(const std::string& p) { return L"VoiceController/" + widen(p); }
}

bool set_key(const std::string& provider, const std::string& key) {
    if (key.empty()) { remove_key(provider); return true; }
    std::wstring t = target(provider);
    CREDENTIALW c{};
    c.Type = CRED_TYPE_GENERIC;
    c.TargetName = t.data();
    c.CredentialBlobSize = (DWORD)key.size();
    c.CredentialBlob = (LPBYTE)key.data();
    c.Persist = CRED_PERSIST_LOCAL_MACHINE;
    wchar_t user[] = L"api-key";
    c.UserName = user;
    return CredWriteW(&c, 0) != FALSE;
}

std::string get_key(const std::string& provider) {
    PCREDENTIALW c = nullptr;
    if (!CredReadW(target(provider).c_str(), CRED_TYPE_GENERIC, 0, &c)) return {};
    std::string k(reinterpret_cast<const char*>(c->CredentialBlob), c->CredentialBlobSize);
    CredFree(c);
    return k;
}

bool has_key(const std::string& provider) { return !get_key(provider).empty(); }
void remove_key(const std::string& provider) { CredDeleteW(target(provider).c_str(), CRED_TYPE_GENERIC, 0); }

}  // namespace vc::secrets
