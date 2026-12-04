#pragma once

#include <string>

namespace VersionNotice {
    std::string CurrentVersion();

    void OnGameLoaded();

    void Tick();
}
