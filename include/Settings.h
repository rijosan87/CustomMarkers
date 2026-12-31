#pragma once
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <imgui.h>

#include "MapTheme.h"
#include "EntityMarkerSource.h"

#include <string>

class Settings {
public:
    static constexpr float kUnitsPerMeter = 70.0f;

    static Settings* GetSingleton() {
        static Settings singleton;
        return &singleton;
    }

    void Load();
    void Save();

    void SavePositions();

    void SaveLocalMapLegend();
    void SaveLastSeenVersion();
    void SavePictureFolder();

    std::int32_t listPanelKey      = 0x2E;  // C
    std::int32_t listPanelModifier = 0;
    std::int32_t pathTrackKey      = 0x14;  // T
    std::int32_t pathTrackModifier = 0;
    std::int32_t toggleHUDKey      = -1;
    std::int32_t toggleHUDModifier = 0;

    std::string language = "CustomMarkers_en";
    std::string lastSeenVersion;

    std::int32_t fontSize = 18;
    std::int32_t headingFontSize = 28;

    std::string logLevel = "info";

    std::int32_t menuSettingsKey      = 0x2D;  // X
    std::int32_t menuSettingsModifier = 8;
    // Last-open settings tile index (SettingsMenu::Tab). Persisted so reopening
    // the window lands on the tile you left, not always General.
    std::int32_t menuActiveTab = 5;
    std::int32_t menuPosX = 310;
    std::int32_t menuPosY = 300;
    std::int32_t menuWidth = 480;
    std::int32_t menuHeight = 640;

    // Master interface scale percentage (50-200%). Defaults to 100%.
    // INI: [Appearance] InterfaceScale.
    std::int32_t interfaceScale = 100;

    float        titleScale = 0.85f;
    float        bodyScale  = 0.95f;

    // World-map list panel (hotkey C). Drawn hand-rolled in
    // MapMarkerRenderer::DrawListPanel(); these replace the former literals.
    std::int32_t listPanelWidth = 275;   // panel width in px
    bool listPanelEnabled = true;
    enum class ListOnOpen : std::int32_t { Disc = 0, Minimal = 1, Expanded = 2 };
    std::int32_t listPanelOnOpen = 0;
    float panelOpenDelay = 0.5f;
    // Top-left screen position. -1 = unset, fall back to old top-right anchor.
    // Hand-drawn panel has no ImGui window, so drag is tracked off MenuCursor.
    std::int32_t listPanelPosX = 1530;
    std::int32_t listPanelPosY = 115;
    // Overview-tab sub-block toggles. All three live on the Overview tab; off also
    // skips that block's per-frame Refresh(), not just its draw.
    bool         listShowOverview     = true;
    bool         listShowActiveQuests = true;
    bool         listShowCompanions   = true;
    bool         listShowHolds        = true;
    bool         holdRegionsEnabled   = true;
    bool         holdShowOnFlatMaps   = false;
    std::int32_t holdColourStyle      = 1;
    std::int32_t holdTintStrength     = 22;
    std::int32_t holdAreaStrength     = 0;
    std::int32_t holdBorders          = 1;
    std::int32_t holdBorderWidth      = 2;
    std::int32_t holdBorderStyle      = 1;
    std::int32_t holdShowNames        = 1;
    std::int32_t statCardMode         = 2;
    bool HoverMinimalAtPin() const { return statCardMode == 1; }
    std::int32_t minimalBgR = 18,      minimalBgG = 16,      minimalBgB = 12,      minimalBgA = 0;
    std::int32_t minimalBorderR = 140, minimalBorderG = 115, minimalBorderB = 65,  minimalBorderA = 0;
    std::int32_t minimalTextR = 255,   minimalTextG = 220,   minimalTextB = 140,   minimalTextA = 255;
    bool cardCustomColors = false;
    std::int32_t cardBgR = 18, cardBgG = 16, cardBgB = 12, cardBgA = 255;
    std::int32_t cardTitleR = 255, cardTitleG = 220, cardTitleB = 140;
    std::int32_t cardBodyR = 236, cardBodyG = 210, cardBodyB = 160;
    std::int32_t cardBorderR = 255, cardBorderG = 220, cardBorderB = 140, cardBorderA = 255;
    std::int32_t cardIconTintR = 255, cardIconTintG = 255, cardIconTintB = 255, cardIconTintA = 255;
    ImU32 CardBgCol()     const { return cardCustomColors ? IM_COL32(cardBgR, cardBgG, cardBgB, cardBgA) : BgCol(); }
    ImU32 CardTitleCol()  const { return cardCustomColors ? IM_COL32(cardTitleR, cardTitleG, cardTitleB, 255) : TitleCol(); }
    ImU32 CardBodyCol()   const { return cardCustomColors ? IM_COL32(cardBodyR, cardBodyG, cardBodyB, 255) : BodyCol(); }
    ImU32 CardBorderCol() const { return cardCustomColors ? IM_COL32(cardBorderR, cardBorderG, cardBorderB, cardBorderA) : IM_COL32(255, 220, 140, 255); }
    ImU32 CardIconTint()  const { return cardCustomColors ? IM_COL32(cardIconTintR, cardIconTintG, cardIconTintB, cardIconTintA) : IM_COL32_WHITE; }
    std::int32_t holdBannerOffsetX    = 0;
    std::int32_t holdBannerOffsetY    = 0;
    bool         holdBannerEnabled    = true;
    bool         holdHeaderIcons      = true;
    std::int32_t holdHeaderIconPct    = 100;
    std::int32_t holdHeaderIconR = 255, holdHeaderIconG = 255, holdHeaderIconB = 255, holdHeaderIconA = 255;
    bool         holdHeaderIcon3D = false;
    bool         holdHeaderIconShadow = false;
    bool         holdHeaderIconGlow = false;
    bool         holdHeaderIconGloss = false;
    bool         holdBannerCustomColor = false;
    std::int32_t holdBannerBgR = 18, holdBannerBgG = 16, holdBannerBgB = 12, holdBannerBgA = 235;
    std::int32_t listActiveTab            = 0;
    std::int32_t listPanelMinHeightPct    = 35;   // % of screen height
    std::int32_t listPanelMaxHeightPct    = 70;   // % of screen height

    enum class PanelBg : std::int32_t { Color = 0, Image, Gilded };
    enum class CollapsedStyle : std::int32_t { Default = 0, Banner };
    std::int32_t panelBgMode         = 2;
    std::int32_t panelBgIndex        = 6;
    std::int32_t panelBgR = 18, panelBgG = 16, panelBgB = 12, panelBgA = 255;
    std::int32_t panelBorderR = 140, panelBorderG = 115, panelBorderB = 65, panelBorderA = 255;
    std::int32_t panelCollapsedStyle = 1;
    bool panelCustomColors = false;
    std::int32_t panelTitleR = 255, panelTitleG = 220, panelTitleB = 140;
    std::int32_t panelBodyR = 236, panelBodyG = 210, panelBodyB = 160;
    std::int32_t panelIconTintR = 215, panelIconTintG = 185, panelIconTintB = 110, panelIconTintA = 255;
    bool  PanelGilded() const { return panelBgMode == static_cast<std::int32_t>(PanelBg::Gilded); }
    bool  PanelOwnColors() const {
        return panelCustomColors && (PanelGilded() || panelBgMode == static_cast<std::int32_t>(PanelBg::Color));
    }
    ImU32 PanelGoldCol() const {
        return PanelOwnColors() ? IM_COL32(panelBorderR, panelBorderG, panelBorderB, panelBorderA) : IM_COL32(255, 220, 140, 255);
    }
    ImU32 PanelTitleCol() const { return PanelOwnColors() ? IM_COL32(panelTitleR, panelTitleG, panelTitleB, 255) : TitleCol(); }
    ImU32 PanelBodyCol()  const { return PanelOwnColors() ? IM_COL32(panelBodyR, panelBodyG, panelBodyB, 255) : BodyCol(); }
    ImU32 PanelBodyColHover() const {
        if (!PanelOwnColors()) return BodyColHover();
        auto up = [](int c) { return c + (255 - c) * 25 / 100; };
        return IM_COL32(up(panelBodyR), up(panelBodyG), up(panelBodyB), 255);
    }
    bool         legendIconDiscs      = false;
    std::int32_t legendDiscR = 20, legendDiscG = 17, legendDiscB = 13, legendDiscA = 235;
    std::int32_t legendRingR = 138, legendRingG = 115, legendRingB = 71, legendRingA = 255;
    bool         legendIcon3D     = false;
    bool         legendIconShadow = false;
    bool         legendIconGlow   = false;
    bool         legendIconGloss  = false;
    std::int32_t legendIconSizePct = 100;

    // Map Filters window (real ImGui window). -1 = unset, ImGui picks default.
    bool         showFilterPanel = true;
    std::int32_t filterPosX = 120;
    std::int32_t filterPosY = 80;
    enum class LegendOnOpen : std::int32_t { Disc = 0, Strip = 1, Expanded = 2 };
    std::int32_t legendOnOpen = 1;

    bool         localLegendAllies = true;
    bool         localLegendHostiles = true;
    bool         localLegendNeutral = true;
    bool         localLegendWildlife = true;
    bool         localLegendChests = true;
    bool         localLegendBarrels = true;
    bool         localLegendSacks = true;
    bool         localLegendUrns = true;
    bool         localLegendCoffins = true;
    bool         localLegendStrongboxes = true;
    bool         localLegendOtherContainers = true;
    bool         localLegendWeapons = true;
    bool         localLegendAmmo = true;
    bool         localLegendArmor = true;
    bool         localLegendGold = true;
    bool         localLegendKeys = true;
    bool         localLegendPotions = true;
    bool         localLegendFood = true;
    bool         localLegendDrinks = true;
    bool         localLegendBooks = true;
    bool         localLegendSoulGems = true;
    bool         localLegendScrolls = true;
    bool         localLegendOreVeins = true;
    bool         localLegendCorpseHumanoids = true;
    bool         localLegendCorpseCreatures = true;
    bool         localLegendIngredientsLoose = true;
    bool         localLegendPlants = false;
    bool         localLegendCollapsed = false;
    bool         localLegendShown = true;
    std::int32_t localLegendPosX = -1;
    std::int32_t localLegendPosY = -1;

    bool LocalLegendShows(EntityMarkerSource::Category a_cat, EntityMarkerSource::SubCategory a_sub) const {
        using Cat = EntityMarkerSource::Category;
        using Sub = EntityMarkerSource::SubCategory;
        switch (a_sub) {
            case Sub::ContChest:      return localLegendChests;
            case Sub::ContBarrel:     return localLegendBarrels;
            case Sub::ContSack:
            case Sub::ContSatchel:    return localLegendSacks;
            case Sub::ContUrn:        return localLegendUrns;
            case Sub::ContCoffin:     return localLegendCoffins;
            case Sub::ContStrongbox:  return localLegendStrongboxes;
            case Sub::ContOther:      return localLegendOtherContainers;
            case Sub::LootWeapon:     return localLegendWeapons;
            case Sub::LootAmmo:       return localLegendAmmo;
            case Sub::LootArmor:      return localLegendArmor;
            case Sub::LootGold:
            case Sub::LootCoinPurse:  return localLegendGold;
            case Sub::LootKey:        return localLegendKeys;
            case Sub::LootPotion:     return localLegendPotions;
            case Sub::LootFood:       return localLegendFood;
            case Sub::LootDrink:      return localLegendDrinks;
            case Sub::LootSpellTome:
            case Sub::LootBook:       return localLegendBooks;
            case Sub::LootSoulGem:    return localLegendSoulGems;
            case Sub::LootScroll:     return localLegendScrolls;
            case Sub::LootOreVein:    return localLegendOreVeins;
            case Sub::CorpseHumanoid: return localLegendCorpseHumanoids;
            case Sub::CorpseCreature: return localLegendCorpseCreatures;
            case Sub::IngrLoose:      return localLegendIngredientsLoose;
            case Sub::IngrPlant:      return localLegendPlants;
            case Sub::DoorLoad:
            case Sub::DoorRegular:    return false;
            default: break;
        }
        switch (a_cat) {
            case Cat::Container:  return localLegendChests || localLegendBarrels || localLegendSacks ||
                                          localLegendUrns || localLegendCoffins || localLegendStrongboxes ||
                                          localLegendOtherContainers;
            case Cat::LooseLoot:  return localLegendWeapons || localLegendAmmo || localLegendArmor ||
                                          localLegendGold || localLegendKeys || localLegendPotions ||
                                          localLegendFood || localLegendDrinks || localLegendBooks ||
                                          localLegendSoulGems || localLegendScrolls || localLegendOreVeins;
            case Cat::Corpse:     return localLegendCorpseHumanoids || localLegendCorpseCreatures;
            case Cat::Ingredient: return localLegendIngredientsLoose || localLegendPlants;
            case Cat::Door:       return false;
        }
        return false;
    }

    float        noteTextScale = 0.85f;

    std::int32_t statCardAnchor  = 3;
    std::int32_t statCardOffsetX = 20;
    std::int32_t statCardOffsetY = 0;
    std::int32_t markerHoverRange = 50;
    // Per-row toggles under Show Meta; statCardShowDetails is the master.
    bool         statCardShowType       = true;
    bool         statCardShowHold       = true;
    bool         statCardShowDistance   = true;
    bool         statCardShowBounty     = true;
    bool         statCardShowCleared    = true;
    bool         statCardShowBoss       = true;
    bool         statCardShowQuests     = true;
    bool         statCardShowServices   = true;
    bool         statCardShowPlayerHome = true;
    bool         statCardShowSpouse     = true;
    bool         statCardShowCompanions = true;
    // 0 = Metric (m, km), 1 = Imperial (ft, mi).
    std::int32_t statCardDistanceUnits  = 0;

    std::int32_t mapMode = 0;

    std::int32_t titleColorR = 255, titleColorG = 220, titleColorB = 140; // gold
    std::int32_t bodyColorR  = 236, bodyColorG  = 210, bodyColorB  = 160; // warm off-white

    std::int32_t bgColorR = 18, bgColorG = 16, bgColorB = 12, bgColorA = 255;

    std::int32_t borderColorR = 140, borderColorG = 115, borderColorB = 65, borderColorA = 16;

    std::int32_t highlightColorR = 140, highlightColorG = 115, highlightColorB = 65, highlightColorA = 55;
    std::int32_t tabColorR = 140, tabColorG = 115, tabColorB = 65, tabColorA = 90;

    ImU32 HighlightCol() const { return IM_COL32(highlightColorR, highlightColorG, highlightColorB, highlightColorA); }
    ImU32 TabCol()       const { return IM_COL32(tabColorR, tabColorG, tabColorB, tabColorA); }

    ImU32 BgCol()        const { return IM_COL32(bgColorR, bgColorG, bgColorB, bgColorA); }
    ImVec4 BgColVec4()   const { return ImVec4(bgColorR / 255.0f, bgColorG / 255.0f,
                                               bgColorB / 255.0f, bgColorA / 255.0f); }
    ImU32 BorderCol()    const { return IM_COL32(borderColorR, borderColorG, borderColorB, borderColorA); }
    ImVec4 BorderColVec4() const { return ImVec4(borderColorR / 255.0f, borderColorG / 255.0f,
                                                 borderColorB / 255.0f, borderColorA / 255.0f); }

    // Background design layers (Appearance > Background Design)
    bool bgShadow    = true;
    bool bgGradient  = true;
    bool bgVignette  = true;
    bool bgHighlight = true;
    bool bgBorder    = true;

    bool navGlanceInteriorVisible  = true;
    bool navGlanceExteriorVisible  = true;
    bool navInspectInteriorVisible = true;
    bool navInspectExteriorVisible = true;
    std::int32_t navInspectKey        = 0x31;  // N
    std::int32_t navInspectModifier   = 0;
    std::int32_t navInspectActivation = 1;
    // defaults land the disc top-right on a 1920x1080 display.
    int navGlancePosX = 1594;
    int navGlancePosY = 65;
    int navGlanceSize = 250;
    int navGlanceShape = 0;  // 0 = Circle, 1 = Square
    int navGlanceOrientation = 1;  // 0 = Fixed North, 1 = Follow Camera
    // N/E/S/W drawn just outside the rim; they follow the same rotation as the glyphs.
    bool navGlanceShowCardinals = true;
    enum GlanceLayout : int { kLayoutClassic, kLayoutRing, kLayoutCount };
    void ApplyGlanceLayout(int a_layout);
    int MatchingGlanceLayout() const;
    int navGlanceCardinalOffset = -24;
    int navGlanceRimIconOffset = -9;
    bool navGlanceRimBand = false;
    bool navGlanceGilded = true;
    // Radar's own border, independent of the global panel border. Default matches that border's default.
    std::int32_t navGlanceBorderR = 140, navGlanceBorderG = 115;
    std::int32_t navGlanceBorderB = 65, navGlanceBorderA = 255;
    std::int32_t navGlanceRimBandR = 10, navGlanceRimBandG = 12;
    std::int32_t navGlanceRimBandB = 14, navGlanceRimBandA = 200;
    int navGlanceHostileTrackOffset = -8;
    // Location name under the radar, same source and style as the Inspect title.
    bool navGlanceShowLabel = true;
    float navGlanceLabelScale = 0.8f;
    bool navGlanceLabelGilded = true;
    std::int32_t navGlanceLabelColorR = 255, navGlanceLabelColorG = 220, navGlanceLabelColorB = 140;
    bool navGlanceLabelShowDistance = true;
    bool navGlanceLabelShowIcon = true;
    bool navGlanceLabelCombatEnemy = true;
    bool navGlanceLabelNearbyIndoors = true;
    std::int32_t navGlanceLabelDistanceUnits = 0;
    int navInspectSizePct = 72;
    bool navRefreshOnInspect = true;

    std::int32_t navInspectModeToggleKey      = 0x13;  // R
    std::int32_t navInspectModeToggleModifier = 0;
    int navInspectDefaultMode = 0;                     // 0 = Cell, 1 = Radar
    bool navInspectGilded = true;
    int navInspectOrientation = 1;
    float navInspectRadarRangeUnits = 3000.0f;       // Radar frustum width, world units
    float navInspectOpacity = 1.0f;

    std::int32_t navQuickMarkKey      = 0x21;  // F
    std::int32_t navQuickMarkModifier = 0;

    std::int32_t navInspectRouteKey      = 0x22;
    std::int32_t navInspectRouteModifier = 0;

    std::int32_t navInspectNextCategoryKey          = 0x2F;
    std::int32_t navInspectNextCategoryModifier     = 0;
    std::int32_t navInspectPreviousCategoryKey      = 0x2E;
    std::int32_t navInspectPreviousCategoryModifier = 0;

    std::int32_t navGlanceToggleKey       = -1;
    std::int32_t navGlanceToggleModifier  = 0;
    std::int32_t lootBeamToggleKey        = -1;
    std::int32_t lootBeamToggleModifier   = 0;

    std::int32_t controllerInspectOpenButton         = 275;  // RB / R1
    std::int32_t controllerInspectOpenGesture        = 1;    // 0 Single, 1 Double, 2 Long
    std::int32_t controllerInspectAddMarkerButton    = 276;  // A / Cross
    std::int32_t controllerInspectSwitchViewButton   = 279;  // Y / Triangle
    std::int32_t controllerInspectPathTrackingButton = 278;  // X / Square
    std::int32_t controllerInspectRouteButton        = 273;
    std::int32_t controllerInspectNextCategoryButton     = 269;
    std::int32_t controllerInspectPreviousCategoryButton = 268;
    std::int32_t controllerInspectZoomInButton           = 266;
    std::int32_t controllerInspectZoomOutButton          = 267;
    std::int32_t controllerTakePictureButton  = -1;
    std::int32_t controllerTakePictureGesture = 2;

    bool         lookPinEnabled  = true;
    std::int32_t lookPinKey      = 0x31;  // N
    std::int32_t lookPinModifier = 2;     // Ctrl

    float navGlanceRangeUnits = 2000.0f;
    float navGlanceRangeIndoorUnits = 2000.0f;
    float navGlanceRange(bool a_exterior) const {
        return a_exterior ? navGlanceRangeUnits : navGlanceRangeIndoorUnits;
    }

    bool  navFloorSlice = false;
    float navFloorSliceAboveUnits = 250.0f;
    bool         navLookSharpFraming = true;
    float        navLookFramingStrength = 1.0f;

    bool navGlanceEntContChest      = true;
    bool navGlanceEntContBarrel     = false;
    bool navGlanceEntContSack       = false;
    bool navGlanceEntContUrn        = false;
    bool navGlanceEntContCoffin     = false;
    bool navGlanceEntContStrongbox  = true;
    bool navGlanceEntContOther      = true;
    bool navGlanceEntLootWeapon     = false;
    // Matches LootWeapon's default so splitting ammo off leaves radar behaviour
    // exactly as it was; the split exists for the loot beams, not the radar.
    bool navGlanceEntLootAmmo       = false;
    bool navGlanceEntLootArmor      = false;
    bool navGlanceEntLootGold       = true;
    bool navGlanceEntLootKey        = true;
    bool navGlanceEntLootPotion     = true;
    bool navGlanceEntLootFood       = false;
    bool navGlanceEntLootDrink      = false;
    bool navGlanceEntLootBook       = false;
    bool navGlanceEntLootSoulGem    = true;
    bool navGlanceEntLootScroll     = true;
    bool navGlanceEntOreVein        = false;
    bool navGlanceEntCorpseHumanoid = true;
    bool navGlanceEntCorpseCreature = true;
    bool navGlanceEntDoorLoad       = true;
    bool navGlanceEntDoorRegular    = false;
    bool navGlanceEntIngrLoose      = false;
    bool navGlanceEntIngrPlant      = false;

    bool navInspectEntContChest      = true;
    bool navInspectEntContBarrel     = true;
    bool navInspectEntContSack       = true;
    bool navInspectEntContUrn        = true;
    bool navInspectEntContCoffin     = true;
    bool navInspectEntContStrongbox  = true;
    bool navInspectEntContOther      = true;
    bool navInspectEntLootWeapon     = true;
    bool navInspectEntLootAmmo       = true;
    bool navInspectEntLootArmor      = true;
    bool navInspectEntLootGold       = true;
    bool navInspectEntLootKey        = true;
    bool navInspectEntLootPotion     = true;
    bool navInspectEntLootFood       = true;
    bool navInspectEntLootDrink      = true;
    bool navInspectEntLootBook       = true;
    bool navInspectEntLootSoulGem    = true;
    bool navInspectEntLootScroll     = true;
    bool navInspectEntOreVein        = true;
    bool navInspectEntCorpseHumanoid = true;
    bool navInspectEntCorpseCreature = true;
    bool navInspectEntDoorLoad       = true;
    bool navInspectEntDoorRegular    = true;
    bool navInspectEntIngrLoose      = true;
    bool navInspectEntIngrPlant      = false;

    std::int32_t navGlanceEntityIconSize  = 22;
    std::int32_t navInspectEntityIconSize = 26;

    std::int32_t navEntityIconBgR = 0, navEntityIconBgG = 0;
    std::int32_t navEntityIconBgB = 0, navEntityIconBgA = 225;
    std::int32_t navEntityIconBorderR = 255, navEntityIconBorderG = 255;
    std::int32_t navEntityIconBorderB = 255, navEntityIconBorderA = 170;
    std::int32_t navEntityIconTintR = 255, navEntityIconTintG = 255;
    std::int32_t navEntityIconTintB = 255, navEntityIconTintA = 255;
    float navEntityIconPadding = 0.5f;
    bool navEntityIcon3D = false;
    bool navEntityIconShadow = false;

    std::int32_t navGlancePinSize  = 18;
    std::int32_t navInspectPinSize = 18;

    bool GlanceSubEnabled(EntityMarkerSource::Category a_cat, EntityMarkerSource::SubCategory a_sub) const {
        using Cat = EntityMarkerSource::Category;
        using Sub = EntityMarkerSource::SubCategory;
        switch (a_sub) {
            case Sub::ContChest:      return navGlanceEntContChest;
            case Sub::ContBarrel:     return navGlanceEntContBarrel;
            case Sub::ContSack:       return navGlanceEntContSack;
            case Sub::ContSatchel:    return navGlanceEntContSack;
            case Sub::ContUrn:        return navGlanceEntContUrn;
            case Sub::ContCoffin:     return navGlanceEntContCoffin;
            case Sub::ContStrongbox:  return navGlanceEntContStrongbox;
            case Sub::ContOther:      return navGlanceEntContOther;
            case Sub::LootWeapon:     return navGlanceEntLootWeapon;
            case Sub::LootAmmo:       return navGlanceEntLootAmmo;
            case Sub::LootArmor:      return navGlanceEntLootArmor;
            case Sub::LootGold:
            case Sub::LootCoinPurse:  return navGlanceEntLootGold;
            case Sub::LootKey:        return navGlanceEntLootKey;
            case Sub::LootPotion:     return navGlanceEntLootPotion;
            case Sub::LootFood:       return navGlanceEntLootFood;
            case Sub::LootDrink:      return navGlanceEntLootDrink;
            case Sub::LootSpellTome:
            case Sub::LootBook:       return navGlanceEntLootBook;
            case Sub::LootSoulGem:    return navGlanceEntLootSoulGem;
            case Sub::LootScroll:     return navGlanceEntLootScroll;
            case Sub::LootOreVein:    return navGlanceEntOreVein;
            case Sub::CorpseHumanoid: return navGlanceEntCorpseHumanoid;
            case Sub::CorpseCreature: return navGlanceEntCorpseCreature;
            case Sub::DoorLoad:       return navGlanceEntDoorLoad;
            case Sub::DoorRegular:    return navGlanceEntDoorRegular;
            case Sub::IngrLoose:      return navGlanceEntIngrLoose;
            case Sub::IngrPlant:      return navGlanceEntIngrPlant;
            default: break;  // Sub::None: fall through to the category umbrella
        }
        switch (a_cat) {
            case Cat::Container:  return navGlanceEntContChest || navGlanceEntContBarrel || navGlanceEntContSack ||
                                          navGlanceEntContUrn || navGlanceEntContCoffin || navGlanceEntContStrongbox ||
                                          navGlanceEntContOther;
            case Cat::LooseLoot:  return navGlanceEntLootWeapon || navGlanceEntLootAmmo || navGlanceEntLootArmor ||
                                          navGlanceEntLootGold ||
                                          navGlanceEntLootKey || navGlanceEntLootPotion || navGlanceEntLootFood ||
                                          navGlanceEntLootDrink || navGlanceEntLootBook || navGlanceEntLootSoulGem ||
                                          navGlanceEntLootScroll || navGlanceEntOreVein;
            case Cat::Corpse:     return navGlanceEntCorpseHumanoid || navGlanceEntCorpseCreature;
            case Cat::Door:       return navGlanceEntDoorLoad || navGlanceEntDoorRegular;
            case Cat::Ingredient: return navGlanceEntIngrLoose || navGlanceEntIngrPlant;
        }
        return false;
    }

    bool InspectSubEnabled(EntityMarkerSource::Category a_cat, EntityMarkerSource::SubCategory a_sub) const {
        using Cat = EntityMarkerSource::Category;
        using Sub = EntityMarkerSource::SubCategory;
        switch (a_sub) {
            case Sub::ContChest:      return navInspectEntContChest;
            case Sub::ContBarrel:     return navInspectEntContBarrel;
            case Sub::ContSack:       return navInspectEntContSack;
            case Sub::ContSatchel:    return navInspectEntContSack;
            case Sub::ContUrn:        return navInspectEntContUrn;
            case Sub::ContCoffin:     return navInspectEntContCoffin;
            case Sub::ContStrongbox:  return navInspectEntContStrongbox;
            case Sub::ContOther:      return navInspectEntContOther;
            case Sub::LootWeapon:     return navInspectEntLootWeapon;
            case Sub::LootAmmo:       return navInspectEntLootAmmo;
            case Sub::LootArmor:      return navInspectEntLootArmor;
            case Sub::LootGold:
            case Sub::LootCoinPurse:  return navInspectEntLootGold;
            case Sub::LootKey:        return navInspectEntLootKey;
            case Sub::LootPotion:     return navInspectEntLootPotion;
            case Sub::LootFood:       return navInspectEntLootFood;
            case Sub::LootDrink:      return navInspectEntLootDrink;
            case Sub::LootSpellTome:
            case Sub::LootBook:       return navInspectEntLootBook;
            case Sub::LootSoulGem:    return navInspectEntLootSoulGem;
            case Sub::LootScroll:     return navInspectEntLootScroll;
            case Sub::LootOreVein:    return navInspectEntOreVein;
            case Sub::CorpseHumanoid: return navInspectEntCorpseHumanoid;
            case Sub::CorpseCreature: return navInspectEntCorpseCreature;
            case Sub::DoorLoad:       return navInspectEntDoorLoad;
            case Sub::DoorRegular:    return navInspectEntDoorRegular;
            case Sub::IngrLoose:      return navInspectEntIngrLoose;
            case Sub::IngrPlant:      return navInspectEntIngrPlant;
            default: break;  // Sub::None: fall through to the category umbrella
        }
        switch (a_cat) {
            case Cat::Container:  return navInspectEntContChest || navInspectEntContBarrel || navInspectEntContSack ||
                                          navInspectEntContUrn || navInspectEntContCoffin || navInspectEntContStrongbox ||
                                          navInspectEntContOther;
            case Cat::LooseLoot:  return navInspectEntLootWeapon || navInspectEntLootAmmo || navInspectEntLootArmor ||
                                          navInspectEntLootGold ||
                                          navInspectEntLootKey || navInspectEntLootPotion || navInspectEntLootFood ||
                                          navInspectEntLootDrink || navInspectEntLootBook || navInspectEntLootSoulGem ||
                                          navInspectEntLootScroll || navInspectEntOreVein;
            case Cat::Corpse:     return navInspectEntCorpseHumanoid || navInspectEntCorpseCreature;
            case Cat::Door:       return navInspectEntDoorLoad || navInspectEntDoorRegular;
            case Cat::Ingredient: return navInspectEntIngrLoose || navInspectEntIngrPlant;
        }
        return false;
    }

    bool GlanceAnyEntity() const {
        return navGlanceEntContChest || navGlanceEntContBarrel || navGlanceEntContSack || navGlanceEntContUrn ||
               navGlanceEntContCoffin || navGlanceEntContStrongbox || navGlanceEntContOther || navGlanceEntLootWeapon || navGlanceEntLootAmmo ||
               navGlanceEntLootArmor ||
               navGlanceEntLootGold || navGlanceEntLootKey || navGlanceEntLootPotion || navGlanceEntLootFood ||
               navGlanceEntLootDrink || navGlanceEntLootBook || navGlanceEntLootSoulGem || navGlanceEntLootScroll ||
               navGlanceEntOreVein ||
               navGlanceEntCorpseHumanoid || navGlanceEntCorpseCreature || navGlanceEntDoorLoad ||
               navGlanceEntDoorRegular || navGlanceEntIngrLoose || navGlanceEntIngrPlant;
    }
    bool InspectAnyEntity() const {
        return navInspectEntContChest || navInspectEntContBarrel || navInspectEntContSack || navInspectEntContUrn ||
               navInspectEntContCoffin || navInspectEntContStrongbox || navInspectEntContOther || navInspectEntLootWeapon || navInspectEntLootAmmo ||
               navInspectEntLootArmor ||
               navInspectEntLootGold || navInspectEntLootKey || navInspectEntLootPotion || navInspectEntLootFood ||
               navInspectEntLootDrink || navInspectEntLootBook || navInspectEntLootSoulGem || navInspectEntLootScroll ||
               navInspectEntOreVein ||
               navInspectEntCorpseHumanoid || navInspectEntCorpseCreature || navInspectEntDoorLoad ||
               navInspectEntDoorRegular || navInspectEntIngrLoose || navInspectEntIngrPlant;
    }

    bool navActorShowAlly     = true;
    bool navActorShowHostile  = true;
    bool navActorShowNeutral  = true;
    bool navActorShowAnimal   = true;   // non-hostile wildlife dots (grey)
    std::int32_t navGlanceActorDotSize  = 5;
    std::int32_t navInspectActorDotSize = 6;
    float navActorProximityUnits = 1500.0f;
    bool navActorHostilesOnRim = true;
    float navActorHostileRangeUnits = 3800.0f;
    // Off: off-radar enemies stay dots. Merge angle also sets the minimum arc width per enemy.
    bool navActorHostileArcs = true;
    int navActorHostileArcMergeAngle = 15;
    int navActorHostileArcMinEnemies = 3;
    float navMarkerRange = 98000.0f;  // 1400 m * 70
    // 0 = draw none.
    std::int32_t navMaxQuestMarkers = 3;
    std::int32_t navMaxCustomMarkers = 5;

    // World map markers on the Mini Radar rim.
    bool navRimMarkersEnabled = true;
    bool navRimMarkersHideInCombat = true;
    bool navHideCompass = true;
    bool navHideCNOQuestList = true;
    bool navShareDestination = false;
    float navRimMarkerRange = 21000.0f;
    std::int32_t navMaxRimMarkers = 15;
    bool navRimShowUndiscovered = false;
    bool navRimPngiiColors = true;
    bool navDoorDestinationIcons = false;
    std::int32_t navGlanceDoorIconSize = 28;
    std::int32_t navGlancePlayerArrowSize = 26;
    std::int32_t navInspectDoorIconSize = 32;
    bool navRimMode[11] = { true, true, true, true, true, true, true, true, false, false, true };

    bool         navBeaconVisible = true;
    // FAR height. The beam scales down toward navBeaconNearScale as the player
    // approaches, so this is the height seen at range, not a constant.
    float        navBeaconPillarHeight = 250.0f;
    // Fraction of the far height used when standing on the destination. 1.0
    // restores the old fixed-height beam.
    float        navBeaconNearScale = 0.35f;
    std::int32_t navBeaconPinSize = 22;
    float        navBeaconFadeNearUnits = 350.0f;
    bool         navBeaconClearOnArrival = true;
    bool         navBeaconEdgeIndicator = true;
    bool         navBeaconShowTitle = true;
    bool         navBeaconShowIcon = true;
    int          navBeaconStyle = 0;  // 0 Wisp, 1 Gold, 2 Blue. Persisted, so append only.
    bool         inputVerboseLog = false;

    bool         cursorVerboseLog = false;

    bool         hudMarkerLog = false;
    bool         rimMarkerLog = false;
    bool         snapshotLog = false;

    bool         navRouteLog = false;

    bool         beaconVerboseLog = false;
    bool         lootBeamPerfLog = false;

    bool         mapStatsLog = false;

    bool         holdAreaLog = false;

    bool         questRowLog = false;

    bool         mapPinProjectionLog = false;
    // Snapshot pipeline and GPU pixel readback diagnostics. Readback can stall; default off.
    bool         minimapSnapshotLog = false;
    bool         minimapPerfLog = false;

    float lootBeamRangeUnits = 2100.0f;
    float lootBeamZBandUnits = 350.0f;

    bool  lootBeamRequireLOS = true;
    bool  lootBeamOcclusion = true;
    bool  navEntityRequireLOS = true;

    bool         lootBeamVisible = true;
    bool         lootBeamHideInCombat = true;
    bool         lootBeamHideAfterLooting = true;
    // Opening the full vanilla container menu marks a chest or corpse inspected.
    // QuickLoot's preview does not open that menu.
    bool         lootBeamHideAfterInspecting = true;
    bool         lootBeamTrackDroppedWeapons = true;
    // 0 = Modern beam, 1 = Wisp. Both menus edit this same value.
    std::int32_t lootBeamDesign = 1;
    // Full pixel widths before interface scaling. Keep each design's original shape.
    float        lootBeamModernBottomWidth = 15.0f;
    float        lootBeamModernTopWidth = 10.0f;
    float        lootBeamModernGroundGlow = 0.5f;
    float        lootBeamWispBottomWidth = 6.0f;
    float        lootBeamWispTopWidth = 6.0f;
    float        lootBeamWispGroundGlow = 0.75f;
    // Loot beam brightness/alpha multiplier (0.1 .. 1.0). Scales the overall
    // alpha of the selected design.
    float        lootBeamBrightness = 0.7f;

    // Loot beam entity subtype toggles (default all true to match legacy IsBeamEligible)
    bool         lootBeamShowCorpseHumanoid = true;
    bool         lootBeamShowCorpseCreature = true;
    bool         lootBeamShowContChest      = true;
    bool         lootBeamShowContStrongbox  = true;
    bool         lootBeamShowContSatchel    = true;
    bool         lootBeamShowLootWeapon     = true;
    bool         lootBeamShowLootArmor      = true;
    bool         lootBeamShowLootGold       = true;
    bool         lootBeamShowLootCoinPurse  = true;
    bool         lootBeamShowLootPotion     = true;
    bool         lootBeamShowLootSoulGem    = true;
    bool         lootBeamShowLootScroll     = true;
    bool         lootBeamShowLootBook       = false;
    bool         lootBeamShowLootKey        = true;
    bool         lootBeamShowLootAmmo       = false;
    bool         lootBeamShowOreVein        = true;

    // Min gold value threshold for loose loot items (0 = Off / disabled)
    std::int32_t lootBeamMinGoldValue       = 30;

    bool LootBeamAnySubtype() const {
        return lootBeamShowCorpseHumanoid || lootBeamShowCorpseCreature ||
               lootBeamShowContChest || lootBeamShowContStrongbox || lootBeamShowContSatchel ||
               lootBeamShowLootWeapon || lootBeamShowLootArmor ||
               lootBeamShowLootGold || lootBeamShowLootCoinPurse || lootBeamShowLootPotion ||
               lootBeamShowLootSoulGem || lootBeamShowLootScroll || lootBeamShowLootBook ||
               lootBeamShowLootKey || lootBeamShowLootAmmo || lootBeamShowOreVein;
    }

    bool         hideInBeastForm = true;
    bool         lootBeamHideOwned = true;
    float        lootBeamLengthUnits = 60.0f;
    // Icon drawn at the clipped top of the beam.
    std::int32_t lootBeamIconSize = 32;

    bool navActorAnyVisible() const {
        return navActorShowAlly || navActorShowHostile || navActorShowNeutral || navActorShowAnimal;
    }
    float navHostileRangeUnits() const {
        return navActorHostilesOnRim ? navActorHostileRangeUnits : navActorProximityUnits;
    }

    bool navGlanceShowTrail     = true;
    bool navInspectShowTrail    = true;

    bool         enablePathTracking = false;

    bool         pathTrailVisible = true;
    std::int32_t pathTrailColorR = MapTheme::kPathTrailR, pathTrailColorG = MapTheme::kPathTrailG,
                 pathTrailColorB = MapTheme::kPathTrailB, pathTrailColorA = MapTheme::kPathTrailA;
    float        pathTrailThickness = MapTheme::kPathTrailThickness;

    bool         navRouteEnabled = true;
    bool         navRouteShowInspect = true;
    bool         navRouteShowRadar = true;
    bool         navRouteShowWorldMap = true;
    bool         navRouteShowLocalMap = true;
    bool         navRouteShowMist = false;
    bool         navRouteAvoidSwimming = true;
    std::int32_t navRouteColorR = 255, navRouteColorG = 196, navRouteColorB = 72, navRouteColorA = 235;
    float        navRouteThickness = 3.0f;
    std::int32_t navRouteGlowR = 255, navRouteGlowG = 196, navRouteGlowB = 72, navRouteGlowA = 235;
    std::int32_t navRouteChevronR = 255, navRouteChevronG = 255, navRouteChevronB = 142, navRouteChevronA = 235;
    int          navRouteHazardCount = 20;
    float        navRouteHazardSpacing = 250.0f;
    // Older points draw dimmer and smaller, ramped per dot across the complete
    // trail (oldest = origin, newest = head). Recording logic is untouched.
    bool         pathTrailFadeByAge = true;
    bool         pathTrailSmartSpacing = true;
    bool         pathPulseEnabled = true;
    std::int32_t pathPulseColorR = MapTheme::kPathPulseR, pathPulseColorG = MapTheme::kPathPulseG,
                 pathPulseColorB = MapTheme::kPathPulseB;

    float        markerIconScale = MapTheme::kMarkerIconScale;

    std::int32_t pinTintR = 255, pinTintG = 250, pinTintB = 58, pinTintA = 255;
    ImU32 PinTintCol() const { return IM_COL32(pinTintR, pinTintG, pinTintB, pinTintA); }

    // silhouette. Custom pins only, on every surface they appear (DrawPin forwards
    // these). Glance/Inspect entity PNGs have their own switches above; loot beams
    // choose their own passes; all other icons draw plain.
    bool         iconFx3D = false;
    bool         iconShadow = true;

    std::int32_t markerHoverOffsetX = 25;
    std::int32_t markerHoverOffsetY = 40;

    // Master switch for badge overlays (favorites, notes, cleared dungeons).
    bool         enableBadges    = true;

    float        favBadgeSize    = 9.0f;
    std::int32_t favBadgeColorR = 255, favBadgeColorG = 205, favBadgeColorB = 70, favBadgeColorA = 230;
    float        noteBadgeSize   = 6.0f;
    std::int32_t noteBadgeColorR = 70, noteBadgeColorG = 200, noteBadgeColorB = 190, noteBadgeColorA = 230;

    float        clearedBadgeSize   = 7.0f;
    std::int32_t clearedBadgeColorR = 90, clearedBadgeColorG = 200, clearedBadgeColorB = 110, clearedBadgeColorA = 235;

    // Minimum card width in px at Interface Scale 1.0; 0 = card hugs content.
    bool  markerImageEnabled  = true;
    int   markerImageMinWidth = 260;
    float markerImageAlpha    = 1.0f;
    float markerImageFadeHeight   = 0.20f;
    float markerImageFadeStrength = 0.70f;

    bool         autoPictures        = true;
    std::int32_t takePictureKey      = 0;
    std::int32_t takePictureModifier = 0;
    std::string  pictureFolder = "Documents\\My Games\\Skyrim Special Edition\\SKSE\\CustomMarkers Pictures";

    ImU32 FavBadgeCol()  const { return IM_COL32(favBadgeColorR, favBadgeColorG, favBadgeColorB, favBadgeColorA); }
    ImU32 NoteBadgeCol() const { return IM_COL32(noteBadgeColorR, noteBadgeColorG, noteBadgeColorB, noteBadgeColorA); }
    ImU32 ClearedBadgeCol() const { return IM_COL32(clearedBadgeColorR, clearedBadgeColorG, clearedBadgeColorB, clearedBadgeColorA); }

    ImU32 TitleCol()     const { return IM_COL32(titleColorR, titleColorG, titleColorB, 255); }
    ImU32 BodyCol()      const { return IM_COL32(bodyColorR,  bodyColorG,  bodyColorB,  255); }
    // Hover lift: lerp body 25% toward white so rows still brighten on hover.
    ImU32 BodyColHover() const {
        auto up = [](int c){ return c + (255 - c) * 25 / 100; };
        return IM_COL32(up(bodyColorR), up(bodyColorG), up(bodyColorB), 255);
    }

private:
    Settings() = default;
    Settings(const Settings&) = delete;
    Settings& operator=(const Settings&) = delete;
};
