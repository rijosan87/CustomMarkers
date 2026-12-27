#pragma once

#include "Settings.h"

namespace RadarEntityRows {
    struct Row {
        const char* labelKey;
        bool Settings::* radar;
        bool Settings::* inspect;
    };

    struct Group {
        const char* labelKey;
        const Row*  rows;
        int         count;
    };

    inline constexpr Row kContainers[] = {
        { "Settings.Chests",          &Settings::navGlanceEntContChest,     &Settings::navInspectEntContChest },
        { "Settings.Barrels",         &Settings::navGlanceEntContBarrel,    &Settings::navInspectEntContBarrel },
        { "Settings.Sacks",           &Settings::navGlanceEntContSack,      &Settings::navInspectEntContSack },
        { "Settings.Urns",            &Settings::navGlanceEntContUrn,       &Settings::navInspectEntContUrn },
        { "Settings.Coffins",         &Settings::navGlanceEntContCoffin,    &Settings::navInspectEntContCoffin },
        { "Settings.Strongboxes",     &Settings::navGlanceEntContStrongbox, &Settings::navInspectEntContStrongbox },
        { "Settings.OtherContainers", &Settings::navGlanceEntContOther,     &Settings::navInspectEntContOther },
    };

    inline constexpr Row kLooseLoot[] = {
        { "Settings.Weapons",  &Settings::navGlanceEntLootWeapon,  &Settings::navInspectEntLootWeapon },
        { "Settings.Ammo",     &Settings::navGlanceEntLootAmmo,    &Settings::navInspectEntLootAmmo },
        { "Settings.Armor",    &Settings::navGlanceEntLootArmor,   &Settings::navInspectEntLootArmor },
        { "Settings.Gold",     &Settings::navGlanceEntLootGold,    &Settings::navInspectEntLootGold },
        { "Settings.Keys",     &Settings::navGlanceEntLootKey,     &Settings::navInspectEntLootKey },
        { "Settings.Potions",  &Settings::navGlanceEntLootPotion,  &Settings::navInspectEntLootPotion },
        { "Settings.Food",     &Settings::navGlanceEntLootFood,    &Settings::navInspectEntLootFood },
        { "Settings.Drinks",   &Settings::navGlanceEntLootDrink,   &Settings::navInspectEntLootDrink },
        { "Settings.Books",    &Settings::navGlanceEntLootBook,    &Settings::navInspectEntLootBook },
        { "Settings.SoulGems", &Settings::navGlanceEntLootSoulGem, &Settings::navInspectEntLootSoulGem },
        { "Settings.Scrolls",  &Settings::navGlanceEntLootScroll,  &Settings::navInspectEntLootScroll },
        { "Settings.OreVeins", &Settings::navGlanceEntOreVein,     &Settings::navInspectEntOreVein },
    };

    inline constexpr Row kCorpses[] = {
        { "Settings.Humanoids", &Settings::navGlanceEntCorpseHumanoid, &Settings::navInspectEntCorpseHumanoid },
        { "Settings.Creatures", &Settings::navGlanceEntCorpseCreature, &Settings::navInspectEntCorpseCreature },
    };

    inline constexpr Row kDoors[] = {
        { "Settings.LoadDoors",    &Settings::navGlanceEntDoorLoad,    &Settings::navInspectEntDoorLoad },
        { "Settings.RegularDoors", &Settings::navGlanceEntDoorRegular, &Settings::navInspectEntDoorRegular },
    };

    inline constexpr Row kIngredients[] = {
        { "Settings.LooseIngredients", &Settings::navGlanceEntIngrLoose, &Settings::navInspectEntIngrLoose },
        { "Settings.Plants",           &Settings::navGlanceEntIngrPlant, &Settings::navInspectEntIngrPlant },
    };

    inline constexpr Group kGroups[] = {
        { "Settings.Containers",  kContainers,  static_cast<int>(std::size(kContainers)) },
        { "Settings.LooseLoot",   kLooseLoot,   static_cast<int>(std::size(kLooseLoot)) },
        { "Settings.Corpses",     kCorpses,     static_cast<int>(std::size(kCorpses)) },
        { "Settings.Doors",       kDoors,       static_cast<int>(std::size(kDoors)) },
        { "Settings.Ingredients", kIngredients, static_cast<int>(std::size(kIngredients)) },
    };
}
