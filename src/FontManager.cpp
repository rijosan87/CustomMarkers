// Handles custom ImGui font loading and fallback configuration.

#include "FontManager.h"
#include "Settings.h"
#include <imgui_freetype.h>
#include <Windows.h>

static const std::string kFontFolder = "Data/SKSE/Plugins/fonts/";
static const std::string kEnglish = "CustomMarkers_en";

void FontManager::LoadFonts(ImGuiIO& io) {
    auto settings = Settings::GetSingleton();
    ImFontConfig fontConfig;
    fontConfig.PixelSnapH = true;
    bool isCJK = settings->language.find("_zh") != std::string::npos ||
                    settings->language.find("_ja") != std::string::npos ||
                    settings->language.find("_ko") != std::string::npos;
    fontConfig.OversampleH = isCJK ? 2 : 3;
    fontConfig.OversampleV = 2;

    fontConfig.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_NoHinting;
    float baseFontSize = static_cast<float>(settings->fontSize);
    float headingSize = static_cast<float>(settings->headingFontSize);
    baseFont = nullptr;
    headingFont = nullptr;
    spacedHeadings = false;
    io.Fonts->Clear();

    io.Fonts->TexMinWidth = 2048;
    io.Fonts->TexMinHeight = 2048;

    const std::string code        = settings->language.substr(settings->language.find_last_of('_') + 1);
    const bool        needsOwn    = isCJK || code == "th";
    const bool        isLatin     = !needsOwn && code != "vi" && code != "el" && code != "ru" && code != "uk" &&
                                    code != "be" && code != "bg" && code != "sr" && code != "mk" && code != "kk";
    const std::string fontPath    = GetFontPath(settings->language, !needsOwn);
    const std::string headingPath = GetHeadingFontPath(settings->language, !isCJK);
    const float baseLoadSize = needsOwn ? baseFontSize : baseFontSize * 20.0f / 18.0f;
    if (!fontPath.empty()) {
        logger::info("Loading base font from: {} at {}px", fontPath, baseLoadSize);
        baseFont = io.Fonts->AddFontFromFileTTF(fontPath.c_str(), baseLoadSize, &fontConfig);
        }

    if (baseFont && !headingPath.empty()) {
        const float headingLoadSize = (std::max)(headingSize, baseFontSize);
        logger::info("Loading heading font from: {} at {}px", headingPath, headingLoadSize);
        headingFont = io.Fonts->AddFontFromFileTTF(headingPath.c_str(), headingLoadSize, &fontConfig);
        if (headingFont) {
            ImFontConfig mergeConfig = fontConfig;
            mergeConfig.MergeMode = true;
            io.Fonts->AddFontFromFileTTF(fontPath.c_str(), headingLoadSize, &mergeConfig);
        }
        spacedHeadings = headingFont && isLatin;
    }
    if (baseFont) {
        logger::info("Base font loaded successfully at {}px", baseLoadSize);
    } else {
        logger::warn("Could not load font from {}, using ImGui default font", fontPath.empty() ? "(none)" : fontPath);
        io.Fonts->AddFontDefault();
        baseFont = io.Fonts->Fonts[0];
    }
}

std::string FontManager::GetHeadingFontPath(const std::string& language, bool allowEnglish) {
    const std::string ownPath = kFontFolder + language + "_display.ttf";
    if (std::filesystem::exists(ownPath)) return ownPath;

    const std::string englishPath = kFontFolder + kEnglish + "_display.ttf";
    if (allowEnglish && std::filesystem::exists(englishPath)) return englishPath;

    return "";
    }

std::string FontManager::GetFontPath(const std::string& language, bool allowEnglish) {
    const std::string customPath = kFontFolder + language + ".ttf";
    if (std::filesystem::exists(customPath)) {
        return customPath;
    }

    const std::string englishPath = kFontFolder + kEnglish + ".ttf";
    if (allowEnglish && std::filesystem::exists(englishPath)) {
        return englishPath;
    }
    std::string segoeUIPath = "C:\\Windows\\Fonts\\seguisb.ttf";
    if (std::filesystem::exists(segoeUIPath)) {
        return segoeUIPath;
    }
    return "";
}
