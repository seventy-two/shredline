// The mixer: a strip per track (volume, pan, mute, solo, transposing) and
// the master volume.
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app_internal.h"
#include "fx.h"

namespace fw {

void App::mixer(ImVec2 size) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, U32(p.card));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14 * k, 12 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6 * k, 6 * k));
    ImGui::BeginChild("mixer", size, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 panel = ImGui::GetWindowPos();
    {
        // The panel stands a little proud of the score: its shadow falls
        // to the left, over the score's edge.
        ImU32 dark = IM_COL32(0, 0, 0, int(255 * ShadowOf(state_.theme) * 0.6f));
        dl->PushClipRectFullScreen();
        fx::HGradient(dl, ImVec2(panel.x - 14 * k, panel.y), ImVec2(panel.x, panel.y + size.y), dark & ~IM_COL32_A_MASK, dark);
        dl->PopClipRect();
        dl->AddLine(ImVec2(panel.x + 0.5f, panel.y), ImVec2(panel.x + 0.5f, panel.y + size.y), U32(p.border), 1);
    }
    ImGui::PushFont(bold_);
    ImGui::TextUnformatted("Mixer");
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled("  changes playback only");
    if (touch_ || compact_) {
        // A close button at the top right (the toolbar's mixer button is
        // hidden in More on a phone).
        const ImVec2 back = ImGui::GetCursorScreenPos();
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 32 * k + 6 * k);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 7 * k);
        if (iconButton("##mixclose", Icon::Close, false, "Close the mixer")) state_.mixerOpen = false;
        ImGui::SetCursorScreenPos(back);
    }
    ImGui::Dummy(ImVec2(0, 2 * k));
    float master = state_.masterVolume;
    // Values beside the sliders, where the grab can't cover them.
    auto valueBeside = [&](const char* text) {
        ImGui::SameLine(0, 8 * k);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", text);
    };
    const float valueW = ImGui::CalcTextSize("R 100").x + 8 * k;
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Master");
    ImGui::SameLine(0, 10 * k);
    if (slider("##master", &master, 0, 1, ImGui::GetContentRegionAvail().x - valueW, U32(p.accent))) {
        state_.masterVolume = master;
        player_.SetMasterVolume(master);
    }
    char mv[16];
    std::snprintf(mv, sizeof mv, "%.0f%%", master * 100);
    valueBeside(mv);
    ImGui::Dummy(ImVec2(0, 2 * k));
    const bool rec = player_.HasRecording();
    bool anySolo = false;
    for (const auto& [t, m] : view_.mix) anySolo |= m.solo && ((t >= 0 && t < int(score_.tracks.size())) || (t == -1 && rec));
    // The recording first, if there is one (its mix is kept as track -1),
    // then the tracks.
    static const Track noTrack;
    for (int t = rec ? -1 : 0; t < int(score_.tracks.size()); t++) {
        const bool isRec = t < 0;
        const Track& tr = isRec ? noTrack : score_.tracks[size_t(t)];
        Mix& m = view_.mix[t];
        ImGui::PushID(t);
        // Its colour, lightened if it's too dark to show on a dark ground
        // (Guitar Pro's navy and maroon).
        ImVec4 tc = isRec ? p.accent : trackColour(tr);
        if (state_.theme != Theme::Light) {
            float luma = 0.3f * tc.x + 0.59f * tc.y + 0.11f * tc.z;
            if (luma < 0.42f) tc = Mixed(tc, ImVec4(1, 1, 1, 1), std::min(0.6f, (0.42f - luma) * 1.6f));
        }
        // Silent just now (muted, or another track is soloed): drawn quieter.
        const bool silent = m.mute || (anySolo && !m.solo);
        const float live = ease(ImGui::GetID("##live"), silent ? 0.0f : 1.0f, 12);
        // Each track is a strip: a hairline above and a wash of its
        // colour that fades out to the right, drawn under the controls
        // once their height is known.
        const ImVec2 stripAt = ImGui::GetCursorScreenPos();
        const float cw = ImGui::GetContentRegionAvail().x;
        dl->ChannelsSplit(2);
        dl->ChannelsSetCurrent(1);
        ImGui::Dummy(ImVec2(0, 3 * k));
        ImVec2 c = ImGui::GetCursorScreenPos();
        if (state_.theme != Theme::Light && !silent) fx::Glow(dl, ImVec2(c.x + 5 * k, c.y + 9 * k), 12 * k, 12 * k, U32(tc, 0.35f));
        dl->AddCircleFilled(ImVec2(c.x + 5 * k, c.y + 9 * k), 4.5f * k, U32(tc, 0.45f + 0.55f * live), 16);
        ImGui::Dummy(ImVec2(14 * k, 18 * k));
        ImGui::SameLine();
        std::string name = isRec ? "Recording" : tr.name.empty() ? "Track " + std::to_string(t + 1) : tr.name;
        ImGui::PushFont(bold_);
        ImGui::TextColored(ImVec4(p.text.x, p.text.y, p.text.z, 0.55f + 0.45f * live), "%s", name.c_str());
        ImGui::PopFont();
        float right = ImGui::GetWindowContentRegionMax().x;
        ImGui::SameLine(right - 2 * (26 * k) - 4 * k);
        auto toggle = [&](const char* label, bool& v, ImVec4 on, const char* tip) {
            ImVec2 at = ImGui::GetCursorScreenPos(), sz(26 * k, 22 * k), b(at.x + sz.x, at.y + sz.y);
            bool clicked = ImGui::InvisibleButton(label, sz);
            ImGuiID item = ImGui::GetItemID();
            const float lit = ease(item, ImGui::IsItemHovered() ? 1.0f : 0.0f, 20), lamp = ease(item + 1, v ? 1.0f : 0.0f, 16);
            // Off: a quiet key. On: lit in its colour, with a glow.
            dl->AddRectFilled(at, b, fx::Blend(U32(p.frame), U32(p.hover), lit));
            if (lamp > 0) {
                if (state_.theme != Theme::Light) fx::Halo(dl, at, b, 7 * k, U32(on, 0.3f * lamp));
                fx::VGradient(dl, at, b, U32(Mixed(on, ImVec4(1, 1, 1, 1), 0.2f), 0.95f * lamp), U32(on, 0.9f * lamp));
            }
            ImVec2 ts = ImGui::CalcTextSize(label);
            dl->AddText(ImVec2(std::round(at.x + (sz.x - ts.x) / 2), std::round(at.y + (sz.y - ts.y) / 2)),
                        fx::Blend(fx::Blend(U32(p.muted), U32(p.text), lit), IM_COL32_WHITE, lamp), label);
            tooltip(tip);
            if (clicked) v = !v;
            return clicked;
        };
        bool changed = toggle("M", m.mute, ImVec4(0.86f, 0.30f, 0.30f, 1), "Mute");
        ImGui::SameLine(0, 4 * k);
        changed |= toggle("S", m.solo, ImVec4(0.85f, 0.62f, 0.10f, 1), "Solo");
        ImGui::TextDisabled("%s", isRec ? "The song as recorded" : tr.Percussion() ? "Drums" : instrumentName(tr.program));
        float vol = m.volume * 100;
        float half = (ImGui::GetContentRegionAvail().x - 2 * valueW - 12 * k) / 2;
        if (isRec) half = half * 2 + valueW + 6 * k;  // no pan: its volume takes the row
        const ImU32 fill = fx::Blend(U32(p.muted), U32(tc), 0.25f + 0.75f * live);
        if (slider("##vol", &vol, 0, 150, half, fill)) {
            m.volume = vol / 100;
            changed = true;
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
            m.volume = 1;
            changed = true;
        }
        tooltip("Volume. Double-click to reset.");
        char vt[16];
        std::snprintf(vt, sizeof vt, "%.0f%%", m.volume * 100);
        valueBeside(vt);
        if (isRec) {
            if (changed) player_.SetRecordingMix(m);
            if (localRecording()) {
                ImGui::TextDisabled("%s", u8(fs::u8path(view_.recording).filename()).c_str());
                // (Full-size on a touch screen, and Remove well away from Sync.)
                auto button = [&](const char* label) { return touch_ ? ImGui::Button(label) : ImGui::SmallButton(label); };
                if (button(view_.sync.empty() ? "Sync it" : "Sync")) syncRequested_ = true;
                tooltip("Line the tab up with the recording: tap along, and nudge");
                ImGui::SameLine(0, (touch_ ? 28 : 8) * k);
                if (button("Remove")) removeRecording();
            }
            ImGui::Dummy(ImVec2(0, 2 * k));
            ImVec2 a(stripAt.x - 14 * k, stripAt.y - 3 * k), b(stripAt.x + cw + 14 * k, ImGui::GetCursorScreenPos().y - 3 * k);
            dl->ChannelsSetCurrent(0);
            dl->AddLine(ImVec2(a.x, a.y + 0.5f), ImVec2(b.x, a.y + 0.5f), U32(p.border, 0.8f), 1);
            float wash = (state_.theme == Theme::Light ? 0.10f : 0.13f) * (0.3f + 0.7f * live);
            fx::HGradient(dl, ImVec2(a.x, a.y + 1), ImVec2(a.x + (b.x - a.x) * 0.8f, b.y), U32(tc, wash), U32(tc, 0));
            dl->ChannelsMerge();
            ImGui::PopID();
            continue;
        }
        ImGui::SameLine(0, 6 * k);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, valueW - ImGui::CalcTextSize(vt).x - 8 * k));
        float pan = m.pan < 0 ? tr.balance / 16.0f : m.pan;
        int panPct = int(std::lround((pan - 0.5f) * 200));
        char fmt[32];
        std::snprintf(fmt, sizeof fmt, panPct == 0 ? "C" : panPct < 0 ? "L %d" : "R %d", std::abs(panPct));
        // Pan: filled out from the centre, which has a notch.
        if (slider("##pan", &pan, 0, 1, half, fill, 0.5f)) {
            m.pan = pan;
            changed = true;
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
            m.pan = -1;
            changed = true;
        }
        tooltip("Pan. Double-click to reset.");
        valueBeside(fmt);
        if (changed) player_.SetMix(t, m);
        ImGui::Dummy(ImVec2(0, 2 * k));
        {
            ImVec2 a(stripAt.x - 14 * k, stripAt.y - 3 * k), b(stripAt.x + cw + 14 * k, ImGui::GetCursorScreenPos().y - 3 * k);
            dl->ChannelsSetCurrent(0);
            dl->AddLine(ImVec2(a.x, a.y + 0.5f), ImVec2(b.x, a.y + 0.5f), U32(p.border, 0.8f), 1);
            float wash = (state_.theme == Theme::Light ? 0.10f : 0.13f) * (0.3f + 0.7f * live);
            fx::HGradient(dl, ImVec2(a.x, a.y + 1), ImVec2(a.x + (b.x - a.x) * 0.8f, b.y), U32(tc, wash), U32(tc, 0));
            dl->ChannelsMerge();
        }
        ImGui::PopID();
    }
    // A recording to play along with, for a tab that hasn't one.
    if (!rec && !score_.recording) {
        ImGui::Dummy(ImVec2(0, 4 * k));
        ImVec2 a = ImGui::GetCursorScreenPos();
        dl->AddLine(ImVec2(a.x - 14 * k, a.y + 0.5f), ImVec2(a.x + ImGui::GetContentRegionAvail().x + 14 * k, a.y + 0.5f), U32(p.border, 0.8f), 1);
        ImGui::Dummy(ImVec2(0, 4 * k));
        ImGui::PushFont(bold_);
        ImGui::TextUnformatted("Play along with a recording");
        ImGui::PopFont();
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", plat_->CanPickAudio() ? (touch_ ? "The song itself, from an MP3, WAV, FLAC or Ogg file: add one."
                                                                  : "The song itself, from an MP3, WAV, FLAC or Ogg file: add one, or drop it on the window.")
                                                         : "The song itself, from an MP3, WAV, FLAC or Ogg file: drop one on the window.");
        ImGui::PopTextWrapPos();
        if (plat_->CanPickAudio() && ImGui::Button("Add a recording")) addRecordingClicked();
    }
    chromeShadow(dl, panel, size);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

}  // namespace fw
