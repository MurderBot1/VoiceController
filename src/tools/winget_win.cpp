#include "tools/winget_win.h"

#include <windows.h>
#include <objbase.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Microsoft.Management.Deployment.h>  // generated at build time (cmake/winget.cmake)

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>
#include <vector>

#include "util.h"

namespace vc::winget {
namespace {
namespace wm = winrt::Microsoft::Management::Deployment;
using Clock = std::chrono::steady_clock;

// The classes of the out-of-process server, as published in the winget-cli samples.
constexpr GUID kPackageManager{0xC53A4F16, 0x787E, 0x42A4, {0xB3, 0x04, 0x29, 0xEF, 0xFB, 0x4B, 0xF5, 0x97}};
constexpr GUID kFindOptions{0x572DED96, 0x9C60, 0x4526, {0x8F, 0x92, 0xEE, 0x7D, 0x91, 0xD3, 0x8C, 0x1A}};
constexpr GUID kCompositeOptions{0x526534B8, 0x7E46, 0x47C8, {0x84, 0x16, 0xB1, 0x68, 0x5C, 0x32, 0x7D, 0x37}};
constexpr GUID kInstallOptions{0x1095F097, 0xEB96, 0x453B, {0xB4, 0xE6, 0x16, 0x13, 0x63, 0x7F, 0x3B, 0x14}};
constexpr GUID kMatchFilter{0xD02C9DAF, 0x99DC, 0x429C, {0xB5, 0x03, 0x4E, 0x50, 0x4E, 0x4A, 0xB0, 0x00}};

template <class T>
T make(const GUID& clsid) {
    return winrt::create_instance<T>(winrt::guid(clsid), CLSCTX_ALL);
}

// An answer that ends the call early.
struct Failure {
    std::string text;
};

struct Session {
    const std::atomic<bool>* cancel;
    Clock::time_point deadline;
    wm::PackageManager manager{nullptr};

    // Waits for an operation, giving up (and cancelling it) on Stop or after the time limit.
    template <class Op>
    auto wait(const Op& op) const {
        // Polled: wait_for may only be called once on an operation.
        while (op.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            const bool stop = cancel && cancel->load();
            if (stop || Clock::now() > deadline) {
                op.Cancel();
                throw Failure{stop ? "Error: stopped" : "Error: WinGet did not finish in time"};
            }
        }
        return op.GetResults();
    }

    // All the configured sources, searched together with what is installed.
    wm::PackageCatalog connect(wm::CompositeSearchBehavior behavior) const {
        auto options = make<wm::CreateCompositePackageCatalogOptions>(kCompositeOptions);
        for (auto const& source : manager.GetPackageCatalogs()) {
            if (source.Info().Explicit()) continue;
            source.AcceptSourceAgreements(true);
            options.Catalogs().Append(source);
        }
        options.CompositeSearchBehavior(behavior);
        auto reference = manager.CreateCompositePackageCatalog(options);
        auto result = wait(reference.ConnectAsync());
        if (result.Status() != wm::ConnectResultStatus::Ok) throw Failure{"Error: WinGet could not open its package sources"};
        return result.PackageCatalog();
    }

    std::vector<wm::CatalogPackage> find(const wm::PackageCatalog& catalog, const wm::FindPackagesOptions& options) const {
        auto result = wait(catalog.FindPackagesAsync(options));
        if (result.Status() != wm::FindPackagesResultStatus::Ok) throw Failure{"Error: the WinGet search failed"};
        std::vector<wm::CatalogPackage> out;
        for (auto const& m : result.Matches()) out.push_back(m.CatalogPackage());
        return out;
    }
};

wm::FindPackagesOptions match(wm::PackageMatchField field, wm::PackageFieldMatchOption how, const std::string& value) {
    auto options = make<wm::FindPackagesOptions>(kFindOptions);
    auto filter = make<wm::PackageMatchFilter>(kMatchFilter);
    filter.Field(field);
    filter.Option(how);
    filter.Value(widen(value));
    options.Selectors().Append(filter);
    return options;
}

std::string text_of(const winrt::hstring& s) { return narrow(std::wstring(s)); }
std::string hex(winrt::hresult hr) {
    char b[16];
    std::snprintf(b, sizeof(b), "0x%08X", static_cast<unsigned>(hr.value));
    return b;
}

std::string name_and_id(const wm::CatalogPackage& p) { return text_of(p.Name()) + "  [" + text_of(p.Id()) + "]"; }

std::string available_version(const wm::CatalogPackage& p) {
    auto v = p.DefaultInstallVersion();
    return v ? text_of(v.Version()) : std::string("unknown");
}
std::string installed_version(const wm::CatalogPackage& p) {
    auto v = p.InstalledVersion();
    return v ? text_of(v.Version()) : std::string();
}

std::vector<wm::CatalogPackage> updatable(const Session& s) {
    auto catalog = s.connect(wm::CompositeSearchBehavior::LocalCatalogs);  // what is installed
    std::vector<wm::CatalogPackage> out;
    for (auto& p : s.find(catalog, make<wm::FindPackagesOptions>(kFindOptions)))
        if (p.IsUpdateAvailable()) out.push_back(p);
    return out;
}

std::string run_install(const Session& s, const wm::CatalogPackage& package, bool upgrade) {
    auto options = make<wm::InstallOptions>(kInstallOptions);
    options.PackageInstallMode(wm::PackageInstallMode::Silent);
    options.AcceptPackageAgreements(true);
    const std::string what = name_and_id(package);
    auto result = s.wait(upgrade ? s.manager.UpgradePackageAsync(package, options) : s.manager.InstallPackageAsync(package, options));
    if (result.Status() == wm::InstallResultStatus::Ok)
        return std::string(upgrade ? "Updated " : "Installed ") + what + (result.RebootRequired() ? " (restart Windows to finish)" : "");
    const char* why = "it failed";
    switch (result.Status()) {
        case wm::InstallResultStatus::BlockedByPolicy: why = "blocked by policy"; break;
        case wm::InstallResultStatus::DownloadError: why = "the download failed"; break;
        case wm::InstallResultStatus::InstallError: why = "the installer failed"; break;
        case wm::InstallResultStatus::NoApplicableInstallers: why = "it has no installer for this PC"; break;
        case wm::InstallResultStatus::PackageAgreementsNotAccepted: why = "its agreements were not accepted"; break;
        default: break;
    }
    return std::string("Error: could not ") + (upgrade ? "update " : "install ") + what + ": " + why + " (" +
           hex(result.ExtendedErrorCode()) + ", installer code " + std::to_string(result.InstallerErrorCode()) + ")";
}

// COM needs the API's metadata next to the exe to pass its interfaces to and from App Installer (see cmake/winget.cmake).
bool provide_metadata() {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(400), RT_RCDATA);
    HGLOBAL loaded = res ? LoadResource(nullptr, res) : nullptr;
    const char* data = loaded ? static_cast<const char*>(LockResource(loaded)) : nullptr;
    if (!data) return false;
    const std::string_view wanted(data, SizeofResource(nullptr, res));
    const std::filesystem::path file = exe_path().parent_path() / L"Microsoft.Management.Deployment.winmd";
    auto current = [&] {
        std::ifstream in(file, std::ios::binary);
        return in && std::string(std::istreambuf_iterator<char>(in), {}) == wanted;
    };
    if (current()) return true;
    std::ofstream(file, std::ios::binary | std::ios::trunc).write(wanted.data(), static_cast<std::streamsize>(wanted.size()));
    return current();
}

// Runs `work` on a thread of its own (a multithreaded apartment, so it may wait on the asynchronous calls).
std::string with_session(const std::atomic<bool>* cancel, std::chrono::seconds limit,
                         const std::function<std::string(const Session&)>& work) {
    if (!provide_metadata()) return "Error: could not write the WinGet metadata file next to VoiceController.exe";
    std::string out;
    std::thread([&] {
        try {
            winrt::init_apartment();
        } catch (const winrt::hresult_error& e) {
            out = "Error: COM is unavailable (" + hex(e.code()) + ")";
            return;
        }
        {
            Session s{cancel, Clock::now() + limit};
            try {
                s.manager = make<wm::PackageManager>(kPackageManager);
                out = work(s);
            } catch (const Failure& f) {
                out = f.text;
            } catch (const winrt::hresult_error& e) {
                const std::string detail = "(" + hex(e.code()) + " " + text_of(e.message()) + ")";
                out = s.manager ? "Error: WinGet failed " + detail
                                : "Error: the WinGet API could not be started. Install or update 'App Installer' from the "
                                  "Microsoft Store; if VoiceController is running as administrator, run it normally. " + detail;
            }
        }
        winrt::uninit_apartment();
    }).join();
    return out;
}
}  // namespace

std::string search(const std::string& query, const std::atomic<bool>* cancel) {
    return with_session(cancel, std::chrono::seconds(60), [&](const Session& s) -> std::string {
        auto catalog = s.connect(wm::CompositeSearchBehavior::RemotePackagesFromAllCatalogs);
        auto options = match(wm::PackageMatchField::CatalogDefault, wm::PackageFieldMatchOption::ContainsCaseInsensitive, query);
        options.ResultLimit(10);
        std::string out;
        for (auto& p : s.find(catalog, options)) out += name_and_id(p) + "  " + available_version(p) + "\n";
        return out.empty() ? "No packages found" : out;
    });
}

std::string list_updates(const std::atomic<bool>* cancel) {
    return with_session(cancel, std::chrono::seconds(120), [](const Session& s) -> std::string {
        auto all = updatable(s);
        std::string out;
        for (size_t i = 0; i < all.size() && i < 40; ++i)
            out += name_and_id(all[i]) + "  " + installed_version(all[i]) + " -> " + available_version(all[i]) + "\n";
        if (all.size() > 40) out += "... and " + std::to_string(all.size() - 40) + " more\n";
        return out.empty() ? "Everything is up to date" : out;
    });
}

std::string install(const std::string& id, const std::atomic<bool>* cancel) {
    return with_session(cancel, std::chrono::minutes(15), [&](const Session& s) -> std::string {
        auto catalog = s.connect(wm::CompositeSearchBehavior::RemotePackagesFromAllCatalogs);
        auto found = s.find(catalog, match(wm::PackageMatchField::Id, wm::PackageFieldMatchOption::EqualsCaseInsensitive, id));
        if (found.size() != 1) return "Error: no single package has the id " + id + "; use winget_search first";
        if (found[0].InstalledVersion()) return name_and_id(found[0]) + " is already installed (use winget_update)";
        return run_install(s, found[0], false);
    });
}

std::string update(const std::string& id, const std::atomic<bool>* cancel) {
    return with_session(cancel, std::chrono::minutes(30), [&](const Session& s) -> std::string {
        std::string out;
        int matched = 0;
        for (auto& p : updatable(s)) {
            if (!id.empty() && to_lower(text_of(p.Id())) != to_lower(id)) continue;
            ++matched;
            out += run_install(s, p, true) + "\n";
        }
        if (matched) return out;
        return id.empty() ? std::string("Everything is up to date") : "Error: no update is available for " + id;
    });
}

}  // namespace vc::winget
