// The app's own controls (buttons, pills, tick boxes, sliders, colour
// swatches, key caps, icons) and the light, shadow and easing they share.
#include "app.h"

#include <algorithm>
#include <cmath>

#include "colours.h"
#include "fx.h"
#include "imgui_internal.h"

namespace fw {

// --- light, depth and motion ---

float App::ease(ImGuiID id, float target, float rate) {
    auto it = eased_.find(id);
    if (it == eased_.end()) {
        // First seen: where it's wanted, so nothing fades in just for
        // having been drawn.
        eased_[id] = target;
        return target;
    }
    float& v = it->second;
    float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    v += (target - v) * std::min(1.0f, dt * rate);
    if (std::fabs(target - v) < 0.01f) v = target;
    else moving_ = true;
    return v;
}

void App::popupFade(const char* name) {
    // How far in it is: nothing while it's shut (popupClosed), then
    // popupBegun brings it up frame by frame.
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (0.25f + 0.75f * eased_[ImHashStr(name)]));
}

void App::popupClosed(const char* name) {
    ImGui::PopStyleVar();
    eased_[ImHashStr(name)] = 0;
}

void App::popupBegun(const char* name) {
    if (name) ease(ImHashStr(name), 1, 22);
    // A soft shadow round it, and a line of light along its top edge.
    const float k = scale_, fade = ImGui::GetStyle().Alpha;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 a = ImGui::GetWindowPos(), b(a.x + ImGui::GetWindowSize().x, a.y + ImGui::GetWindowSize().y);
    dl->PushClipRectFullScreen();
    fx::Shadow(dl, a, b, 30 * k, ShadowOf(state_.theme) * fade);
    dl->PopClipRect();
    if (state_.theme != Theme::Light) dl->AddLine(ImVec2(a.x + 1, a.y + 1.5f), ImVec2(b.x - 1, a.y + 1.5f), IM_COL32(255, 255, 255, int(16 * fade)), 1);
}

void App::floatFrame(ImDrawList* dl, ImVec2 a, ImVec2 b) {
    const Palette& p = PaletteOf(state_.theme);
    const bool light = state_.theme == Theme::Light;
    fx::Shadow(dl, a, b, 9 * scale_, ShadowOf(state_.theme) * (light ? 0.5f : 0.4f));
    dl->AddRectFilled(a, b, U32(p.paper, 0.8f));
    fx::VGradient(dl, a, b, U32(light ? p.card : p.hover, light ? 0.9f : 0.42f), U32(p.frame, light ? 0.7f : 0.45f));
    dl->AddRect(a, b, U32(p.border, 0.85f), 0, 0, 1);
    if (!light) dl->AddLine(ImVec2(a.x + 1, a.y + 1.5f), ImVec2(b.x - 1, a.y + 1.5f), IM_COL32(255, 255, 255, state_.theme == Theme::Oled ? 10 : 15), 1);
}

void App::chromeShadow(ImDrawList* dl, ImVec2 at, ImVec2 size, bool right) {
    const float k = scale_, s = ShadowOf(state_.theme) * 0.55f;
    ImU32 dark = IM_COL32(0, 0, 0, int(255 * s)), none = IM_COL32(0, 0, 0, 0);
    fx::VGradient(dl, at, ImVec2(at.x + size.x, at.y + 9 * k), dark, none);
    if (right) fx::HGradient(dl, ImVec2(at.x + size.x - 12 * k, at.y), ImVec2(at.x + size.x, at.y + size.y), none, dark);
}

float App::keycaps(ImDrawList* dl, ImVec2 at, const char* keys, bool measure) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, fade = ImGui::GetStyle().Alpha;
    const float fs = ImGui::GetFontSize(), h = fs + 6 * k, pad = 6 * k;
    // "Ctrl+L, F9" is two keys; "H S B V" and "+ / -" are a key each.
    float x = at.x;
    const char* s = keys;
    bool first = true;
    while (*s) {
        const char* e = s;
        bool comma = false;
        while (*e && *e != ' ' && !(e[0] == ',' && e[1] == ' ')) e++;
        const char* next = e;
        if (*next == ',') {
            comma = true;
            next += 2;
        } else if (*next == ' ') {
            next++;
            if (next[0] == '/' && next[1] == ' ') next += 2;
        }
        if (e > s) {
            if (!first) x += 4 * k;
            first = false;
            float w = std::max(ImGui::CalcTextSize(s, e).x + pad * 2, h);
            if (!measure) {
                ImVec2 a(std::round(x), std::round(at.y)), b(std::round(x + w), std::round(at.y + h));
                // A cap: lit from above, a darker foot under it.
                dl->AddRectFilled(ImVec2(a.x, a.y + 1), ImVec2(b.x, b.y + 1.5f * k), fx::Blend(U32(p.border, fade), IM_COL32(0, 0, 0, int(255 * fade)), state_.theme == Theme::Light ? 0.18f : 0.45f));
                fx::VGradient(dl, a, b, U32(p.hover, fade), U32(p.frame, fade));
                dl->AddRect(a, b, U32(p.border, fade), 0, 0, 1);
                dl->AddText(ImVec2(std::round(x + (w - ImGui::CalcTextSize(s, e).x) / 2), std::round(at.y + 3 * k)), U32(p.text, 0.92f * fade), s, e);
            }
            x += w;
            if (comma) x += 5 * k;
        }
        s = next;
    }
    return x - at.x;
}

bool App::stepButton(const char* id, bool plus, bool enabled, const char* tip) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, fade = ImGui::GetStyle().Alpha, s = ImGui::GetFrameHeight();
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);  // held, it keeps stepping
    bool clicked = ImGui::InvisibleButton(id, ImVec2(s, s));
    ImGui::PopItemFlag();
    const bool hov = ImGui::IsItemHovered() && enabled, held = ImGui::IsItemActive() && enabled;
    const float lit = ease(ImGui::GetItemID(), hov ? 1.0f : 0.0f, 20);
    ImGui::EndDisabled();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 a(std::round(at.x), std::round(at.y)), b(a.x + std::round(s), a.y + std::round(s));
    // A small key: lit from above, brighter under the pointer.
    fx::VGradient(dl, a, b, fx::Blend(U32(p.frame, fade), U32(p.hover, fade), held ? 0.3f : 0.55f + 0.45f * lit), fx::Blend(U32(p.frame, fade), U32(p.hover, fade), held ? 0.6f : lit * 0.6f));
    dl->AddRect(a, b, fx::Blend(U32(p.border, fade), U32(p.muted, fade), lit * 0.5f), 0, 0, 1);
    // The sign, on whole pixels.
    const ImU32 col = enabled ? U32(p.text, (0.75f + 0.25f * lit) * fade) : U32(p.muted, 0.45f * fade);
    const float half = std::round(4.5f * k), t = std::max(1.0f, std::round(1.5f * k)), odd = float(int(t) & 1) / 2;
    ImVec2 c(std::floor((a.x + b.x) / 2) + odd, std::floor((a.y + b.y) / 2) + odd + (held ? std::round(k) : 0));
    dl->AddRectFilled(ImVec2(c.x - half, c.y - t / 2), ImVec2(c.x + half, c.y + t / 2), col);
    if (plus) dl->AddRectFilled(ImVec2(c.x - t / 2, c.y - half), ImVec2(c.x + t / 2, c.y + half), col);
    tooltip(tip);
    return clicked && enabled;
}

bool App::slider(const char* id, float* v, float lo, float hi, float width, ImU32 fill, float from) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, h = ImGui::GetFrameHeight();
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(std::max(width, 20 * k), h));
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    if (held) panBlocked_ = true;  // a finger on it slides it, not the page
    const float grabW = 9 * k, run = std::max(1.0f, width - grabW);
    bool changed = false;
    // A double-click is the caller's (it resets the value): the drag
    // waits for the button to come up again.
    if (held && ImGui::GetIO().MouseClickedLastCount[0] < 2) {
        float t = std::clamp((ImGui::GetIO().MousePos.x - at.x - grabW / 2) / run, 0.0f, 1.0f);
        float nv = lo + (hi - lo) * t;
        if (nv != *v) {
            *v = nv;
            changed = true;
        }
    }
    const float lit = ease(ImGui::GetItemID(), hov || held ? 1.0f : 0.0f);
    const float t = std::clamp((*v - lo) / (hi - lo), 0.0f, 1.0f);
    const float y = std::round(at.y + h / 2), gx = std::round(at.x + t * run);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // The track, sunk a little; what's below the grab filled in.
    ImU32 track = fx::Blend(U32(p.frame), IM_COL32(0, 0, 0, 255), state_.theme == Theme::Light ? 0.08f : 0.3f);
    dl->AddRectFilled(ImVec2(at.x, y - 2 * k), ImVec2(at.x + width, y + 2 * k), track);
    if (std::isnan(from)) {
        if (gx > at.x) dl->AddRectFilled(ImVec2(at.x, y - 2 * k), ImVec2(gx + grabW / 2, y + 2 * k), fx::Fade(fill, 0.55f + 0.4f * lit));
    } else {
        // Filled out from a resting value (the middle of a pan), which
        // has a notch.
        const float f0 = std::round(at.x + std::clamp((from - lo) / (hi - lo), 0.0f, 1.0f) * run + grabW / 2), gc = gx + grabW / 2;
        dl->AddRectFilled(ImVec2(f0, y - 5 * k), ImVec2(f0 + 1, y + 5 * k), U32(p.muted, 0.7f));
        if (std::fabs(gc - f0) >= 1) dl->AddRectFilled(ImVec2(std::min(f0, gc), y - 2 * k), ImVec2(std::max(f0, gc), y + 2 * k), fx::Fade(fill, 0.55f + 0.4f * lit));
    }
    // The grab: a small raised bar.
    ImVec2 ga(gx, y - 8 * k), gb(gx + grabW, y + 8 * k);
    fx::Halo(dl, ga, gb, 5 * k, IM_COL32(0, 0, 0, int(255 * ShadowOf(state_.theme) * 0.6f)));
    ImU32 top = fx::Blend(U32(p.muted), U32(p.text), 0.55f + 0.45f * lit), foot = fx::Blend(U32(p.muted), U32(p.text), 0.2f + 0.45f * lit);
    if (state_.theme == Theme::Light) top = U32(p.card), foot = fx::Blend(U32(p.card), U32(p.border), 0.6f);
    fx::VGradient(dl, ga, gb, top, foot);
    if (state_.theme == Theme::Light) dl->AddRect(ga, gb, fx::Blend(U32(p.staff), U32(p.accent), held ? 1.0f : lit * 0.6f), 0, 0, 1);
    else if (held) dl->AddRect(ga, gb, U32(p.accent), 0, 0, 1);
    return changed;
}

// colourPick is a swatch of a colour the highway views draw in, with its
// name beside it; clicked, it opens a picker, and the colour picked there
// is kept in the settings under key, until "Default" takes it back.
void App::colourPick(const std::string& key, ImVec4 now, const char* name) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, box = std::round(18 * k);
    ImGui::PushID(key.c_str());
    ImGui::BeginGroup();
    ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = std::max(box, ImGui::GetFrameHeight());
    if (ImGui::InvisibleButton("##sw", ImVec2(box + 7 * k + ImGui::CalcTextSize(name).x, h))) ImGui::OpenPopup("pick");
    const bool hot = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 a(std::round(at.x), std::round(at.y + (h - box) / 2)), b(a.x + box, a.y + box);
    fx::VGradient(dl, a, b, fx::Blend(U32(now), IM_COL32(255, 255, 255, 255), 0.2f), U32(now));
    dl->AddRect(a, b, hot ? U32(p.text) : U32(p.staff), 3 * k, 0, 1);
    if (state_.colours.count(key)) dl->AddCircleFilled(ImVec2(b.x - 1, a.y + 1), 2.5f * k, U32(p.accent));  // picked, not the default
    ImVec2 ts = ImGui::CalcTextSize(name);
    dl->AddText(ImVec2(b.x + 7 * k, std::round(at.y + (h - ts.y) / 2)), hot ? U32(p.text) : fx::Blend(U32(p.text), U32(p.muted), 0.35f), name);
    ImGui::EndGroup();
    if (ImGui::BeginPopup("pick")) {
        float c[3] = {now.x, now.y, now.z};
        ImGui::SetNextItemWidth(190 * k);
        if (ImGui::ColorPicker3("##p", c, ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_DisplayHex))
            state_.colours[key] = HexOf(ImVec4(c[0], c[1], c[2], 1));
        ImGui::BeginDisabled(!state_.colours.count(key));
        if (ImGui::Button("Default")) state_.colours.erase(key);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Done")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

// colourGrid lays colourPicks out in rows, under the presets for the set
// (a row for each kind: Distinct, Fancy, Subtle): each item is its key,
// and its colour now with its name; then "Default colours" if any is
// picked. A preset clears the colours picked one by one in the set.
void App::colourGrid(const std::vector<std::pair<std::string, std::pair<ImVec4, std::string>>>& items, int perRow, ColourSet set) {
    const float k = scale_;
    const std::string presetKey = PresetKey(set);
    auto pr = state_.colours.find(presetKey);
    const std::string current = pr == state_.colours.end() ? "" : pr->second;
    float labelW = 0;
    for (const auto& g : ColourPresets()) labelW = std::max(labelW, ImGui::CalcTextSize(g.name).x);
    for (const auto& g : ColourPresets()) {
        const float y = ImGui::GetCursorPosY();
        const float x = ImGui::GetCursorPosX();
        ImGui::SetCursorPosY(y + (ImGui::GetFrameHeight() - ImGui::GetTextLineHeight()) / 2);
        ImGui::TextDisabled("%s", g.name);
        ImGui::SetCursorPos(ImVec2(x + labelW + 12 * k, y));
        for (size_t i = 0; i < g.presets.size(); i++) {
            const ColourPreset& p = g.presets[i];
            if (i) ImGui::SameLine(0, 4 * k);
            const std::string label = std::string(p.name) + "##preset" + presetKey;
            if (pill(label.c_str(), current == p.key)) {
                for (const auto& it : items) state_.colours.erase(it.first);
                state_.colours[presetKey] = p.key;
            }
            // Its colours, small, under the pointer.
            if (ImGui::IsItemHovered()) {
                const ChosenColours pc = PresetColours(p, state_.theme == Theme::Light);
                ImGui::BeginTooltip();
                ImDrawList* dl = ImGui::GetWindowDrawList();
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const float sw = 14 * k;
                for (int s = 0; s < 8; s++)
                    dl->AddRectFilled(ImVec2(at.x + float(s) * (sw + 3 * k), at.y), ImVec2(at.x + float(s) * (sw + 3 * k) + sw, at.y + sw),
                                      U32(ColourOf(unsigned(pc.strings[7 - s]))), 3 * k);
                ImGui::Dummy(ImVec2(8 * (sw + 3 * k), sw));
                ImGui::EndTooltip();
            }
        }
    }
    ImGui::Dummy(ImVec2(0, 2 * k));
    float colW = 0;
    for (const auto& it : items) colW = std::max(colW, 18 * k + 7 * k + ImGui::CalcTextSize(it.second.second.c_str()).x + 14 * k);
    const float x0 = ImGui::GetCursorPosX();
    bool any = !current.empty();
    for (size_t i = 0; i < items.size(); i++) {
        if (i % size_t(perRow)) ImGui::SameLine(x0 + colW * float(i % size_t(perRow)));
        colourPick(items[i].first, items[i].second.first, items[i].second.second.c_str());
        any = any || state_.colours.count(items[i].first);
    }
    if (any && pill("Default colours##dc", false, "Back to the colours they came in")) {
        for (const auto& it : items) state_.colours.erase(it.first);
        state_.colours.erase(presetKey);
    }
}

bool App::check(const char* label, bool* v) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, fade = ImGui::GetStyle().Alpha, box = std::round(18 * k);
    ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true), at = ImGui::GetCursorScreenPos();
    const float h = std::max(box, ImGui::GetFrameHeight());
    bool clicked = ImGui::InvisibleButton(label, ImVec2(box + (ts.x > 0 ? 9 * k + ts.x : 0), h));
    if (clicked) *v = !*v;
    ImGuiID item = ImGui::GetItemID();
    const float lit = ease(item, ImGui::IsItemHovered() ? 1.0f : 0.0f, 20), on = ease(item + 1, *v ? 1.0f : 0.0f, 18);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 a(std::round(at.x), std::round(at.y + (h - box) / 2)), b(a.x + box, a.y + box);
    dl->AddRectFilled(a, b, fx::Blend(U32(p.frame, fade), U32(p.hover, fade), lit));
    if (on > 0) {
        // Ticked: filled with the accent, lit from above.
        fx::VGradient(dl, a, b, fx::Blend(U32(p.accent, on * fade), IM_COL32(255, 255, 255, int(255 * on * fade)), 0.18f), U32(p.accent, on * fade));
        drawIcon(dl, Icon::Tick, ImVec2(a.x + box / 2, a.y + box / 2), box * 0.36f * (0.6f + 0.4f * on), U32(p.accentText, on * fade));
    }
    dl->AddRect(a, b, fx::Blend(fx::Blend(U32(p.staff, fade), U32(p.muted, fade), lit), U32(p.accent, fade), on), 0, 0, 1);
    if (ts.x > 0) dl->AddText(ImVec2(b.x + 9 * k, std::round(at.y + (h - ts.y) / 2)), U32(p.text, fade), label, ImGui::FindRenderedTextEnd(label));
    return clicked;
}

// --- buttons ---

void App::separator() {
    ImGui::SameLine(0, 7 * scale_);
    ImVec2 p = ImGui::GetCursorScreenPos();
    // A hairline that fades out at both ends.
    ImU32 c = U32(PaletteOf(state_.theme).border), none = c & ~IM_COL32_A_MASK;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float x = std::round(p.x), y0 = p.y + 4 * scale_, y1 = p.y + 28 * scale_, ym = (y0 + y1) / 2;
    fx::VGradient(dl, ImVec2(x, y0), ImVec2(x + 1, ym), none, c);
    fx::VGradient(dl, ImVec2(x, ym), ImVec2(x + 1, y1), c, none);
    ImGui::Dummy(ImVec2(1, 1));
    ImGui::SameLine(0, 7 * scale_);
}

void App::tooltip(const char* text) {
    if (!text) return;
    bool show = false;
    if (touch_) {
        // A finger has no hover: the tip shows while it's held still on
        // the item, and then letting go doesn't press it.
        const ImGuiIO& io = ImGui::GetIO();
        const ImGuiID id = ImGui::GetItemID();
        const ImVec2 moved = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0);
        if (ImGui::IsItemActive() && !panning_ && !dragging_ && io.MouseDownDuration[0] > 0.45f &&
            std::fabs(moved.x) + std::fabs(moved.y) < 10 * scale_) {
            heldTip_ = id;
            ImGui::ClearActiveID();
        }
        show = id != 0 && heldTip_ == id && io.MouseDown[0];
    } else {
        show = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled);
    }
    if (show) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(9 * scale_, 6 * scale_));
        // Never dimmed, even on a button that's switched off.
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1.0f);
        if (ImGui::BeginTooltip()) {
            popupBegun();
            ImGui::TextUnformatted(text);
            ImGui::EndTooltip();
        }
        ImGui::PopStyleVar(2);
    }
}

// zoomControl is the score's zoom: a step down, the zoom (which, clicked,
// goes back to 100%) and a step up.
// (Bigger for a finger: the buttons are 28 points square on a touch screen.)
float App::zoomControlHeight() const { return touch_ ? std::max(ImGui::GetFrameHeight(), std::round(28 * scale_)) : ImGui::GetFrameHeight(); }

float App::zoomControlWidth() const {
    const ImGuiStyle& st = ImGui::GetStyle();
    return 2 * zoomControlHeight() + ImGui::CalcTextSize("250%").x + 2 * st.FramePadding.x + 2 * 4 * scale_;
}

void App::zoomControl(const char* id) {
    const float k = scale_;
    ImGui::PushID(id);
    const float bh = zoomControlHeight();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, (bh - ImGui::GetFontSize()) / 2));
    auto setZoom = [&](float z) {
        // Steps of a tenth, landing on 100% on the way past it.
        if ((state_.zoom < 1 && z > 1) || (state_.zoom > 1 && z < 1) || std::fabs(z - 1) < 0.03f) z = 1;
        state_.zoom = std::clamp(z, kZoomMin, kZoomMax);
    };
    if (stepButton("##zout", false, state_.zoom > kZoomMin + 1e-3f, "Zoom out (Ctrl+-)")) setZoom(state_.zoom / 1.1f);
    ImGui::SameLine(0, 4 * k);
    char z[16];
    std::snprintf(z, sizeof z, "%d%%##zoom", int(std::lround(state_.zoom * 100)));
    const float tw = ImGui::CalcTextSize("250%").x + 2 * ImGui::GetStyle().FramePadding.x;
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    if (ImGui::Button(z, ImVec2(tw, ImGui::GetFrameHeight()))) state_.zoom = 1;
    ImGui::PopStyleColor();
    tooltip("The score's zoom: click for 100% (Ctrl+0)");
    ImGui::SameLine(0, 4 * k);
    if (stepButton("##zin", true, state_.zoom < kZoomMax - 1e-3f, "Zoom in (Ctrl+=)")) setZoom(state_.zoom * 1.1f);
    ImGui::PopStyleVar();
    ImGui::PopID();
}

bool App::iconButton(const char* id, Icon icon, bool active, const char* tip, bool enabled) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, s = 32 * k, fade = ImGui::GetStyle().Alpha;
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    bool clicked = ImGui::InvisibleButton(id, ImVec2(s, s));
    bool hov = ImGui::IsItemHovered() && enabled, held = ImGui::IsItemActive() && enabled;
    ImGuiID item = ImGui::GetItemID();
    ImGui::EndDisabled();
    // Hover and being switched on both come up over a moment.
    const float lit = ease(item, hov ? 1.0f : 0.0f, 20), on = ease(item + 1, active ? 1.0f : 0.0f, 14);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 b(at.x + s, at.y + s);
    if (lit > 0) dl->AddRectFilled(at, b, U32(p.hover, lit * (held ? 1.0f : 0.8f) * (1 - 0.6f * on) * fade));
    if (on > 0) {
        // On: a wash of the accent, deeper towards a line of it underneath.
        fx::VGradient(dl, at, b, U32(p.accent, 0.05f * on * fade), U32(p.accent, (0.2f + 0.06f * lit) * on * fade));
        float inset = (1 - on) * s * 0.3f + 5 * k;
        dl->AddRectFilled(ImVec2(at.x + inset, b.y - std::max(1.0f, std::round(2 * k))), ImVec2(b.x - inset, b.y), U32(p.accent, on * fade));
    }
    ImU32 col = !enabled ? U32(p.muted, 0.5f * fade) : fx::Blend(U32(p.text, (0.68f + 0.32f * lit) * fade), U32(p.accent, fade), on);
    ImVec2 c(std::round(at.x + s / 2), std::round(at.y + s / 2) + (held ? std::round(1 * k) : 0));
    drawIcon(dl, icon, c, 8 * k, col);
    tooltip(tip);
    return clicked && enabled;
}

bool App::pill(const char* label, bool active, const char* tip) {
    const Palette& p = PaletteOf(state_.theme);
    // Flat and quiet, as kitchensink's: no fill until hovered, muted text,
    // and a faint accent wash with accent text when on.
    const float k = scale_, fade = ImGui::GetStyle().Alpha;
    ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    ImVec2 size(ts.x + 20 * k, ts.y + 14 * k), at = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(label, size);
    bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImGuiID item = ImGui::GetItemID();
    const float lit = ease(item, hov ? 1.0f : 0.0f, 20), on = ease(item + 1, active ? 1.0f : 0.0f, 14);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 b(at.x + size.x, at.y + size.y);
    if (lit > 0) dl->AddRectFilled(at, b, U32(p.hover, lit * (held ? 1.0f : 0.8f) * (1 - 0.7f * on) * fade));
    if (on > 0) fx::VGradient(dl, at, b, U32(p.accent, (0.1f + 0.04f * lit) * on * fade), U32(p.accent, (0.2f + 0.06f * lit) * on * fade));
    ImU32 col = fx::Blend(fx::Blend(U32(p.muted, fade), U32(p.text, fade), lit * 0.8f), U32(p.accent, fade), on);
    dl->AddText(ImVec2(std::round(at.x + 10 * k), std::round(at.y + 7 * k) + (held ? std::round(1 * k) : 0)), col, label, ImGui::FindRenderedTextEnd(label));
    tooltip(tip);
    return clicked;
}

void App::drawIcon(ImDrawList* dl, Icon icon, ImVec2 c, float s, ImU32 col) {
    // Upright and level strokes are whole pixels wide on whole pixels, so
    // they're crisp; slanted and curved ones are smoothed.
    const float t = std::max(1.3f, 1.5f * scale_), tw = std::max(1.0f, std::round(1.5f * scale_));
    auto L = [&](float x0, float y0, float x1, float y1) { dl->AddLine(ImVec2(c.x + x0 * s, c.y + y0 * s), ImVec2(c.x + x1 * s, c.y + y1 * s), col, t); };
    auto H = [&](float x0, float x1, float y, float th) {
        float yy = std::round(c.y + y * s - th / 2);
        dl->AddRectFilled(ImVec2(std::round(c.x + x0 * s), yy), ImVec2(std::round(c.x + x1 * s), yy + th), col);
    };
    auto V = [&](float x, float y0, float y1, float th) {
        float xx = std::round(c.x + x * s - th / 2);
        dl->AddRectFilled(ImVec2(xx, std::round(c.y + y0 * s)), ImVec2(xx + th, std::round(c.y + y1 * s)), col);
    };
    auto box = [&](float x0, float y0, float x1, float y1, float rounding, float th) {
        ImVec2 a(std::round(c.x + x0 * s), std::round(c.y + y0 * s)), b(std::round(c.x + x1 * s), std::round(c.y + y1 * s));
        float off = int(th) % 2 == 0 ? 0.5f : 0.0f;  // AddRect draws half a pixel in, right for odd widths
        dl->AddRect(ImVec2(a.x + off, a.y + off), ImVec2(b.x - off, b.y - off), col, rounding, 0, th);
    };
    auto fill = [&](float x0, float y0, float x1, float y1, float rounding = 0) {
        dl->AddRectFilled(ImVec2(std::round(c.x + x0 * s), std::round(c.y + y0 * s)), ImVec2(std::round(c.x + x1 * s), std::round(c.y + y1 * s)), col, rounding);
    };
    auto P = [&](float x, float y) { return ImVec2(c.x + x * s, c.y + y * s); };
    // An arrowhead with its point at tip, facing along (dx, dy).
    auto head = [&](ImVec2 tip, float dx, float dy, float size) {
        float len = std::sqrt(dx * dx + dy * dy);
        dx /= len, dy /= len;
        ImVec2 back(tip.x - dx * size * s, tip.y - dy * size * s);
        dl->AddTriangleFilled(tip, ImVec2(back.x - dy * size * 0.62f * s, back.y + dx * size * 0.62f * s),
                              ImVec2(back.x + dy * size * 0.62f * s, back.y - dx * size * 0.62f * s), col);
    };
    switch (icon) {
    case Icon::Open: {
        // A folder: its tab, then its front.
        ImVec2 tab[4] = {P(-0.95f, -0.4f), P(-0.95f, -0.85f), P(-0.25f, -0.85f), P(0.05f, -0.5f)};
        dl->AddPolyline(tab, 4, col, 0, t);
        box(-1, -0.5f, 1, 0.85f, 2 * scale_, tw);
        break;
    }
    case Icon::Download: {
        // An arrow down into a tray.
        dl->AddLine(P(0, -0.95f), P(0, 0.35f), col, t);
        ImVec2 head[3] = {P(-0.5f, -0.15f), P(0, 0.38f), P(0.5f, -0.15f)};
        dl->AddPolyline(head, 3, col, 0, t);
        ImVec2 tray[4] = {P(-0.9f, 0.3f), P(-0.9f, 0.9f), P(0.9f, 0.9f), P(0.9f, 0.3f)};
        dl->AddPolyline(tray, 4, col, 0, t);
        break;
    }
    case Icon::Save:
        box(-0.9f, -0.9f, 0.9f, 0.9f, 2 * scale_, tw);
        box(-0.45f, -0.9f, 0.4f, -0.3f, 0, tw);
        box(-0.5f, 0.15f, 0.5f, 0.9f, 0, tw);
        break;
    case Icon::Play: dl->AddTriangleFilled(P(-0.6f, -0.9f), P(0.9f, 0), P(-0.6f, 0.9f), col); break;
    case Icon::Pause:
        fill(-0.75f, -0.85f, -0.2f, 0.85f, 1.5f * scale_);
        fill(0.2f, -0.85f, 0.75f, 0.85f, 1.5f * scale_);
        break;
    case Icon::Stop: fill(-0.75f, -0.75f, 0.75f, 0.75f, 2 * scale_); break;
    case Icon::Start:
        fill(-0.9f, -0.8f, -0.55f, 0.8f);
        dl->AddTriangleFilled(P(0.8f, -0.8f), P(-0.5f, 0), P(0.8f, 0.8f), col);
        break;
    case Icon::Loop: {
        // Round and back to the start: most of a circle, with an arrowhead.
        const float r = 0.78f * s, a0 = 0.45f, a1 = 5.35f;
        dl->PathArcTo(c, r, a0, a1, 20);
        dl->PathStroke(col, 0, t);
        ImVec2 end(c.x + r * std::cos(a1), c.y + r * std::sin(a1));
        head(ImVec2(end.x - std::sin(a1) * 0.42f * s, end.y + std::cos(a1) * 0.42f * s), -std::sin(a1), std::cos(a1), 0.62f);
        break;
    }
    case Icon::Metronome: {
        ImVec2 body[4] = {P(-0.72f, 0.9f), P(-0.28f, -0.9f), P(0.28f, -0.9f), P(0.72f, 0.9f)};
        dl->AddPolyline(body, 4, col, ImDrawFlags_Closed, t);
        L(0, 0.5f, 0.62f, -0.72f);
        break;
    }
    case Icon::CountIn: {
        for (int i = 0; i < 4; i++) dl->AddCircleFilled(ImVec2(c.x - 0.78f * s + i * 0.52f * s, c.y), 0.17f * s + (i == 0 ? 0.09f * s : 0), col, 12);
        break;
    }
    case Icon::More:
        for (int i = -1; i <= 1; i++) dl->AddCircleFilled(ImVec2(c.x, c.y + i * 0.62f * s), 0.19f * s, col, 12);
        break;
    case Icon::Mixer:
        for (int i = -1; i <= 1; i++) {
            V(i * 0.62f, -0.9f, 0.9f, tw > 1 ? tw - 1 : 1);
            float y = i == -1 ? 0.3f : i == 0 ? -0.4f : 0.1f;
            fill(i * 0.62f - 0.27f, y - 0.17f, i * 0.62f + 0.27f, y + 0.17f, 1);
        }
        break;
    case Icon::Page:
        for (int i = 0; i < 3; i++) H(-0.9f, 0.9f, -0.7f + i * 0.7f, tw);
        break;
    case Icon::Line:
        H(-1, 0.7f, 0, tw);
        head(P(1.05f, 0), 1, 0, 0.5f);
        V(-1, -0.6f, 0.6f, tw);
        break;
    case Icon::Theme:
        dl->AddCircle(c, 0.85f * s, col, 24, t);
        dl->PathArcTo(c, 0.85f * s, -1.5708f, 1.5708f, 14);
        dl->PathFillConvex(col);
        break;
    case Icon::Edit: {
        // A pencil, point down and to the left.
        ImVec2 body[5] = {P(-0.92f, 0.92f), P(-0.78f, 0.3f), P(0.42f, -0.9f), P(0.9f, -0.42f), P(-0.3f, 0.78f)};
        dl->AddPolyline(body, 5, col, ImDrawFlags_Closed, t);
        dl->AddLine(P(0.12f, -0.6f), P(0.6f, -0.12f), col, t * 0.85f);
        break;
    }
    case Icon::Undo:
    case Icon::Redo: {
        // An arrow bent back over the top, its head at the lower end.
        const float d = icon == Icon::Undo ? 1.0f : -1.0f, r = 0.72f * s;
        ImVec2 o(c.x + d * 0.08f * s, c.y + 0.22f * s);
        if (icon == Icon::Undo) dl->PathArcTo(o, r, 3.14159f, 6.9f, 16);
        else dl->PathArcTo(o, r, -3.758f, 0.0f, 16);
        dl->PathStroke(col, 0, t);
        head(ImVec2(o.x - d * r, o.y + 0.5f * s), 0, 1, 0.62f);
        break;
    }
    case Icon::Help: {
        ImFont* f = scoreBold_ ? scoreBold_ : ImGui::GetFont();
        ImVec2 ts = f->CalcTextSizeA(18 * scale_, 1e9f, 0, "?");
        dl->AddText(f, 18 * scale_, ImVec2(std::round(c.x - ts.x / 2), std::round(c.y - ts.y / 2)), col, "?");
        break;
    }
    case Icon::Minimise: H(-0.6f, 0.6f, 0, 1); break;
    case Icon::Maximise: box(-0.55f, -0.55f, 0.55f, 0.55f, 0, 1); break;
    case Icon::Restore:
        box(-0.6f, -0.35f, 0.35f, 0.6f, 0, 1);
        H(-0.35f, 0.6f, -0.55f, 1);
        V(0.55f, -0.6f, 0.35f, 1);
        break;
    case Icon::Close:
        dl->AddLine(P(-0.55f, -0.55f), P(0.55f, 0.55f), col, 1.1f);
        dl->AddLine(P(-0.55f, 0.55f), P(0.55f, -0.55f), col, 1.1f);
        break;
    case Icon::Search:
        dl->AddCircle(P(-0.15f, -0.15f), 0.62f * s, col, 20, t);
        dl->AddLine(P(0.32f, 0.32f), P(0.92f, 0.92f), col, t * 1.15f);
        break;
    case Icon::Tick: {
        ImVec2 pts[3] = {P(-0.7f, 0.05f), P(-0.2f, 0.55f), P(0.75f, -0.5f)};
        dl->AddPolyline(pts, 3, col, 0, t * 1.2f);
        break;
    }
    case Icon::Settings: {
        // A cog: eight stubby teeth round a thick ring.
        for (int i = 0; i < 8; i++) {
            const float a = (float(i) + 0.5f) * 0.7853982f, cx = std::cos(a), cy = std::sin(a);
            dl->AddLine(P(cx * 0.6f, cy * 0.6f), P(cx * 1.02f, cy * 1.02f), col, 0.36f * s);
        }
        dl->AddCircle(c, 0.56f * s, col, 24, 0.3f * s);
        break;
    }
    case Icon::FullScreen: {
        // Four corners, pushed out: fine lines on whole pixels, as the
        // window buttons beside it.
        const float e = std::round(0.6f * s), arm = std::round(0.4f * s);
        for (int i = 0; i < 4; i++) {
            const float sx = i & 1 ? 1.0f : -1.0f, sy = i & 2 ? 1.0f : -1.0f;
            const ImVec2 corner(c.x + 0.5f + sx * e, c.y + 0.5f + sy * e);
            const ImVec2 pts[3] = {ImVec2(corner.x - sx * arm, corner.y), corner, ImVec2(corner.x, corner.y - sy * arm)};
            dl->AddPolyline(pts, 3, col, 0, 1);
        }
        break;
    }
    case Icon::Warn:
        fill(-0.12f, -0.7f, 0.12f, 0.2f, 1);
        dl->AddCircleFilled(P(0, 0.62f), 0.16f * s, col, 10);
        break;
    }
}

}  // namespace fw
