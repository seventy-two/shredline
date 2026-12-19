// Colours: light, dark and OLED (true black), with kitchensink's purple.
#pragma once

#include "imgui.h"

namespace fw {

enum class Theme { Dark, Light, Oled };

struct Palette {
    ImVec4 bg;       // the window
    ImVec4 card;     // panels, the score's paper in light mode
    ImVec4 border;
    ImVec4 text, muted;
    ImVec4 accent, accentText;
    ImVec4 hover, frame;
    ImVec4 paper;    // behind the score
    ImVec4 staff;    // staff lines and bar lines
    ImVec4 ink;      // notes, numbers
    ImVec4 select;   // the selection, translucent
    ImVec4 warn;
    ImVec4 raised;   // the top of the bars and panels, lit from above: they shade from this down to bg or card
};

const Palette& PaletteOf(Theme t);
const char* ThemeName(Theme t);
Theme ThemeFromName(const char* name);
Theme NextTheme(Theme t);

// ShadowOf is how dark a theme's soft shadows are where they start (they
// need more on dark grounds to show at all, and very little on white).
float ShadowOf(Theme t);

// ApplyStyle sets ImGui's style for a theme at a UI scale.
void ApplyStyle(Theme t, float scale, bool touch = false);

inline ImU32 U32(const ImVec4& c, float alpha = 1) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * alpha));
}

// ColourOf is the colour 0xRRGGBB, as opaque as asked.
constexpr ImVec4 ColourOf(unsigned rgb, float alpha = 1) {
    return ImVec4(float(rgb >> 16 & 255) / 255.0f, float(rgb >> 8 & 255) / 255.0f, float(rgb & 255) / 255.0f, alpha);
}

// Mixed is a colour a part of the way (t, 0 to 1) from a to b.
inline ImVec4 Mixed(ImVec4 a, ImVec4 b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

constexpr ImVec4 kWhite(1, 1, 1, 1), kBlack(0, 0, 0, 1);

}  // namespace fw
