#pragma once

// Handles custom ImGui font loading and fallback configuration.

#include <imgui.h>
#include <string>
#include <vector>
#include <filesystem>

class FontManager {
public:
    static FontManager* GetSingleton() {
        static FontManager singleton;
        return &singleton;
    }
    void LoadFonts(ImGuiIO& io);
    ImFont* GetBaseFont() const { return baseFont; }
    ImFont* GetHeadingFont() const { return headingFont; }

    bool HeadingUsesSpacedCaps() const { return spacedHeadings; }
private:
    FontManager() = default;
    FontManager(const FontManager&) = delete;
    FontManager& operator=(const FontManager&) = delete;

    std::string GetFontPath(const std::string& language, bool allowEnglish);
    std::string GetHeadingFontPath(const std::string& language, bool allowEnglish);
    ImFont* baseFont = nullptr;
    ImFont* headingFont = nullptr;
    bool spacedHeadings = false;
};
