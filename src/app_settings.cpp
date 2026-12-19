// Settings (Ctrl+,): the sound delay and its test by ear, the theme, full
// screen and the folders the open dialog searches; and what those set
// that the rest of the app asks for: the position as it's heard, the
// library's folders, full screen.
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app_internal.h"
#include "fx.h"
#include "imgui_internal.h"

namespace fw {

// --- what the settings set ---

double App::heardPosition(double pos) {
    // Not asked last frame: playing has just started, and nothing of it
    // has been heard yet.
    const int frame = ImGui::GetFrameCount();
    if (frame > heardFrame_ + 1) heard_.Clear();
    heardFrame_ = frame;
    return heard_.Shown(now_, pos, player_.Latency() + state_.audioDelay / 1000.0, speed_);
}

std::vector<std::string> App::libraryDirs() const { return state_.Library(plat_->LibraryDirs()); }

void App::AddLibraryFolder(const std::string& path) {
    if (path.empty()) return;
    if (!state_.AddLibraryDir(path, plat_->LibraryDirs())) {
        message("That folder is searched already");
        return;
    }
    Rescan();
    SaveSettings();
}

void App::setFullScreen(bool on) {
    if (plat_->FullScreen() == on) return;
    plat_->SetFullScreen(on);
    // The title bar goes, and its buttons with it: say how to get back
    // (a browser says so itself), until that's been done.
    static const char* const hint = "Full screen: F11 or Esc leaves it";
    if (on && plat_->WindowButtons()) message(hint);
    else if (!on && toast_ == hint) toastAt_ = -10;
}

// --- the delay test ---

void App::setDelayTest(bool on) {
    if (on) player_.Pause();
    player_.SetTestClick(on);
    testShown_ = 0;
    taps_.clear();
    tapAt_ = -10;
}

// delayTest draws the test while its click runs: a ball that lands as
// each click should be heard, given the delay set, so the slider can be
// moved until eye and ear agree; and takes taps along to the click (the
// space bar, or a click on it), which set the delay themselves.
void App::delayTest(float width) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, fade = ImGui::GetStyle().Alpha, h = 78 * k;
    const bool light = state_.theme == Theme::Light;
    // The click's clock, run on smoothly between the audio thread's
    // updates as the song's position is.
    const double dt = std::clamp(double(ImGui::GetIO().DeltaTime), 0.0, 0.1), clock = player_.TestClock();
    testShown_ += dt;
    if (std::fabs(clock - testShown_) > 0.15) testShown_ = clock;
    else testShown_ += (clock - testShown_) * std::min(1.0, dt * 10);
    moving_ = true;
    const double beat = Player::kTestBeat;
    // What's heard now: behind the clock by the output's own latency and
    // the delay being set.
    const double heard = testShown_ - player_.Latency() - state_.audioDelay / 1000.0;

    ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##tap", ImVec2(width, h));
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (clicked || ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
        // The tap was made some time in the frame before this one.
        taps_.push_back(testShown_ - dt / 2 - player_.Latency());
        if (taps_.size() > 8) taps_.erase(taps_.begin());
        tapAt_ = now_;
        if (taps_.size() >= 4) state_.audioDelay = TapDelay(taps_, beat, kDelayMin, kDelayMax);
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 a(std::round(at.x), std::round(at.y)), b(std::round(at.x + width), std::round(at.y + h));
    // Sunk into the window, as the toolbar's position display is.
    ImU32 well = state_.theme == Theme::Oled ? U32(p.bg, fade) : fx::Blend(U32(p.card, fade), IM_COL32(0, 0, 0, int(255 * fade)), light ? 0.05f : 0.3f);
    dl->AddRectFilled(a, b, well);
    fx::VGradient(dl, ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, a.y + 5 * k), IM_COL32(0, 0, 0, int((light ? 14 : 60) * fade)), IM_COL32(0, 0, 0, 0));
    dl->AddRect(a, b, U32(p.border, 0.85f * fade), 0, 0, 1);
    // The ground, lit for a moment each time the ball lands.
    const float ground = std::round(b.y - 18 * k), cx = std::round((a.x + b.x) / 2), r = 8 * k;
    const double since = heard - std::floor(heard / beat) * beat;
    const float flash = heard >= 0 ? float(std::exp(-since / 0.09)) : 0;
    const float tapped = float(std::clamp(1 - (now_ - tapAt_) / 0.25, 0.0, 1.0));
    if (!light && flash > 0.02f) fx::Glow(dl, ImVec2(cx, ground), 70 * k, 16 * k, U32(p.accent, 0.5f * flash * fade));
    dl->AddRectFilled(ImVec2(a.x + 14 * k, ground), ImVec2(b.x - 14 * k, ground + std::max(1.0f, std::round(1.5f * k))),
                      fx::Blend(U32(p.staff, fade), U32(p.accent, fade), flash));
    // A tap: a mark under the ground where the ball lands.
    if (tapped > 0) dl->AddTriangleFilled(ImVec2(cx - 5 * k, ground + 12 * k), ImVec2(cx + 5 * k, ground + 12 * k), ImVec2(cx, ground + 5 * k), U32(p.text, tapped * fade));
    // The ball, squashed a little as it lands.
    const float up = float(Bounce(heard, beat)) * (ground - a.y - 2 * r - 8 * k), squash = 0.22f * flash;
    ImVec2 c(cx, ground - r * (1 - squash) - up);
    if (!light) fx::Glow(dl, c, r * 2.6f, r * 2.6f, U32(p.accent, 0.3f * fade));
    dl->AddEllipseFilled(c, ImVec2(r * (1 + squash), r * (1 - squash)), fx::Blend(U32(p.accent, fade), IM_COL32(255, 255, 255, int(255 * fade)), 0.25f * flash), 0, 24);
    // What the taps have come to, at the right.
    char buf[48] = "";
    if (taps_.size() >= 4) std::snprintf(buf, sizeof buf, "%d taps: %d ms", int(taps_.size()), state_.audioDelay);
    else if (!taps_.empty()) std::snprintf(buf, sizeof buf, "%d more", int(4 - taps_.size()));
    if (buf[0]) dl->AddText(ImVec2(std::round(b.x - ImGui::CalcTextSize(buf).x - 12 * k), std::round(a.y + 8 * k)), U32(p.muted, fade), buf);
}

// --- the library's folders ---

// libraryFolders lists the folders searched, each with a button to take
// it out, then one to add a folder and one to go back to the usual ones.
void App::libraryFolders(float width) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, fade = ImGui::GetStyle().Alpha, rowH = 28 * k;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const std::vector<std::string> dirs = libraryDirs();
    std::string remove;
    if (dirs.empty()) ImGui::TextDisabled("No folders: the open dialog lists only recent files.");
    for (size_t i = 0; i < dirs.size(); i++) {
        ImGui::PushID(int(i));
        ImVec2 at = ImGui::GetCursorScreenPos();
        std::error_code ec;
        const bool there = fs::is_directory(fs::u8path(dirs[i]), ec);
        ImVec2 a(std::round(at.x), std::round(at.y)), b(a.x + width, a.y + rowH);
        dl->AddRectFilled(a, b, U32(p.frame, (state_.theme == Theme::Light ? 0.7f : 0.5f) * fade));
        const float ty = std::round(a.y + (rowH - ImGui::GetFontSize()) / 2);
        const char* note = there ? "" : "not found";
        const float noteW = there ? 0 : ImGui::CalcTextSize(note).x + 10 * k;
        ImVec4 clip(a.x, a.y, b.x - rowH - noteW - 6 * k, b.y);
        dl->AddText(nullptr, 0, ImVec2(a.x + 10 * k, ty), U32(there ? p.text : p.muted, (there ? 0.9f : 1.0f) * fade), dirs[i].c_str(), nullptr, 0, &clip);
        if (!there) dl->AddText(ImVec2(b.x - rowH - noteW, ty), U32(p.muted, fade), note);
        // Out of the list: a cross at the row's end.
        ImGui::SetCursorScreenPos(ImVec2(b.x - rowH, a.y));
        if (ImGui::InvisibleButton("##out", ImVec2(rowH, rowH))) remove = dirs[i];
        const float lit = ease(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.0f : 0.0f, 20);
        if (lit > 0) dl->AddRectFilled(ImVec2(b.x - rowH, a.y), b, U32(p.hover, lit * fade));
        drawIcon(dl, Icon::Close, ImVec2(std::round(b.x - rowH / 2), std::round(a.y + rowH / 2)), 9 * k, fx::Blend(U32(p.muted, fade), U32(p.text, fade), lit));
        tooltip("Stop searching this folder (nothing is deleted)");
        ImGui::SetCursorScreenPos(ImVec2(at.x, b.y + 3 * k));
        ImGui::Dummy(ImVec2(0, 0));
        ImGui::PopID();
    }
    if (!remove.empty() && state_.RemoveLibraryDir(remove, plat_->LibraryDirs())) {
        Rescan();
        SaveSettings();
    }
    ImGui::Dummy(ImVec2(0, 3 * k));
    if (ImGui::Button("Add a folder\xE2\x80\xA6")) plat_->PickFolder();
    ImGui::SameLine(0, 8 * k);
    ImGui::BeginDisabled(!state_.libraryChosen);
    if (ImGui::Button("Usual folders")) {
        state_.libraryChosen = false;
        state_.libraryDirs.clear();
        Rescan();
        SaveSettings();
    }
    ImGui::EndDisabled();
    tooltip("Back to the folders Shredline searches to begin with");
    // How many tabs that comes to.
    char buf[48];
    if (scanned_) std::snprintf(buf, sizeof buf, files_.size() == 1 ? "%d tab" : "%d tabs", int(files_.size()));
    else std::snprintf(buf, sizeof buf, "Looking\xE2\x80\xA6");
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(buf).x));
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", buf);
}

// --- the window ---

void App::settingsWindow() {
    const float k = scale_;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    popupFade("Settings");
    const float in = eased_[ImHashStr("Settings")];
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x / 2, vp->Pos.y + vp->Size.y / 2 - 10 * (1 - in) * k), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    // In a small window it scrolls rather than run off the edges.
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(vp->Size.x - 16 * k, vp->Size.y - 16 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24 * k, 20 * k));
    if (!ImGui::BeginPopupModal("Settings", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::PopStyleVar();
        popupClosed("Settings");
        if (player_.TestClick()) setDelayTest(false);
        return;
    }
    ImGui::PopStyleVar();
    popupBegun("Settings");
    const Palette& p = PaletteOf(state_.theme);
    const float width = std::min(470 * k, vp->Size.x - 16 * k - 48 * k - ImGui::GetStyle().ScrollbarSize);
    ImGui::PushFont(title_);
    ImGui::TextUnformatted("Settings");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(width, 4 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6 * k, 7 * k));
    bool firstSection = true;
    auto section = [&](const char* name) {
        if (!firstSection) ImGui::Dummy(ImVec2(0, 6 * k));
        firstSection = false;
        ImGui::PushFont(bold_);
        ImGui::TextColored(p.accent, "%s", name);
        ImGui::PopFont();
    };
    auto note = [&](const char* text) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    };

    if (plat_->Audio()) {
        section("Instruments");
        soundFontSection(width);
    }

    // The sound delay: a slider with a step either side, and its test.
    section("Sound delay");
    note("Bluetooth headphones and some speakers play late. Set how late, and the notes are drawn to match what you hear.");
    {
        // Set by hand, it's no longer what any taps came to.
        auto setTo = [&](int ms) {
            state_.audioDelay = std::clamp(ms, kDelayMin, kDelayMax);
            taps_.clear();
        };
        const int d = state_.audioDelay;
        if (stepButton("##dlydown", false, d > kDelayMin, "5 ms less")) setTo(d - 5);
        ImGui::SameLine();
        const float valueW = ImGui::CalcTextSize("-100 ms").x;
        float f = float(d);
        const float sw = width - 2 * ImGui::GetFrameHeight() - valueW - 10 * k - 2 * ImGui::GetStyle().ItemSpacing.x;
        if (slider("##dly", &f, float(kDelayMin), float(kDelayMax), sw, U32(p.accent), 0)) setTo(int(std::lround(f / 5)) * 5);
        // A double-click: none.
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) setTo(0);
        ImGui::SameLine();
        if (stepButton("##dlyup", true, d < kDelayMax, "5 ms more")) setTo(d + 5);
        ImGui::SameLine(0, 10 * k);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%d ms", state_.audioDelay);
    }
    const bool testing = player_.TestClick();
    if (ImGui::Button(testing ? "Stop the test" : "Test by ear")) setDelayTest(!testing);
    if (player_.TestClick()) {
        delayTest(width);
        note(touch_ ? "A click plays. Tap the ball in time with it and the delay is set from your taps; or move the slider until the ball lands as each click sounds."
                    : "A click plays. Tap Space (or click the ball) in time with it and the delay is set from your taps; or move the slider until the ball lands as each click sounds.");
    } else {
        ImGui::SameLine(0, 10 * k);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("plays a click to set it by");
    }

    section(plat_->WindowButtons() ? "Window" : "Look");
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Theme");
        ImGui::SameLine(0, 12 * k);
        static const std::pair<const char*, Theme> themes[] = {{"Dark##th", Theme::Dark}, {"OLED black##th", Theme::Oled}, {"Light##th", Theme::Light}};
        for (const auto& [name, theme] : themes) {
            if (pill(name, state_.theme == theme)) state_.theme = theme;
            ImGui::SameLine(0, 0);
        }
        ImGui::NewLine();
        // (An app on a phone or tablet is always full screen.)
        if (!plat_->TouchFirst()) {
            bool full = plat_->FullScreen();
            if (check("Full screen", &full)) setFullScreen(full);
            if (!touch_) {
                ImGui::SameLine(0, 10 * k);
                ImVec2 at = ImGui::GetCursorScreenPos();
                const float capW = keycaps(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y + (ImGui::GetFrameHeight() - ImGui::GetFontSize() - 6 * k) / 2), "F11");
                ImGui::Dummy(ImVec2(capW, ImGui::GetFrameHeight()));
            }
        }
    }

    if (plat_->Folders()) {
        section("Library");
        note("The open dialog searches these folders, and the folders inside them.");
        libraryFolders(width);
    }

    ImGui::Dummy(ImVec2(0, 6 * k));
    const bool close = ImGui::Button("Close", ImVec2(100 * k, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    ImGui::PopStyleVar();
    if (close) {
        if (player_.TestClick()) setDelayTest(false);
        SaveSettings();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    ImGui::PopStyleVar();
}

}  // namespace fw
