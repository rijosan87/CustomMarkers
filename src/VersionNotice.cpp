
#include "VersionNotice.h"
#include "LocalizationManager.h"
#include "PartySheetState.h"
#include "Settings.h"

namespace VersionNotice {
    namespace {
        bool g_pending = false;
        bool g_doneThisSession = false;
        int  g_framesLeft = 0;
        constexpr int kDelayFrames = 180;
    }

    std::string CurrentVersion() {
        const auto* declaration = SKSE::PluginDeclaration::GetSingleton();
        if (!declaration)
            return {};
        auto version = declaration->GetVersion().string(".");
        while (version.size() > 2 && version.ends_with(".0") && std::count(version.begin(), version.end(), '.') > 2)
            version.resize(version.size() - 2);
        return version;
    }

    void OnGameLoaded() {
        if (g_doneThisSession || g_pending)
            return;
        const auto version = CurrentVersion();
        if (version.empty() || Settings::GetSingleton()->lastSeenVersion == version)
            return;
        g_pending = true;
        g_framesLeft = kDelayFrames;
    }

    void Tick() {
        if (!g_pending)
            return;
        if (PartySheetState::ShouldHideOverlay())
            return;
        if (--g_framesLeft > 0)
            return;
        g_pending = false;
        g_doneThisSession = true;

        SKSE::GetTaskInterface()->AddTask([] {
            const auto version = CurrentVersion();
            const auto text = LocalizationManager::Format("VersionNotice.Installed", version);
            RE::SendHUDMessage::ShowHUDMessage(text.c_str());
            auto* settings = Settings::GetSingleton();
            settings->lastSeenVersion = version;
            settings->SaveLastSeenVersion();
            SKSE::log::info("VersionNotice: shown for v{}", version);
        });
    }
}
