#pragma once
#include <RE/Skyrim.h>

namespace HoldAllegiance {
    enum class Side { None, Imperial, Stormcloak };

    inline constexpr RE::FormID kOwnerKeyword  = 0x0002A456;
    inline constexpr RE::FormID kCivilWarQuest = 0x00019E53;
    inline constexpr RE::FormID kWhiterunHold  = 0x00016772;

    inline bool WhiterunBattleFinished() {
        auto* quest  = RE::TESForm::LookupByID<RE::TESQuest>(kCivilWarQuest);
        auto* vm     = RE::BSScript::Internal::VirtualMachine::GetSingleton();
        auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
        if (!quest || !policy) return false;
        const auto handle = policy->GetHandleForObject(quest->GetFormType(), quest);
        if (handle == policy->EmptyHandle()) return false;
        RE::BSTSmartPointer<RE::BSScript::Object> script;
        if (!vm->FindBoundObject(handle, "CWScript", script) || !script) return false;
        const auto* finished = script->GetProperty("WhiterunSiegeFinished");
        return finished && finished->IsBool() && finished->GetBool();
    }

    inline Side Of(const RE::BGSLocation* a_hold) {
        if (!a_hold) return Side::None;
        for (const auto& entry : a_hold->keywordData) {
            if (!entry.keyword || entry.keyword->GetFormID() != kOwnerKeyword) continue;
            const int owner = static_cast<int>(entry.data);
            if (owner == 2) return Side::Stormcloak;
            if (owner != 1) return Side::None;
            if (a_hold->GetFormID() == kWhiterunHold && !WhiterunBattleFinished()) return Side::None;
            return Side::Imperial;
        }
        return Side::None;
    }
}
