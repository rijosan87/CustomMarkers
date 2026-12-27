#pragma once

#include <RE/Skyrim.h>
#include <d3d11.h>

namespace MarkerSnapshots {
    struct Picture {
        ID3D11ShaderResourceView* srv = nullptr;
        bool exists = false;
    };

    inline constexpr float kAspect = 16.0f / 9.0f;

    void InstallCaptureHook();
    void Init();
    void OnGameLoaded();
    void RequestPicture();
    void OnFrame();
    Picture Get(RE::FormID a_markerID);
}
