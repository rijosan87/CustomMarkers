#pragma once

// Resolves hold ownership and crime bounties for map locations.

#include <RE/Skyrim.h>
#include <array>
#include <cstdint>

namespace HoldBounty {
    struct HoldCrime { RE::FormID hold; RE::FormID faction; };
    inline constexpr std::array<HoldCrime, 9> kHoldCrimeFactions{ {
        { 0x00016770, 0x00029DB0 },
        { 0x0001676A, 0x000267E3 },
        { 0x00016772, 0x000267EA },
        { 0x0001676C, 0x0002816B },
        { 0x00016769, 0x0002816C },
        { 0x0001676E, 0x0002816D },
        { 0x0001676D, 0x0002816E },
        { 0x0001676B, 0x0002816F },
        { 0x0001676F, 0x00028170 },
    } };

    inline constexpr const char* kDragonbornPlugin      = "Dragonborn.esm";
    inline constexpr RE::FormID  kSolstheimHoldLocalID  = 0x016E2A;
    inline constexpr RE::FormID  kRavenRockFactLocalID  = 0x018279;

    inline RE::BGSLocation* SolstheimHold() {
        static RE::BGSLocation* cached =
            RE::TESDataHandler::GetSingleton()
                ? RE::TESDataHandler::GetSingleton()->LookupForm<RE::BGSLocation>(
                      kSolstheimHoldLocalID, kDragonbornPlugin)
                : nullptr;
        return cached;
    }
    inline RE::TESFaction* RavenRockCrimeFaction() {
        static RE::TESFaction* cached =
            RE::TESDataHandler::GetSingleton()
                ? RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESFaction>(
                      kRavenRockFactLocalID, kDragonbornPlugin)
                : nullptr;
        return cached;
    }

    struct HoldCapital { RE::FormID hold; RE::FormID capital; };
    inline constexpr std::array<HoldCapital, 9> kHoldCapitals{ {
        { 0x00016770, 0x00018A5A },
        { 0x0001676A, 0x00018A57 },
        { 0x00016772, 0x00018A56 },
        { 0x0001676C, 0x00018A58 },
        { 0x00016769, 0x00018A59 },
        { 0x0001676E, 0x00018A53 },
        { 0x0001676D, 0x00018A50 },
        { 0x0001676B, 0x00018A51 },
        { 0x0001676F, 0x00018A49 },
    } };
    inline constexpr RE::FormID kRavenRockLocLocalID = 0x0143B9;

    inline constexpr RE::FormID kLocTypeHoldLocalID = 0x00016771;

    inline RE::BGSLocation* HoldOfLocation(RE::BGSLocation* a_loc) {
        static auto* holdKw = RE::TESForm::LookupByID<RE::BGSKeyword>(kLocTypeHoldLocalID);
        if (!a_loc || !holdKw) return nullptr;
        int guard = 0;
        for (auto* cur = a_loc; cur && guard < 16; cur = cur->parentLoc, ++guard) {
            if (cur->HasKeyword(holdKw)) return cur;
        }
        return nullptr;
    }

    inline RE::BGSLocation* ResolveHoldLocation(RE::TESObjectREFR* a_refr) {
        return a_refr ? HoldOfLocation(a_refr->GetEditorLocation()) : nullptr;
    }

    inline RE::BGSLocation* CapitalOf(RE::BGSLocation* a_hold) {
        if (!a_hold) return nullptr;
        for (const auto& e : kHoldCapitals) {
            if (e.hold == a_hold->GetFormID()) return RE::TESForm::LookupByID<RE::BGSLocation>(e.capital);
        }
        if (auto* sh = SolstheimHold(); sh && sh == a_hold) {
            static RE::BGSLocation* ravenRock =
                RE::TESDataHandler::GetSingleton()
                    ? RE::TESDataHandler::GetSingleton()->LookupForm<RE::BGSLocation>(kRavenRockLocLocalID, kDragonbornPlugin)
                    : nullptr;
            return ravenRock;
        }
        return nullptr;
    }

    inline std::uint32_t BountyForFaction(RE::TESFaction* a_faction) {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!a_faction || !player) return 0;
        return player->GetViolentCrimeGoldValue(a_faction) +
               player->GetNonViolentCrimeGoldValue(a_faction);
    }

    inline std::uint32_t ResolveBounty(RE::BGSLocation* a_hold) {
        if (!a_hold) return 0;
        const RE::FormID holdID = a_hold->GetFormID();
        for (const auto& e : kHoldCrimeFactions) {
            if (e.hold == holdID) {
                return BountyForFaction(RE::TESForm::LookupByID<RE::TESFaction>(e.faction));
            }
        }
        if (auto* sh = SolstheimHold(); sh && sh->GetFormID() == holdID) {
            return BountyForFaction(RavenRockCrimeFaction());
        }
        return 0;
    }
}
