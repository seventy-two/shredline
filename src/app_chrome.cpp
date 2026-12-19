// The window round the music: the title bar, the toolbar, the overview
// strip, the status bar, and the start screen when nothing is open.
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app_internal.h"
#include "fx.h"
#include "highwayview.h"

namespace fw {

namespace {

std::string clock(double sec) {
    if (sec < 0) sec = 0;
    int s = int(sec);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d:%02d", s / 60, s % 60);
    return buf;
}

// tuningText is a staff's strings by name, the lowest first, sharp or flat
// as FlatTuning has it.
std::string tuningText(const Staff& st) {
    const bool flat = FlatTuning(st.tuning);
    std::string out;
    for (auto it = st.tuning.rbegin(); it != st.tuning.rend(); ++it) out += std::string(out.empty() ? "" : " ") + NoteName(*it, flat);
    return out;
}

}  // namespace

// --- title bar ---

std::string App::downloadText(const std::string& what) {
    const size_t sp = what.find(' ');
    return sp == std::string::npos ? " for " + what : " " + what.substr(sp + 1) + " for " + what.substr(0, sp);
}

void App::drawMark(ImDrawList* dl, ImVec2 c, float size, float alpha) {
    const Palette& p = PaletteOf(state_.theme);
    // The outline on a 32-unit square, clockwise from the top bar's point
    // (tools/icon.py and the browser page's favicon draw the same one).
    static const float pts[6][2] = {{29.5f, 5.5f}, {15.1f, 11.0f}, {26.0f, 26.5f}, {2.5f, 26.5f}, {16.9f, 21.0f}, {6.0f, 5.5f}};
    const float u = size / 32;
    ImVec2 poly[6];
    for (int i = 0; i < 6; i++) poly[i] = ImVec2(c.x + (pts[i][0] - 16) * u, c.y + (pts[i][1] - 16) * u);
    // Lit from above: pale at the top, the accent deepening to the foot.
    const bool light = state_.theme == Theme::Light;
    ImU32 top = fx::Blend(U32(p.accent), IM_COL32_WHITE, light ? 0.12f : 0.62f), foot = fx::Blend(U32(p.accent), light ? IM_COL32_BLACK : IM_COL32(124, 77, 245, 255), light ? 0.2f : 0.55f);
    int from = dl->VtxBuffer.Size;
    dl->AddConcavePolyFilled(poly, 6, IM_COL32(255, 255, 255, int(255 * std::clamp(alpha, 0.0f, 1.0f))));
    fx::Shade(dl, from, c.y - 8 * u, c.y + 10 * u, top, foot);
}

void App::titleBar() {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, h = kTitleH * k;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    captionH_ = h;
    // The bars are lit from above: this one and the toolbar's first row
    // shade as one from the raised colour down to the window's.
    const float gap = ImGui::GetStyle().ItemSpacing.y, chromeH = (kTitleH + kToolbarH) * k + gap;
    fx::VGradient(dl, o, ImVec2(o.x + w, o.y + h + gap), U32(p.raised), fx::Blend(U32(p.raised), U32(p.bg), (h + gap) / chromeH));
    if (state_.theme == Theme::Dark) dl->AddLine(ImVec2(o.x, o.y + 0.5f), ImVec2(o.x + w, o.y + 0.5f), IM_COL32(255, 255, 255, 14), 1);
    // The mark, with a little light behind.
    ImVec2 m(std::round(o.x + 19 * k), std::round(o.y + h / 2));
    if (state_.theme != Theme::Light) fx::Glow(dl, m, 22 * k, 16 * k, U32(p.accent, 0.22f));
    drawMark(dl, m, 22 * k);
    ImGui::PushFont(bold_);
    std::string title = "Shredline";
    const float ty = std::round(o.y + (h - ImGui::GetFontSize()) / 2);
    dl->AddText(ImVec2(o.x + 36 * k, ty), U32(p.text), title.c_str());
    float x = o.x + 36 * k + ImGui::CalcTextSize(title.c_str()).x + 14 * k;
    ImGui::PopFont();
    // The song's name stops short of the window's buttons.
    const float buttonsW = 46 * k * (plat_->WindowButtons() ? 4.0f : 1.0f);
    dl->PushClipRect(o, ImVec2(o.x + w - buttonsW - 6 * k, o.y + h), true);
    if (loaded_) {
        // The artist quietly, then the song.
        std::string name = score_.title.empty() ? u8(fs::u8path(path_).stem()) : score_.title;
        if (!score_.artist.empty()) {
            std::string by = score_.artist + "  \xC2\xB7  ";
            dl->AddText(ImVec2(x, ty), U32(p.muted), by.c_str());
            x += ImGui::CalcTextSize(by.c_str()).x;
        }
        dl->AddText(ImVec2(x, ty), U32(p.text, 0.82f), name.c_str());
        x += ImGui::CalcTextSize(name.c_str()).x;
        // Unsaved changes: a dot in the accent colour.
        if (modified()) dl->AddCircleFilled(ImVec2(x + 10 * k, o.y + h / 2 + 1 * k), 3 * k, U32(p.accent), 12);
    }
    dl->PopClipRect();
    // Window buttons: full screen, then the usual three where the window
    // is the app's (not in a browser).
    const float bw = 46 * k;
    const float buttons = plat_->WindowButtons() ? 4.0f : 1.0f;
    captionButtonsX_ = w - bw * buttons;
    ImGui::SetCursorScreenPos(ImVec2(o.x + w - bw * buttons, o.y));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0);
    auto winButton = [&](const char* id, Icon icon, bool danger) {
        ImVec2 at = ImGui::GetCursorScreenPos();
        bool clicked = ImGui::InvisibleButton(id, ImVec2(bw, h));
        bool hov = ImGui::IsItemHovered();
        float lit = ease(ImGui::GetItemID(), hov ? 1.0f : 0.0f, 20);
        if (lit > 0) dl->AddRectFilled(at, ImVec2(at.x + bw, at.y + h), danger ? IM_COL32(196, 43, 28, int(255 * lit)) : U32(p.hover, lit));
        drawIcon(dl, icon, ImVec2(std::round(at.x + bw / 2), std::round(at.y + h / 2)), 10 * k,
                 danger ? fx::Blend(U32(p.text, 0.8f), IM_COL32_WHITE, lit) : U32(p.text, 0.8f + 0.2f * lit));
        ImGui::SameLine(0, 0);
        return clicked;
    };
    if (winButton("##full", Icon::FullScreen, false)) setFullScreen(true);
    tooltip("Full screen (F11)");
    if (plat_->WindowButtons()) {
        if (winButton("##min", Icon::Minimise, false)) plat_->Minimise();
        if (winButton("##max", plat_->Maximised() ? Icon::Restore : Icon::Maximise, false)) plat_->ToggleMaximise();
        if (winButton("##close", Icon::Close, true)) RequestClose();
    }
    ImGui::PopStyleVar();
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + h));
    ImGui::Dummy(ImVec2(0, 0));
}

// --- toolbar ---

void App::toolbar() {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, h = kToolbarH * k;
    ImVec2 o = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // The title bar's shading carries on down the first row.
    {
        const float above = plat_->FullScreen() ? 0 : kTitleH * k + ImGui::GetStyle().ItemSpacing.y;
        fx::VGradient(dl, o, ImVec2(o.x + w, o.y + h), fx::Blend(U32(p.raised), U32(p.bg), above / (above + h)), U32(p.bg));
    }
    ImGui::SetCursorScreenPos(ImVec2(o.x + 10 * k, o.y + (h - 32 * k) / 2));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4 * k, 4 * k));
    // A narrow window wraps the toolbar's groups onto more rows: group
    // starts the next group (width, in unscaled pixels) after a separator,
    // or on a new row if it wouldn't fit.
    int rows = 1;
    // (A phone-sized window keeps the essentials and puts the rest in a
    // menu at the end of the first row.)
    const float limit = o.x + w - 10 * k - (compact_ ? 40 : 112) * k;  // settings, theme and help stay on the first row
    auto group = [&](float width) {
        ImGui::SameLine(0, 0);
        float x = ImGui::GetCursorScreenPos().x;
        if (x + 15 * k + width * k > (rows == 1 ? limit : o.x + w - 10 * k)) {
            ImGui::NewLine();
            ImGui::SetCursorScreenPos(ImVec2(o.x + 10 * k, o.y + h * float(rows) + (h - 32 * k) / 2));
            rows++;
        } else {
            separator();
        }
    };

    if (iconButton("##open", Icon::Open, false, "Open a tab (Ctrl+O)")) openRequested_ = true;
    if (!compact_) {
        ImGui::SameLine();
        if (!plat_->TouchFirst() && iconButton("##save", Icon::Save, false, "Save as .gp (Ctrl+S)", loaded_ && modified())) save();
    }
    // The shown track's tuning, beside the position.
    std::string tuneBar;
    if (loaded_ && !view_.tracks.empty() && !compact_) {
        // On the highway, the part it shows; no tuning for keys, whose
        // strings are only make-believe.
        int shown = view_.highway && highwayTrack() >= 0 ? highwayTrack() : view_.tracks[0].track;
        const Track& t = score_.tracks[size_t(shown)];
        if (!t.Percussion() && !t.Main().tuning.empty() && !IsKeyboard(t) && t.Main().showTab) {
            tuneBar = tuningText(t.Main());
            if (t.Main().capo > 0) tuneBar += "   Capo " + std::to_string(t.Main().capo);
        }
    }
    // Where we are, as a small display: the bar and the time, what's now
    // bright and the totals quiet, then the tuning. Each number has the
    // room its widest takes in this song (every digit an 8), so nothing
    // shifts as it plays.
    std::string barNow = "\xE2\x80\x94", barAll, timeNow, timeAll;
    if (loaded_ && !seq_.plays.empty()) {
        double pos = player_.Position();
        int play = std::clamp(seq_.PlayAt(pos), 0, int(seq_.plays.size()) - 1);
        barNow = std::to_string(seq_.plays[size_t(play)].bar + 1);
        barAll = " / " + std::to_string(score_.Bars());
        timeNow = clock(pos);
        timeAll = " / " + clock(seq_.length);
    }
    auto widest = [](std::string t) {
        for (char& c : t)
            if (c >= '0' && c <= '9') c = '8';
        return t;
    };
    ImGui::PushFont(bold_);
    const float barNowW = ImGui::CalcTextSize(barAll.empty() ? barNow.c_str() : widest(std::to_string(score_.Bars())).c_str()).x;
    const float timeNowW = timeAll.empty() ? 0 : ImGui::CalcTextSize(widest(clock(seq_.length)).c_str()).x;
    ImGui::PopFont();
    const float barLabelW = ImGui::CalcTextSize("Bar ").x, barAllW = ImGui::CalcTextSize(barAll.c_str()).x;
    const float timeAllW = ImGui::CalcTextSize(widest(timeAll).c_str()).x;
    const float tuneW = tuneBar.empty() ? 0 : ImGui::CalcTextSize(tuneBar.c_str()).x + 21 * k;
    const float readW = 10 * k + barLabelW + barNowW + barAllW + (timeAll.empty() ? 0 : 14 * k + timeNowW + timeAllW) + 10 * k + tuneW;
    group((compact_ ? 2 * 32 + 4 : 3 * 32 + 2 * 4) + 8 + readW / k);
    if (iconButton("##start", Icon::Start, false, "To the start (Home)", loaded_)) {
        player_.Seek(selectionStart());
        wantScrollY_ = vs_.hasSelection ? -1.0f : 0.0f;
    }
    ImGui::SameLine();
    bool playing = player_.Playing();
    {
        // Playing: a little light behind the button.
        ImVec2 at = ImGui::GetCursorScreenPos();
        float glow = ease(ImGui::GetID("##playglow"), playing ? 1.0f : 0.0f, 8);
        if (glow > 0 && state_.theme != Theme::Light) fx::Glow(dl, ImVec2(at.x + 16 * k, at.y + 16 * k), 34 * k, 26 * k, U32(p.accent, 0.2f * glow));
    }
    if (iconButton("##play", playing ? Icon::Pause : Icon::Play, playing, playing ? "Pause (Space)" : "Play (Space)", loaded_)) togglePlay();
    if (!compact_) {
        ImGui::SameLine();
        if (iconButton("##stop", Icon::Stop, false, "Stop", loaded_)) stop();
    }
    ImGui::SameLine(0, 8 * k);
    {
        ImVec2 at = ImGui::GetCursorScreenPos();
        const float top = std::round(at.y + 2 * k), bottom = std::round(at.y + 30 * k);
        ImVec2 a(std::round(at.x), top), b(std::round(at.x + readW), bottom);
        // Sunk into the bar: darker than it, shaded at its top edge.
        ImU32 well = fx::Blend(U32(p.bg), IM_COL32(0, 0, 0, 255), state_.theme == Theme::Light ? 0.045f : 0.32f);
        if (state_.theme == Theme::Oled) well = U32(p.card);
        dl->AddRectFilled(a, b, well);
        fx::VGradient(dl, ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, a.y + 5 * k), IM_COL32(0, 0, 0, state_.theme == Theme::Light ? 14 : 60), IM_COL32(0, 0, 0, 0));
        dl->AddRect(a, b, U32(p.border, state_.theme == Theme::Light ? 0.9f : 0.75f), 0, 0, 1);
        const float ty = std::round(at.y + (32 * k - ImGui::GetFontSize()) / 2);
        float x = a.x + 10 * k;
        dl->AddText(ImVec2(x, ty), U32(p.muted), "Bar ");
        x += barLabelW;
        ImGui::PushFont(bold_);
        // The numbers that change are set to the right of their room.
        dl->AddText(ImVec2(std::round(x + barNowW - ImGui::CalcTextSize(barNow.c_str()).x), ty), U32(loaded_ ? p.text : p.muted), barNow.c_str());
        ImGui::PopFont();
        x += barNowW;
        dl->AddText(ImVec2(x, ty), U32(p.muted), barAll.c_str());
        x += barAllW;
        if (!timeAll.empty()) {
            x += 14 * k;
            ImGui::PushFont(bold_);
            dl->AddText(ImVec2(std::round(x + timeNowW - ImGui::CalcTextSize(timeNow.c_str()).x), ty), U32(p.text), timeNow.c_str());
            ImGui::PopFont();
            x += timeNowW;
            dl->AddText(ImVec2(x, ty), U32(p.muted), timeAll.c_str());
            x += timeAllW;
        }
        x += 10 * k;
        if (!tuneBar.empty()) {
            dl->AddLine(ImVec2(std::round(x) + 0.5f, a.y + 6 * k), ImVec2(std::round(x) + 0.5f, b.y - 6 * k), U32(p.border), 1);
            dl->AddText(ImVec2(x + 11 * k, ty), U32(p.text, 0.78f), tuneBar.c_str());
        }
        ImGui::Dummy(ImVec2(readW, 32 * k));
        if (!tuneBar.empty() && ImGui::IsMouseHoveringRect(ImVec2(x, at.y), ImVec2(a.x + readW, at.y + 32 * k))) {
            tooltip(("Tuning of " + score_.tracks[size_t(view_.tracks[0].track)].name + ", low string first").c_str());
        }
    }
    group(compact_ ? 150 : 246);
    if (iconButton("##loop", Icon::Loop, loop_, vs_.hasSelection ? "Loop the selection (Ctrl+L)" : "Loop the song (Ctrl+L)", loaded_)) {
        loop_ = !loop_;
        applyRange();
    }
    {
        // Joined to it, an arrow for the loops kept with the song (a
        // right click on the button or on the overview strip lists them too).
        const bool open = ImGui::IsPopupOpen("loops");
        if (loaded_ && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            loopsRequested_ = true;
            loopsAt_ = ImGui::GetIO().MousePos;
        }
        ImGui::SameLine(0, 0);
        ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::BeginDisabled(!loaded_);
        const float aw = (touch_ ? 28 : 16) * k;  // (a finger's width on a touch screen)
        const bool clicked = ImGui::InvisibleButton("##loops", ImVec2(aw, 32 * k));
        const bool hov = ImGui::IsItemHovered() && loaded_;
        const float lit = ease(ImGui::GetItemID(), hov ? 1.0f : 0.0f, 20);
        ImGui::EndDisabled();
        if (lit > 0) dl->AddRectFilled(at, ImVec2(at.x + aw, at.y + 32 * k), U32(p.hover, lit * 0.8f));
        ImVec2 c(std::round(at.x + aw / 2), std::round(at.y + 16 * k));
        const ImU32 col = !loaded_ ? U32(p.muted, 0.5f) : open ? U32(p.accent) : fx::Blend(U32(p.muted), U32(p.text), lit * 0.8f);
        dl->AddTriangleFilled(ImVec2(c.x - 4 * k, c.y - 2 * k), ImVec2(c.x + 4 * k, c.y - 2 * k), ImVec2(c.x, c.y + 3 * k), col);
        tooltip("Loops kept with this song, and the rest between rounds");
        if (clicked && loaded_) {
            loopsRequested_ = true;
            loopsAt_ = ImVec2(at.x - 32 * k, at.y + 32 * k + 7 * k);
        }
        loopsPopup();
    }
    ImGui::SameLine();
    if (iconButton("##metro", Icon::Metronome, state_.metronome, "Metronome (M)")) {
        state_.metronome = !state_.metronome;
        player_.SetClick(state_.metronome);
    }
    if (!compact_) {
        ImGui::SameLine();
        if (iconButton("##count", Icon::CountIn, state_.countIn, "Count in a bar first (C)")) {
            state_.countIn = !state_.countIn;
            player_.SetCountIn(state_.countIn);
        }
    }
    ImGui::SameLine(0, 6 * k);
    {
        char buf[48];
        std::snprintf(buf, sizeof buf, "%d%%%s##speed", int(std::lround(speed_ * 100)), rampOn_ ? " \xE2\x86\x97" : "");
        if (pill(buf, std::fabs(speed_ - 1) > 0.001 || rampOn_, "Speed")) ImGui::OpenPopup("speed");
        speedPopup();
    }
    if (!compact_) ImGui::SameLine(0, 4 * k);
    if (!compact_) {
        char buf[48];
        std::snprintf(buf, sizeof buf, "%+d st##tr", transpose_);
        if (transpose_ == 0) std::snprintf(buf, sizeof buf, "Pitch##tr");
        if (pill(buf, transpose_ != 0, "Transpose playback (semitones)")) ImGui::OpenPopup("transpose");
        popupFade("transpose");
        if (!ImGui::BeginPopup("transpose")) {
            popupClosed("transpose");
        } else {
            popupBegun("transpose");
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6 * k, 6 * k));
            ImGui::TextDisabled("Transpose playback");
            {
                // A semitone at a time either side of the slider.
                auto stepTo = [&](int to) {
                    transpose_ = std::clamp(to, -kTransposeMax, kTransposeMax);
                    player_.SetTranspose(transpose_);
                };
                if (stepButton("##trdown", false, transpose_ > -kTransposeMax, "A semitone down")) stepTo(transpose_ - 1);
                ImGui::SameLine();
                float f = float(transpose_);
                if (slider("##trs", &f, -kTransposeMax, kTransposeMax, 180 * k, U32(p.accent), 0)) stepTo(int(std::lround(f)));
                ImGui::SameLine();
                if (stepButton("##trup", true, transpose_ < kTransposeMax, "A semitone up")) stepTo(transpose_ + 1);
                ImGui::SameLine(0, 10 * k);
                ImGui::AlignTextToFramePadding();
                ImGui::Text(transpose_ == 0 ? "no change" : std::abs(transpose_) == 1 ? "%+d semitone" : "%+d semitones", transpose_);
                ImGui::Dummy(ImVec2(202 * k + 2 * ImGui::GetFrameHeight() + ImGui::CalcTextSize("+12 semitones").x, 0));
            }
            if (ImGui::Button("Reset")) {
                transpose_ = 0;
                player_.SetTranspose(0);
            }
            ImGui::PopStyleVar();
            ImGui::EndPopup();
            ImGui::PopStyleVar();
        }
    }
    {
        // The track shown, by name: click for the list.
        std::string label = "Tracks";
        if (loaded_ && view_.tracks.size() == 1) {
            const Track& tr = score_.tracks[size_t(view_.tracks[0].track)];
            label = tr.name.empty() ? "Track " + std::to_string(view_.tracks[0].track + 1) : tr.name;
            const size_t most = compact_ ? 14 : 22;
            if (label.size() > most) label = label.substr(0, most - 2) + "\xE2\x80\xA6";
        } else if (loaded_) {
            label = std::to_string(view_.tracks.size()) + " tracks";
        }
        label += "##trk";
        // The highway picks its track on itself, top left.
        bool trackMenu = !(loaded_ && view_.highway);
        float w = trackMenu ? ImGui::CalcTextSize(label.c_str(), nullptr, true).x + 28 * k : 0;
        float views = 6;
        if (compact_) views += ImGui::CalcTextSize("Notation").x / k + 34;
        else
            for (const char* nm : {"Tab", "Both", "Notation", "Highway"}) views += ImGui::CalcTextSize(nm).x / k + 20;
        group(w / k + views);
        if (trackMenu) {
            if (pill(label.c_str(), false, "Tracks shown (Tab / Shift+Tab: next / previous, F3: all)") && loaded_) ImGui::OpenPopup("tracks");
            tracksPopup();
            // Tab, both, or standard notation, for the stringed tracks shown.
            ImGui::SameLine(0, 5 * k);
        }
        int mode = -1;
        if (loaded_)
            for (const auto& v : view_.tracks) {
                const Track& tr = score_.tracks[size_t(v.track)];
                if (tr.Percussion() || tr.Main().tuning.empty()) continue;
                int m = v.standard && v.tab ? 1 : v.tab ? 0 : 2;
                mode = mode == -1 || mode == m ? m : 3;
            }
        const char* names[4] = {"Tab##vm", "Both##vm", "Notation##vm", "Highway##vm"};
        const char* tips[3] = {"Tab only", "Notation above tab", "Standard notation only"};
        if (compact_) {
            // One pill naming the view, with the four in a list.
            // Only drums (or no stringed track) on the score: one "Score"
            // entry, so there's always a way back from the highway.
            const bool plain = loaded_ && mode == -1;
            const int shown = view_.highway ? 3 : plain ? 0 : std::min(mode, 2);
            const char* now[4] = {plain ? "Score" : "Tab", "Both", "Notation", "Highway"};
            std::string lab = std::string(now[shown]) + "     ##vmc";
            if (pill(lab.c_str(), false, "The view") && loaded_) ImGui::OpenPopup("views");
            {
                // Its arrow, drawn (the font hasn't one).
                const ImVec2 r = ImGui::GetItemRectMax(), l = ImGui::GetItemRectMin();
                const ImVec2 c(std::round(r.x - 14 * k), std::round((l.y + r.y) / 2));
                dl->AddTriangleFilled(ImVec2(c.x - 4 * k, c.y - 2 * k), ImVec2(c.x + 4 * k, c.y - 2 * k), ImVec2(c.x, c.y + 3 * k),
                                      U32(loaded_ ? p.text : p.muted, 0.7f));
            }
            popupFade("views");
            if (!ImGui::BeginPopup("views")) {
                popupClosed("views");
            } else {
                popupBegun("views");
                for (int m = 0; m < 4; m++) {
                    if (plain && (m == 1 || m == 2)) continue;
                    if (ImGui::Selectable(now[m], shown == m, 0, ImVec2(160 * k, rowH()))) {
                        if (m == 3) setHighway(true);
                        else {
                            setHighway(false);
                            if (!plain) setNotation(m);
                        }
                    }
                }
                ImGui::EndPopup();
                ImGui::PopStyleVar();
            }
        }
        // The four views are one control: a faint frame holds them together.
        if (!compact_) {
            ImVec2 at = ImGui::GetCursorScreenPos();
            float cw = 0;
            for (const char* nm : names) cw += ImGui::CalcTextSize(nm, nullptr, true).x + 20 * k;
            ImVec2 a(std::round(at.x - 1), std::round(at.y - 1)), b(std::round(at.x + cw + 1), std::round(at.y + ImGui::GetFontSize() + 14 * k + 1));
            dl->AddRectFilled(a, b, U32(p.frame, state_.theme == Theme::Light ? 0.7f : 0.45f));
            dl->AddRect(a, b, U32(p.border, 0.7f), 0, 0, 1);
        }
        if (!compact_) ImGui::BeginDisabled(mode == -1);
        for (int m = 0; m < 3 && !compact_; m++) {
            if (m) ImGui::SameLine(0, 0);
            if (pill(names[m], mode == m && !view_.highway, tips[m])) {
                setHighway(false);
                setNotation(m);
            }
        }
        if (!compact_) {
            ImGui::EndDisabled();
            ImGui::SameLine(0, 0);
            if (pill(names[3], view_.highway, "Highway: notes coming towards you (H; Shift+H for its style)") && loaded_) setHighway(!view_.highway);
        }
    }
    if (compact_) {
        // The rest, in a menu at the end of the first row.
        ImGui::SetCursorScreenPos(ImVec2(o.x + w - 10 * k - 32 * k, o.y + (h - 32 * k) / 2));
        if (iconButton("##more", Icon::More, ImGui::IsPopupOpen("more"), "More")) ImGui::OpenPopup("more");
        moreMenu();
        ImGui::PopStyleVar();
        float total = h * float(rows);
        dl->AddLine(ImVec2(o.x, o.y + total - 1), ImVec2(o.x + w, o.y + total - 1), U32(p.border), 1);
        ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + total));
        ImGui::Dummy(ImVec2(0, 0));
        return;
    }
    group(80);
    if (iconButton("##view", view_.horizontal ? Icon::Line : Icon::Page, false,
                   view_.horizontal ? "One long line (V for pages)" : "Pages (V for one long line)", loaded_)) {
        view_.horizontal = !view_.horizontal;
        layoutDirty_ = true;
    }
    ImGui::SameLine();
    if (iconButton("##mixer", Icon::Mixer, state_.mixerOpen, "Mixer", loaded_)) state_.mixerOpen = !state_.mixerOpen;
    if (!plat_->TouchFirst()) {
        group(110);
        if (iconButton("##edit", Icon::Edit, editMode_, "Edit (E): fix frets, strings and rhythm", loaded_)) {
            editMode_ = !editMode_;
            if (editMode_) {
                ClampCaret(score_, caret_);
                setHighway(false);
            }
        }
        ImGui::SameLine();
        if (iconButton("##undo", Icon::Undo, false, "Undo (Ctrl+Z)", hist_.CanUndo())) {
            if (hist_.Undo(score_, caret_)) afterEdit();
        }
        ImGui::SameLine();
        if (iconButton("##redo", Icon::Redo, false, "Redo (Ctrl+Y)", hist_.CanRedo())) {
            if (hist_.Redo(score_, caret_)) afterEdit();
        }
    }
    // Right-hand side of the first row: settings, theme and help, and in
    // the browser the desktop app to download.
    // (On a touch screen there's no shortcuts sheet: two, not three.)
    const int rightIcons = touch_ ? 2 : 3;
    float right = o.x + w - 10 * k - 32 * k * float(rightIcons) - 4 * k * float(rightIcons - 1);
    if (const std::string dlFor = plat_->Download(); !dlFor.empty() && loaded_) {
        ImGui::SameLine();
        ImGui::SetCursorScreenPos(ImVec2(right - 36 * k - 6 * k, o.y + (h - 32 * k) / 2));
        const std::string tip = "Download Shredline" + downloadText(dlFor);
        if (iconButton("##download", Icon::Download, false, tip.c_str())) plat_->StartDownload();
    }
    ImGui::SameLine();
    ImGui::SetCursorScreenPos(ImVec2(right, o.y + (h - 32 * k) / 2));
    if (iconButton("##settings", Icon::Settings, false, "Settings: sound delay, full screen, folders (Ctrl+,)")) settingsRequested_ = true;
    right += 36 * k;
    ImGui::SetCursorScreenPos(ImVec2(right, o.y + (h - 32 * k) / 2));
    const char* themeTip = state_.theme == Theme::Dark ? "Theme: dark (Ctrl+T)" : state_.theme == Theme::Oled ? "Theme: OLED black (Ctrl+T)" : "Theme: light (Ctrl+T)";
    if (iconButton("##theme", Icon::Theme, false, themeTip)) state_.theme = NextTheme(state_.theme);
    if (!touch_) {
        ImGui::SetCursorScreenPos(ImVec2(right + 36 * k, o.y + (h - 32 * k) / 2));
        if (iconButton("##help", Icon::Help, false, "Keyboard shortcuts (F1)")) helpRequested_ = true;
    }
    ImGui::PopStyleVar();
    float total = h * float(rows);
    dl->AddLine(ImVec2(o.x, o.y + total - 1), ImVec2(o.x + w, o.y + total - 1), U32(p.border), 1);
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + total));
    ImGui::Dummy(ImVec2(0, 0));
}

// moreMenu is the compact toolbar's menu: what doesn't fit on a phone.
void App::moreMenu() {
    const float k = scale_;
    popupFade("more");
    if (!ImGui::BeginPopup("more")) {
        popupClosed("more");
        return;
    }
    popupBegun("more");
    const ImVec2 row(220 * k, rowH());
    auto item = [&](const char* label, bool on = false, bool enabled = true) {
        return ImGui::Selectable(label, on, enabled ? 0 : ImGuiSelectableFlags_Disabled, row);
    };
    if (!plat_->TouchFirst() && item("Save as .gp", false, loaded_ && modified())) save();
    if (item("Stop", false, loaded_)) stop();
    if (item("Count in a bar first", state_.countIn)) {
        state_.countIn = !state_.countIn;
        player_.SetCountIn(state_.countIn);
    }
    {
        char buf[48];
        std::snprintf(buf, sizeof buf, transpose_ == 0 ? "Transpose: none" : "Transpose: %+d", transpose_);
        if (ImGui::BeginMenu(buf, loaded_)) {
            for (int t = -kTransposeMax; t <= kTransposeMax; t++) {
                char nm[24];
                std::snprintf(nm, sizeof nm, t == 0 ? "None" : "%+d semitone%s", t, std::abs(t) == 1 ? "" : "s");
                if (ImGui::Selectable(nm, transpose_ == t, 0, ImVec2(160 * k, 26 * k))) {
                    transpose_ = t;
                    player_.SetTranspose(t);
                }
            }
            ImGui::EndMenu();
        }
    }
    ImGui::Separator();
    if (item(view_.horizontal ? "Pages" : "One long line", false, loaded_)) {
        view_.horizontal = !view_.horizontal;
        layoutDirty_ = true;
    }
    if (item("Mixer", state_.mixerOpen, loaded_)) state_.mixerOpen = !state_.mixerOpen;
    if (!plat_->TouchFirst()) {
        if (item("Edit", editMode_, loaded_)) {
            editMode_ = !editMode_;
            if (editMode_) {
                ClampCaret(score_, caret_);
                setHighway(false);
            }
        }
        if (item("Undo", false, hist_.CanUndo()) && hist_.Undo(score_, caret_)) afterEdit();
        if (item("Redo", false, hist_.CanRedo()) && hist_.Redo(score_, caret_)) afterEdit();
    }
    ImGui::Separator();
    if (item("Settings")) settingsRequested_ = true;
    {
        const char* now = state_.theme == Theme::Dark ? "Theme: dark" : state_.theme == Theme::Oled ? "Theme: OLED black" : "Theme: light";
        if (ImGui::Selectable(now, false, ImGuiSelectableFlags_NoAutoClosePopups, row)) state_.theme = NextTheme(state_.theme);
    }
    if (!touch_ && item("Keyboard shortcuts")) helpRequested_ = true;
    if (const std::string dlFor = plat_->Download(); !dlFor.empty())
        if (item(("Download Shredline" + downloadText(dlFor)).c_str())) plat_->StartDownload();
    ImGui::EndPopup();
    ImGui::PopStyleVar();
}

// --- the start screen ---

void App::emptyState(ImVec2 size) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_;
    const bool light = state_.theme == Theme::Light;
    ImGui::BeginChild("empty", size, 0, ImGuiWindowFlags_NoScrollbar);
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // It comes in over half a second the first time it's shown.
    if (emptySince_ < 0) emptySince_ = now_;
    const float in = fx::EaseOut(float((now_ - emptySince_) / 0.7));
    if (in < 1) moving_ = true;

    // Recent files that are still there.
    std::vector<const std::string*> recent;
    for (const auto& r : state_.recent) {
        if (recent.size() >= 6) break;
        if (fs::exists(fs::u8path(r))) recent.push_back(&r);
    }
    const float neckH = 100 * k, rowH = 30 * k;
    const float total = neckH + 44 * k + 50 * k + 34 * k + 40 * k + (recent.empty() ? 0 : 46 * k + rowH * float(recent.size()));
    const float cx = std::round(o.x + size.x / 2);
    float y = std::round(o.y + std::max(26 * k, (size.y - total) * 0.4f));

    // A stretch of neck across the top: six strings in the highway's
    // colours, fading out at both ends, frets, and a run of notes on it.
    {
        const float W = std::min(820 * k, size.x - 48 * k), half = W / 2 * (0.25f + 0.75f * in), gap = neckH / 5;
        const float mid = y + neckH / 2;
        // (Not on OLED, where the ground stays true black.)
        if (state_.theme != Theme::Oled) fx::Glow(dl, ImVec2(cx, mid), W * 0.5f, 150 * k, U32(p.accent, (light ? 0.07f : 0.13f) * in));
        const int frets = 12;
        const float fretW = W / frets;
        auto fretX = [&](float f) { return cx - W / 2 + f * fretW; };
        // How much shows at x: all of it in the middle, nothing at the ends.
        auto shows = [&](float x) { return std::clamp(1 - std::fabs(x - cx) / std::max(1.0f, half), 0.0f, 1.0f); };
        for (int f = 1; f < frets; f++) {
            float x = std::round(fretX(float(f))), a = std::pow(shows(x), 0.7f) * in;
            ImU32 c = U32(p.staff, (light ? 0.7f : 0.8f) * a), none = c & ~IM_COL32_A_MASK;
            fx::VGradient(dl, ImVec2(x, y - 12 * k), ImVec2(x + 1, mid), none, c);
            fx::VGradient(dl, ImVec2(x, mid), ImVec2(x + 1, y + neckH + 12 * k), c, none);
        }
        for (int f : {3, 5, 7, 9}) {
            float x = fretX(float(f) - 0.5f);
            dl->AddCircleFilled(ImVec2(x, mid), 4 * k, U32(p.muted, 0.28f * shows(x) * in), 16);
        }
        for (int s = 1; s <= 6; s++) {  // the highest string at the top, as tab has it
            float sy = std::round(y + gap * float(6 - s)), th = std::max(1.0f, std::round((1.0f + 0.3f * float(6 - s)) * k));
            ImU32 c = U32(LaneColour(s, 6, state_.theme), light ? 0.85f : 0.8f), none = c & ~IM_COL32_A_MASK;
            fx::HGradient(dl, ImVec2(cx - half, sy - th / 2), ImVec2(cx, sy + th / 2), none, c);
            fx::HGradient(dl, ImVec2(cx, sy - th / 2), ImVec2(cx + half, sy + th / 2), c, none);
        }
        // The notes: a run climbing the neck, each lit as on the highway.
        struct Dot {
            int string, fret;
        };
        static const Dot run[] = {{1, 3}, {2, 2}, {2, 5}, {3, 4}, {3, 7}, {4, 6}, {5, 5}, {5, 8}, {6, 7}, {6, 10}};
        ImFont* nf = scoreBold_ ? scoreBold_ : ImGui::GetFont();
        int i = 0;
        for (const Dot& d : run) {
            // One after another as the screen comes in.
            float t = std::clamp(in * 2.2f - float(i++) * 0.12f, 0.0f, 1.0f);
            if (t <= 0) continue;
            ImVec2 c(std::round(fretX(float(d.fret) - 0.5f)), std::round(y + gap * float(6 - d.string)));
            ImVec4 col = LaneColour(d.string, 6, state_.theme);
            const float hw = 13 * k * (0.7f + 0.3f * t), hh = 10 * k * (0.7f + 0.3f * t);
            ImVec2 a(c.x - hw, c.y - hh), b(c.x + hw, c.y + hh);
            if (!light) fx::Halo(dl, a, b, 9 * k, U32(col, 0.3f * t));
            fx::VGradient(dl, a, b, U32(Mixed(col, ImVec4(1, 1, 1, 1), 0.28f), t), U32(Mixed(col, ImVec4(0, 0, 0, 1), 0.1f), t));
            char num[8];
            std::snprintf(num, sizeof num, "%d", d.fret);
            ImVec2 ts = nf->CalcTextSizeA(15 * k, 1e9f, 0, num);
            dl->AddText(nf, 15 * k, ImVec2(std::round(c.x - ts.x / 2), std::round(c.y - ts.y / 2)), IM_COL32(17, 17, 20, int(255 * t)), num);
        }
        y += neckH + 44 * k;
    }

    // The mark and the name, large, with a little of the accent in the
    // name's lower half.
    {
        ImFont* tf = highwayFont_ ? highwayFont_ : title_;
        const float fsz = 40 * k, markW = 46 * k, gap = 12 * k;
        ImVec2 ts = tf->CalcTextSizeA(fsz, 1e9f, 0, "Shredline");
        ImVec2 at(std::round(cx - (markW + gap + ts.x) / 2 + markW + gap), std::round(y - 6 * k + (1 - in) * 8 * k));
        ImVec2 mc(std::round(at.x - gap - markW / 2), std::round(at.y + fsz * 0.56f));
        if (!light) fx::Glow(dl, mc, 46 * k, 36 * k, U32(p.accent, (state_.theme == Theme::Oled ? 0.2f : 0.26f) * in));
        drawMark(dl, mc, markW, in);
        int from = dl->VtxBuffer.Size;
        dl->AddText(tf, fsz, at, U32(p.text, in), "Shredline");
        fx::Shade(dl, from, at.y + fsz * 0.25f, at.y + fsz, U32(p.text), fx::Blend(U32(p.text), U32(p.accent), light ? 0.75f : 0.6f));
        y += 50 * k;
    }
    // What to do: the key as a cap, then the rest.
    {
        const char* before = "Open a tab to start:";
        const char* after = "searches your music, or drop a tab, MIDI or Rocksmith file here.";
        const float capW = keycaps(dl, ImVec2(0, 0), "Ctrl+O", true);
        const float w = ImGui::CalcTextSize(before).x + 8 * k + capW + 8 * k + ImGui::CalcTextSize(after).x;
        if (w > size.x - 32 * k || touch_) {
            // Too narrow (or no keyboard): just what it opens.
            const char* say = "Open a Guitar Pro tab, MIDI or Rocksmith file.";
            const float sw = std::min(ImGui::CalcTextSize(say).x, size.x - 32 * k);
            ImVec2 ts = ImGui::CalcTextSize(say, nullptr, false, sw);
            ImGui::GetFont()->RenderText(dl, ImGui::GetFontSize(), ImVec2(std::round(cx - sw / 2), y), U32(p.muted, in),
                                         ImVec4(o.x, o.y, o.x + size.x, o.y + size.y), say, nullptr, sw);
            y += ts.y + 16 * k;
        } else {
            float x = std::round(cx - w / 2);
            dl->AddText(ImVec2(x, y), U32(p.muted, in), before);
            x += ImGui::CalcTextSize(before).x + 8 * k;
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, in);
            x += keycaps(dl, ImVec2(x, y - 3 * k), "Ctrl+O") + 8 * k;
            ImGui::PopStyleVar();
            dl->AddText(ImVec2(x, y), U32(p.muted, in), after);
            y += 34 * k;
        }
    }
    // The one bright button in the app.
    {
        ImVec2 bs(150 * k, 38 * k), a(std::round(cx - bs.x / 2), std::round(y)), b(a.x + bs.x, a.y + bs.y);
        ImGui::SetCursorScreenPos(a);
        if (ImGui::InvisibleButton("##openbig", bs)) openRequested_ = true;
        const bool held = ImGui::IsItemActive();
        const float lit = ease(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.0f : 0.0f, 16);
        fx::Halo(dl, a, b, (10 + 8 * lit) * k, U32(p.accent, (light ? 0.18f : 0.26f) * (0.6f + 0.4f * lit) * in));
        ImU32 top = fx::Blend(U32(p.accent), IM_COL32_WHITE, 0.14f + 0.12f * lit), foot = fx::Blend(U32(p.accent), IM_COL32_BLACK, held ? 0.16f : 0.06f);
        fx::VGradient(dl, a, b, fx::Fade(top, in), fx::Fade(foot, in));
        dl->AddLine(ImVec2(a.x + 1, a.y + 0.5f), ImVec2(b.x - 1, a.y + 0.5f), IM_COL32(255, 255, 255, int(70 * in)), 1);
        ImGui::PushFont(bold_);
        ImVec2 ts = ImGui::CalcTextSize("Open a tab");
        dl->AddText(ImVec2(std::round(cx - ts.x / 2), std::round(a.y + (bs.y - ts.y) / 2) + (held ? 1 : 0)), U32(p.accentText, in), "Open a tab");
        ImGui::PopFont();
        y += 40 * k;
    }
    // In the browser: a song to try and the desktop app to download, side
    // by side under Open and quieter than it.
    {
        struct Second {
            std::string label;
            Icon icon;
            const char* id;
            const char* tip;
            float w = 0;
        };
        std::vector<Second> row;
        const std::string demo = plat_->Demo();
        const std::string dlFor = plat_->Download();
        if (!demo.empty()) row.push_back({"Try the demo", Icon::Play, "##demobig", nullptr});
        if (!dlFor.empty())
            row.push_back({"Download" + downloadText(dlFor), Icon::Download, "##downloadbig", "The desktop app: faster, opens your tab folders, and works offline"});
        const std::string demoTip = demo.empty() ? "" : u8(fs::u8path(demo).stem());
        const float iw = 14 * k, pad = 16 * k, gapX = 10 * k, bh = 34 * k;
        float total = 0;
        ImGui::PushFont(bold_);
        for (Second& s2 : row) {
            s2.w = std::max(150 * k, ImGui::CalcTextSize(s2.label.c_str()).x + iw + 8 * k + 2 * pad);
            total += s2.w;
        }
        ImGui::PopFont();
        if (!row.empty()) {
            total += gapX * float(row.size() - 1);
            y += 10 * k;
            // Too narrow for a row: one under the other.
            const bool stack = total > size.x - 40 * k;
            float x = std::round(cx - total / 2);
            for (const Second& s2 : row) {
                ImVec2 bs(s2.w, bh), a(stack ? std::round(cx - s2.w / 2) : x, std::round(y)), b(a.x + bs.x, a.y + bs.y);
                ImGui::SetCursorScreenPos(a);
                if (ImGui::InvisibleButton(s2.id, bs)) {
                    // Where it starts the first time; as left after that.
                    if (s2.icon == Icon::Play) Open(demo, state_.files.count(demo) ? StartAt() : plat_->DemoStart());
                    else plat_->StartDownload();
                }
                const bool held = ImGui::IsItemActive();
                const float lit = ease(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.0f : 0.0f, 16);
                fx::VGradient(dl, a, b, fx::Fade(fx::Blend(U32(p.frame), U32(p.hover), lit), in), fx::Fade(fx::Blend(U32(p.frame), U32(p.hover), held ? 1.0f : lit * 0.6f), in));
                dl->AddRect(a, b, fx::Fade(fx::Blend(U32(p.border), U32(p.accent), lit), in), 0, 0, 1);
                ImGui::PushFont(bold_);
                const ImVec2 ts = ImGui::CalcTextSize(s2.label.c_str());
                const float x0 = std::round(a.x + (bs.x - (iw + 8 * k + ts.x)) / 2), my = a.y + bs.y / 2 + (held ? 1 : 0);
                drawIcon(dl, s2.icon, ImVec2(x0 + iw / 2, my), iw * 0.5f, fx::Fade(fx::Blend(U32(p.text), U32(p.accent), lit), in));
                dl->AddText(ImVec2(x0 + iw + 8 * k, std::round(my - ts.y / 2)), U32(p.text, in), s2.label.c_str());
                ImGui::PopFont();
                if (ImGui::IsItemHovered()) tooltip(s2.tip ? s2.tip : demoTip.c_str());
                if (stack) y += bh + 8 * k;
                x += s2.w + gapX;
            }
            y += stack ? -2 * k : bh + 6 * k;
        }
    }
    // Recent files.
    if (!recent.empty()) {
        const float rw = std::min(460 * k, size.x - 40 * k), rx = std::round(cx - rw / 2);
        y += 22 * k;
        dl->AddText(ui_, 12 * k, ImVec2(rx + 10 * k, y), U32(p.muted, in), "RECENT");
        const float labelW = ui_->CalcTextSizeA(12 * k, 1e9f, 0, "RECENT").x;
        ImU32 rule = U32(p.border, in);
        fx::HGradient(dl, ImVec2(rx + 20 * k + labelW, std::round(y + 7 * k)), ImVec2(rx + rw, std::round(y + 7 * k) + 1), rule, rule & ~IM_COL32_A_MASK);
        y += 24 * k;
        int n = 0;
        for (const std::string* r : recent) {
            ImVec2 a(rx, std::round(y)), b(rx + rw, std::round(y) + rowH);
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(n++);
            if (ImGui::InvisibleButton("##recent", ImVec2(rw, rowH))) Open(*r);
            const float lit = ease(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.0f : 0.0f, 22);
            ImGui::PopID();
            // Under the pointer: a wash of the accent, fading to the right.
            if (lit > 0) fx::HGradient(dl, a, b, U32(p.accent, 0.2f * lit), U32(p.accent, 0.03f * lit));
            const float ty = std::round(a.y + (rowH - ImGui::GetFontSize()) / 2);
            std::string ext = lowerExt(*r);
            if (!ext.empty()) ext = ext.substr(1);
            for (char& ch : ext) ch = char(std::toupper(static_cast<unsigned char>(ch)));
            const float es = ui_->CalcTextSizeA(12 * k, 1e9f, 0, ext.c_str()).x;
            dl->AddText(ui_, 12 * k, ImVec2(std::round(b.x - es - 10 * k), std::round(a.y + (rowH - 12 * k) / 2 - 1)), U32(p.muted, in), ext.c_str());
            ImVec4 clip(a.x, a.y, b.x - es - 22 * k, b.y);
            dl->AddText(nullptr, 0, ImVec2(a.x + 10 * k, ty), fx::Blend(U32(p.text, 0.86f * in), U32(p.text, in), lit), u8(fs::u8path(*r).stem()).c_str(), nullptr, 0, &clip);
            y += rowH;
        }
    }
    chromeShadow(dl, o, size);
    ImGui::EndChild();
}

// --- overview and status bar ---

void App::overview() {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, h = (touch_ ? 40 : 30) * k;  // (taller for a finger)
    ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, ImVec2(o.x + w, o.y + h), U32(p.bg));
    const int bars = score_.Bars();
    const float x0 = o.x + 12 * k, x1 = o.x + w - 12 * k, bw = (x1 - x0) / float(bars);
    const float top = std::round(o.y + 3 * k), bottom = std::round(o.y + h - 4 * k);
    auto xOf = [&](double bar) { return x0 + float(bar) * bw; };
    const bool light = state_.theme == Theme::Light;

    // The strip is sunk into the bar, as the position display is.
    {
        ImU32 well = state_.theme == Theme::Oled ? U32(p.card) : fx::Blend(U32(p.bg), IM_COL32(0, 0, 0, 255), light ? 0.045f : 0.32f);
        dl->AddRectFilled(ImVec2(x0, top), ImVec2(x1, bottom), well);
        fx::VGradient(dl, ImVec2(x0, top), ImVec2(x1, top + 5 * k), IM_COL32(0, 0, 0, light ? 12 : 56), IM_COL32(0, 0, 0, 0));
    }

    // Sections: alternate bands, a tick and the name where each starts.
    std::vector<int> starts;
    for (int b = 0; b < bars; b++)
        if (score_.masterBars[size_t(b)].hasSection) starts.push_back(b);
    for (size_t i = 0; i < starts.size(); i++) {
        int a = starts[i], z = i + 1 < starts.size() ? starts[i + 1] : bars;
        if (i % 2 == 1) dl->AddRectFilled(ImVec2(xOf(a), top), ImVec2(xOf(z), bottom), U32(p.frame, light ? 0.9f : 0.75f));
    }

    // Where playing is, in bars (and parts of one), or −1.
    double playBar = -1;
    if (vs_.cursorTick >= 0) {
        int b = barOfTick(int(vs_.cursorTick));
        const auto& mb = score_.masterBars[size_t(b)];
        playBar = b + (vs_.cursorTick - mb.start) / std::max(1, mb.Duration());
    }

    // How busy each bar is in the shown track (on the highway, the one it
    // shows): a quiet sketch of the song, the part already played in the
    // accent colour.
    int shown = view_.tracks.empty() ? 0 : view_.tracks[0].track;
    if (view_.highway && highwayTrack() >= 0) shown = highwayTrack();
    const Track& t = score_.tracks[size_t(shown)];
    std::vector<float> busy(size_t(bars), 0);
    float most = 1e-6f;
    for (int b = 0; b < bars && b < int(t.Main().bars.size()); b++) {
        int notes = 0;
        for (const auto& v : t.Main().bars[size_t(b)].voices)
            for (const auto& bt : v.beats) notes += bt.IsRest() ? 0 : 1;
        busy[size_t(b)] = float(notes) / std::max(1.0f, float(score_.masterBars[size_t(b)].Duration()) / kTicksPerQuarter);
        most = std::max(most, busy[size_t(b)]);
    }
    const float barTop = top + 13 * k;
    const ImU32 quiet = U32(p.muted, light ? 0.5f : 0.42f), played = fx::Blend(U32(p.muted, 0.9f), U32(p.accent, 0.9f), 0.72f);
    for (int b = 0; b < bars; b++) {
        if (busy[size_t(b)] <= 0) continue;
        float f = std::sqrt(busy[size_t(b)] / most);
        float y = std::round(bottom - (bottom - barTop) * std::max(0.12f, f));
        float l = xOf(b) + (bw > 3 * k ? 0.5f * k : 0), r = xOf(b + 1) - (bw > 3 * k ? 0.5f * k : 0);
        // The bar being played fills with the accent as it goes.
        float done = playBar < 0 ? 0 : float(std::clamp(playBar - b, 0.0, 1.0));
        float mid = l + (r - l) * done;
        if (done > 0) fx::VGradient(dl, ImVec2(l, y), ImVec2(mid, bottom), played, fx::Fade(played, 0.6f));
        if (done < 1) fx::VGradient(dl, ImVec2(mid, y), ImVec2(r, bottom), quiet, fx::Fade(quiet, 0.6f));
    }

    // The loops kept with the song: a fine line along the strip's foot
    // under each, so they can be found.
    const int current = vs_.hasSelection ? FindLoop(view_.loops, vs_.selFrom, vs_.selTo) : -1;
    for (size_t i = 0; i < view_.loops.size(); i++) {
        if (int(i) == current) continue;
        int a = 0, z = 0;
        LoopBars(score_, view_.loops[i].from, view_.loops[i].to, a, z);
        const float l = std::round(xOf(a)) + 1, r = std::max(l + 2, std::round(xOf(z + 1)) - 1);
        dl->AddRectFilled(ImVec2(l, bottom - std::round(2 * k)), ImVec2(r, bottom), U32(p.accent, light ? 0.6f : 0.55f));
    }
    // The selection, what's on screen, and what's playing. A selection
    // that's looping is marked more firmly: a line of the accent along
    // its head and foot, and a grip at each end to drag.
    if (vs_.hasSelection) {
        int first = 0, last = 0;
        LoopBars(score_, vs_.selFrom, vs_.selTo, first, last);
        const float l = std::round(xOf(first)), r = std::max(l + 2, std::round(xOf(last + 1)));
        dl->AddRectFilled(ImVec2(l, top), ImVec2(r, bottom), U32(p.accent, loop_ ? 0.26f : 0.2f));
        dl->AddRectFilled(ImVec2(l, top), ImVec2(l + 1, bottom), U32(p.accent, 0.8f));
        dl->AddRectFilled(ImVec2(r - 1, top), ImVec2(r, bottom), U32(p.accent, 0.8f));
        if (loop_) {
            const float t = std::round(2 * k), g = std::round(3 * k);
            dl->AddRectFilled(ImVec2(l, top), ImVec2(r, top + t), U32(p.accent));
            dl->AddRectFilled(ImVec2(l, bottom - t), ImVec2(r, bottom), U32(p.accent));
            dl->AddRectFilled(ImVec2(l, top), ImVec2(std::min(l + g, r), bottom), U32(p.accent));
            dl->AddRectFilled(ImVec2(std::max(r - g, l), top), ImVec2(r, bottom), U32(p.accent));
        }
    }
    {
        int first = -1, last = -1;
        if (view_.highway && hwFirstBar_ >= 0) {
            first = std::min(hwFirstBar_, hwLastBar_);
            last = std::max(hwFirstBar_, hwLastBar_);
        } else if (!view_.highway && !layout_.systems.empty()) {
            float hh = headerHeight();
            for (const auto& sys : layout_.systems) {
                for (const auto& bb : sys.bars) {
                    bool on = view_.horizontal ? bb.x + bb.w > scoreScrollX_ && bb.x < scoreScrollX_ + scoreViewW_
                                               : hh + sys.y + sys.height > scoreScrollY_ && hh + sys.y < scoreScrollY_ + scoreViewH_;
                    if (!on) continue;
                    if (first < 0) first = bb.bar;
                    last = bb.bar;
                }
            }
        }
        if (first >= 0) {
            // What's on screen: lifted a little, with a fine frame.
            ImVec2 a(std::round(xOf(first)), top), b(std::round(xOf(last + 1)), bottom);
            dl->AddRectFilled(a, b, U32(p.text, light ? 0.05f : 0.07f));
            dl->AddRect(a, b, U32(p.text, light ? 0.5f : 0.42f), 0, 0, 1);
        }
    }
    ImFont* f = ui_;
    const float fs = 12 * k;
    for (size_t i = 0; i < starts.size(); i++) {
        int a = starts[i], z = i + 1 < starts.size() ? starts[i + 1] : bars;
        const auto& mb = score_.masterBars[size_t(a)];
        std::string name = mb.section.empty() ? mb.sectionLetter : mb.section;
        float sx = std::round(xOf(a));
        if (a > 0) dl->AddRectFilled(ImVec2(sx, top), ImVec2(sx + 1, bottom), U32(p.muted, 0.7f));
        float room = xOf(z) - xOf(a) - 5 * k;
        if (room < 14 * k || name.empty()) continue;
        // Too long for its stretch: shortened, with an ellipsis, rather
        // than cut off mid-letter.
        if (f->CalcTextSizeA(fs, 1e9f, 0, name.c_str()).x > room - 2 * k) {
            std::string cut = name;
            while (!cut.empty()) {
                do cut.pop_back();
                while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80);
                if (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0xC0) cut.pop_back();
                while (!cut.empty() && cut.back() == ' ') cut.pop_back();
                if (f->CalcTextSizeA(fs, 1e9f, 0, (cut + "\xE2\x80\xA6").c_str()).x <= room - 2 * k) break;
            }
            if (cut.empty()) continue;
            name = cut + "\xE2\x80\xA6";
        }
        ImVec4 clip(xOf(a) + 3 * k, top, xOf(a) + 3 * k + room, bottom);
        // The section being played is named in the accent colour.
        bool here = playBar >= a && playBar < z;
        dl->AddText(f, fs, ImVec2(sx + 5 * k, top + 1 * k), here ? U32(p.accent) : U32(p.text, 0.78f), name.c_str(), nullptr, 0, &clip);
    }
    if (playBar >= 0) {
        // The playhead: a fine line with a soft light round it and a
        // marker on top.
        float x = std::round(xOf(playBar));
        if (!light) fx::GlowV(dl, x, top, bottom, 7 * k, U32(p.accent, 0.4f));
        dl->AddRectFilled(ImVec2(x - 1, top - 1 * k), ImVec2(x + 1, bottom + 1 * k), U32(p.accent));
        dl->AddTriangleFilled(ImVec2(x - 4 * k, top - 2 * k), ImVec2(x + 4 * k, top - 2 * k), ImVec2(x, top + 3 * k), U32(p.accent));
    }

    // A click or drag jumps there. Shift+drag marks bars to loop, a
    // double click loops the section (or with no sections, the bar), the
    // loop's ends drag, and a right click lists the loops kept. Hovering
    // names the bar and its section.
    ImGui::SetCursorScreenPos(o);
    ImGui::InvisibleButton("##overview", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    ImGuiIO& io = ImGui::GetIO();
    const auto& mbs = score_.masterBars;
    auto endOf = [&](int b) { return mbs[size_t(b)].start + mbs[size_t(b)].Duration(); };
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        // Under the strip, so the loops stay in sight.
        loopsRequested_ = true;
        loopsAt_ = ImVec2(io.MousePos.x - 20 * k, o.y + h + 3 * k);
    }
    if (hovered || active) {
        const float mx = io.MousePos.x;
        int bar = std::clamp(int((mx - x0) / bw), 0, bars - 1);
        // An end of the loop under the pointer, to drag.
        int selFirst = 0, selLast = 0;
        StripDrag grab = StripDrag::Seek;
        if (vs_.hasSelection) {
            LoopBars(score_, vs_.selFrom, vs_.selTo, selFirst, selLast);
            const float ds = std::fabs(mx - xOf(selFirst)), de = std::fabs(mx - xOf(selLast + 1)), reach = (touch_ ? 14 : 4) * k;
            if (!io.KeyShift && std::min(ds, de) <= reach) grab = ds < de ? StripDrag::Start : StripDrag::End;
        }
        auto seekBar = [&](int b) {
            overviewBar_ = b;
            seekTick(mbs[size_t(b)].start);
            ensureVisible(b, true);
            followSystem_ = -1;
        };
        if (ImGui::IsItemActivated()) {
            stripMoved_ = false;
            stripLoop_ = -1;
            if (io.KeyShift) {
                // Marking a loop: from this bar to wherever it's let go.
                stripDrag_ = StripDrag::Mark;
                stripAnchor_ = bar;
            } else if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                int a = bar, z = bar;
                if (!SectionBars(score_, bar, a, z)) a = z = bar;
                loopBars(a, z);
                stripDrag_ = StripDrag::Done;
            } else if (grab != StripDrag::Seek) {
                stripDrag_ = grab;
                stripLoop_ = FindLoop(view_.loops, vs_.selFrom, vs_.selTo);
            } else {
                stripDrag_ = StripDrag::Seek;
                seekBar(bar);
            }
        }
        if (ImGui::IsItemActivated()) stripPressX_ = mx;
        // On a touch screen, a finger held still marks a loop from there,
        // as Shift does with a mouse.
        if (active && touch_ && stripDrag_ == StripDrag::Seek && io.MouseDownDuration[0] > 0.45f && std::fabs(mx - stripPressX_) < 10 * k) {
            stripDrag_ = StripDrag::Mark;
            stripAnchor_ = bar;
        }
        if (active) {
            if (stripDrag_ == StripDrag::Seek && io.MouseDelta.x != 0 && bar != overviewBar_) seekBar(bar);
            // The ends being dragged are shown as they go and take
            // effect when let go, as a selection dragged on the score.
            if (stripDrag_ == StripDrag::Mark) {
                vs_.hasSelection = true;
                vs_.selFrom = mbs[size_t(std::min(stripAnchor_, bar))].start;
                vs_.selTo = endOf(std::max(stripAnchor_, bar));
                stripMoved_ = true;
            } else if (stripDrag_ == StripDrag::Start || stripDrag_ == StripDrag::End) {
                // The end follows the pointer to the nearest bar line.
                int line = std::clamp(int(std::lround((mx - x0) / bw)), 0, bars);
                int from = vs_.selFrom, to = vs_.selTo;
                if (stripDrag_ == StripDrag::Start) from = mbs[size_t(std::min(line, selLast))].start;
                else to = endOf(std::max(line - 1, selFirst));
                if (from != vs_.selFrom || to != vs_.selTo) {
                    vs_.selFrom = from;
                    vs_.selTo = to;
                    stripMoved_ = true;
                }
            }
        }
        const bool marking = active && stripDrag_ != StripDrag::Seek && stripDrag_ != StripDrag::Done;
        if (grab != StripDrag::Seek || (marking && stripDrag_ != StripDrag::Mark)) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        std::string sec;
        for (int a : starts)
            if (a <= bar) {
                const auto& mb = mbs[size_t(a)];
                sec = mb.section.empty() ? mb.sectionLetter : mb.section;
            }
        // The bar under the pointer lights up.
        dl->AddRectFilled(ImVec2(xOf(bar), top), ImVec2(std::max(xOf(bar) + 1, xOf(bar + 1)), bottom), U32(p.text, light ? 0.12f : 0.16f));
        // A kept loop there is named too (the shortest, if several are).
        const SavedLoop* under = nullptr;
        for (const auto& l : view_.loops) {
            int a = 0, z = 0;
            LoopBars(score_, l.from, l.to, a, z);
            if (bar >= a && bar <= z && (!under || l.to - l.from < under->to - under->from)) under = &l;
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(9 * k, 6 * k));
        if (ImGui::BeginTooltip()) {
            popupBegun();
            if (marking) {
                int a = 0, z = 0;
                LoopBars(score_, vs_.selFrom, vs_.selTo, a, z);
                if (a == z) ImGui::Text("Loop bar %d", a + 1);
                else ImGui::Text("Loop bars %d\xE2\x80\x93%d", a + 1, z + 1);
            } else {
                ImGui::Text("Bar %d%s%s", bar + 1, sec.empty() ? "" : "  \xC2\xB7  ", sec.c_str());
                if (under) ImGui::TextColored(p.accent, "Loop: %s", loopName(*under).c_str());
            }
            ImGui::EndTooltip();
        }
        ImGui::PopStyleVar();
    }
    if (ImGui::IsItemDeactivated()) {
        if (stripDrag_ == StripDrag::Mark) {
            int a = 0, z = 0;
            LoopBars(score_, vs_.selFrom, vs_.selTo, a, z);
            loopBars(a, z);
        } else if ((stripDrag_ == StripDrag::Start || stripDrag_ == StripDrag::End) && stripMoved_) {
            // A kept loop whose end was dragged is kept as it is now.
            if (stripLoop_ >= 0 && stripLoop_ < int(view_.loops.size())) {
                view_.loops[size_t(stripLoop_)].from = vs_.selFrom;
                view_.loops[size_t(stripLoop_)].to = vs_.selTo;
            }
            setSelection(vs_.selFrom, vs_.selTo);
            if (!player_.Playing()) player_.Seek(selectionStart());
            ensureVisible(barOfTick(vs_.selFrom), false);
            lastUserScroll_ = -10;
        } else if (stripDrag_ == StripDrag::Start || stripDrag_ == StripDrag::End) {
            // Pressed on an end and let go: a click, which jumps there.
            int bar = std::clamp(int((io.MousePos.x - x0) / bw), 0, bars - 1);
            seekTick(mbs[size_t(bar)].start);
            ensureVisible(bar, true);
            followSystem_ = -1;
        }
        stripDrag_ = StripDrag::Seek;
    }
    if (!ImGui::IsItemActive()) overviewBar_ = -1;
    dl->AddLine(ImVec2(o.x, o.y + h - 1), ImVec2(o.x + w, o.y + h - 1), U32(p.border), 1);
}

void App::statusBar() {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_, h = kStatusH * k;
    ImVec2 o = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, ImVec2(o.x + w, o.y + h), U32(p.bg));
    dl->AddLine(o, ImVec2(o.x + w, o.y), U32(p.border), 1);
    // Centred on the figures, which sit low in the font's line.
    float ty = std::round(o.y + (h - ImGui::GetFontSize()) / 2 - 0.45f * ImGui::GetFontSize());
    float x = o.x + 16 * k;
    auto put = [&](const std::string& s, ImU32 col) {
        dl->AddText(ImVec2(x, ty), col, s.c_str());
        x += ImGui::CalcTextSize(s.c_str()).x + 18 * k;
    };
    if (loaded_) {
        if (editMode_) {
            const Track& t = score_.tracks[size_t(caret_.track)];
            const Staff& st = t.staves[size_t(caret_.staff)];
            {
                // The mode, as a small lit tag.
                ImVec2 ts = ImGui::CalcTextSize("EDITING");
                ImVec2 a(std::round(x - 2 * k), std::round(o.y + 4 * k)), b(std::round(x + ts.x + 12 * k), std::round(o.y + h - 3 * k));
                fx::VGradient(dl, a, b, fx::Blend(U32(p.accent), IM_COL32_WHITE, 0.16f), fx::Blend(U32(p.accent), IM_COL32_BLACK, 0.06f));
                dl->AddText(ImVec2(a.x + 7 * k, ty), U32(p.accentText), "EDITING");
                x = b.x + 14 * k;
            }
            std::string where = (t.name.empty() ? "Track " + std::to_string(caret_.track + 1) : t.name) + "  \xC2\xB7  Bar " +
                                std::to_string(caret_.bar + 1) + "  \xC2\xB7  Beat " + std::to_string(caret_.beat + 1);
            if (caret_.voice > 0) where += "  \xC2\xB7  Voice " + std::to_string(caret_.voice + 1);
            if (Editable(st)) where += "  \xC2\xB7  String " + std::to_string(st.Strings() - caret_.string + 1);
            else where += "  \xC2\xB7  not editable here";
            put(where, U32(p.text));
        } else {
            const auto& mb = score_.masterBars[size_t(std::clamp(barOfTick(std::max(0, int(vs_.cursorTick))), 0, score_.Bars() - 1))];
            char buf[64];
            double bpm = score_.tempo;
            // The tempo as written: a recording's beat-by-beat wavering
            // isn't.
            for (int b = 0; b <= mb.index; b++)
                for (const auto& tc : score_.masterBars[size_t(b)].tempos)
                    if (!tc.hidden) bpm = tc.shown > 0 ? tc.shown : tc.bpm;
            std::snprintf(buf, sizeof buf, "%d/%d   \xE2\x99\xA9 = %g", mb.numerator, mb.denominator, std::round(bpm * speed_));
            put(buf, U32(p.muted));
        }
        if (vs_.hasSelection) {
            int a = barOfTick(vs_.selFrom) + 1, b = barOfTick(vs_.selTo - 1) + 1;
            const std::string bars = a == b ? "bar " + std::to_string(a) : "bars " + std::to_string(a) + "\xE2\x80\x93" + std::to_string(b);
            // A kept loop goes by its name.
            const int kept = FindLoop(view_.loops, vs_.selFrom, vs_.selTo);
            if (kept < 0) put("Selected: " + bars, U32(p.accent));
            else if (const SavedLoop& l = view_.loops[size_t(kept)]; l.name.empty()) put("Loop: " + loopName(l), U32(p.accent));
            else put("Loop: " + l.name + "  \xC2\xB7  " + bars, U32(p.accent));
        }
        if (double rest = player_.Resting(); rest > 0 && player_.Playing()) {
            // Resting between a loop's rounds: the beats to go.
            int beats = 4;
            double beatSec = 0.5;
            seq_.BarBeats(player_.Position(), beats, beatSec);
            put("Rest  " + std::to_string(std::max(1, int(std::ceil(rest / std::max(1e-3, beatSec) - 1e-6)))), U32(p.accent));
        }
        int bad = 0;
        for (bool b : vs_.badBars) bad += b;
        if (bad) put(std::to_string(bad) + (bad == 1 ? " bar doesn't" : " bars don't") + " add up", U32(p.warn));
    }
    // The score's zoom on the right, with a step either side (not on the
    // highway, which zooms by how far ahead it shows).
    if (loaded_ && !view_.highway) {
        ImGui::SetCursorScreenPos(ImVec2(std::round(o.x + w - zoomControlWidth() - 10 * k), std::round(o.y + (h - zoomControlHeight()) / 2)));
        zoomControl("status");
    }
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(ImVec2(w, h));
}

}  // namespace fw
