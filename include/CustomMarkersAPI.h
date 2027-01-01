#pragma once

// Lets other SKSE plugins set or clear the Custom Markers destination.
// Copy this header into your project.
//
// Call it with a game loaded, from any thread:
//
//     CustomMarkersAPI::Destination dest;
//     dest.worldSpaceID = worldspace->GetFormID();
//     dest.x = pos.x; dest.y = pos.y; dest.z = pos.z;
//     dest.name = "Warmaiden's";
//     if (CustomMarkersAPI::SetDestination(dest) == CustomMarkersAPI::Result::OK) { ... }

#include <Windows.h>

#include <cstdint>

namespace CustomMarkersAPI
{
    enum class Result : std::uint32_t {
        NotAvailable = 0,  // Custom Markers is missing, or older than this header
        OK,
        BadRequest,        // unknown version or place, name over 4096 bytes, position not finite
        MapOff,            // Map Takeover is Off: set the game's own destination instead
        NotThisOne,        // clear only: there is no destination, or it is another one
    };

    struct Destination {
        std::uint32_t version = 1;
        std::uint32_t worldSpaceID = 0;  // exterior: form ID of the worldspace
        std::uint32_t cellID = 0;        // interior: form ID of the cell, with worldSpaceID 0
        float         x = 0.0f;
        float         y = 0.0f;
        float         z = 0.0f;
        const char*   name = nullptr;    // UTF-8, only read during the call
    };

    inline Result Call(const char* a_function, const Destination& a_dest) {
        const auto dll = ::GetModuleHandleW(L"CustomMarkers.dll");
        const auto function = dll ? ::GetProcAddress(dll, a_function) : nullptr;
        return function ? reinterpret_cast<Result (*)(const Destination*)>(function)(&a_dest) : Result::NotAvailable;
    }

    // Replaces the current destination, whoever set it. The player can remove it on the
    // map, and it goes away on arrival. The list of custom markers is not changed.
    // An interior destination only shows once the player is in that cell. From outside,
    // give the position of the entrance door in its worldspace instead.
    // For something that moves, set it again every 300 units or so, not every frame.
    inline Result SetDestination(const Destination& a_dest) { return Call("CustomMarkers_SetDestination", a_dest); }

    // Clears the destination if it is still the one set here with the same place. One that
    // the player or another plugin has chosen since is left alone. The name is not compared.
    inline Result ClearDestination(const Destination& a_dest) { return Call("CustomMarkers_ClearDestination", a_dest); }
}
