// The keyboard: transport, view and file keys, and the editing keys of
// edit mode.
#include "app.h"

#include <algorithm>
#include <cmath>

#include "app_internal.h"
#include "imgui_internal.h"

namespace fw {

void App::keys() {
    ImGuiIO& io = ImGui::GetIO();
    const bool back = backPending_;
    backPending_ = false;
    // The on-screen keyboard put away: the text box lets go of it, so a
    // tap on the box brings it back.
    if ((keyboardHidden_ || back) && io.WantTextInput) {
        keyboardHidden_ = false;
        ImGui::ClearActiveID();
        return;
    }
    keyboardHidden_ = false;
    // Full screen, whatever else is open.
    if (ImGui::IsKeyPressed(ImGuiKey_F11, false)) setFullScreen(!plat_->FullScreen());
    if (io.WantTextInput) return;
    if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        // Esc closes a dropdown (modal dialogs see to their own).
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::ClosePopupsExceptModals();
        return;
    }
    auto pressed = [](ImGuiKey key, bool repeat = false) { return ImGui::IsKeyPressed(key, repeat); };
    const bool ctrl = io.KeyCtrl, shift = io.KeyShift, alt = io.KeyAlt;
    if (ctrl && pressed(ImGuiKey_O)) openRequested_ = true;
    if (ctrl && pressed(ImGuiKey_T)) state_.theme = NextTheme(state_.theme);
    if (pressed(ImGuiKey_F1)) helpRequested_ = true;
    if (ctrl && pressed(ImGuiKey_Comma)) settingsRequested_ = true;
    // Esc leaves full screen, once it has nothing else to drop (a
    // selection, edit mode: below).
    if (pressed(ImGuiKey_Escape) && plat_->FullScreen() && !back && !(loaded_ && (vs_.hasSelection || editMode_))) setFullScreen(false);
    // Back with nothing open to close: the mixer, then out of the app.
    if (back && !(loaded_ && (vs_.hasSelection || editMode_))) {
        if (state_.mixerOpen && loaded_) state_.mixerOpen = false;
        else plat_->ToBack();
    }
    if (loaded_ && pressed(ImGuiKey_F3)) toggleMultitrack();
    if (loaded_ && !editMode_) {
        if (pressed(ImGuiKey_PageDown, true)) pageKey_ = 1;
        if (pressed(ImGuiKey_PageUp, true)) pageKey_ = -1;
        if (pressed(ImGuiKey_End)) pageKey_ = 2;
        if (ctrl && pressed(ImGuiKey_Home)) pageKey_ = -2;
    }
    if (loaded_ && pressed(ImGuiKey_F9)) {
        loop_ = !loop_;
        applyRange();
    }
    if (loaded_ && view_.highway && !ctrl && !alt && pressed(ImGuiKey_N)) state_.highwayNotes = !state_.highwayNotes;
    if (loaded_ && !ctrl && !alt && pressed(ImGuiKey_Tab)) {
        int n = int(score_.tracks.size());
        if (view_.highway) {
            // On the highway: the next track it can show.
            auto st = highwayTracks();
            auto it = std::find(st.begin(), st.end(), highwayTrack());
            if (it != st.end() && st.size() > 1) {
                int i = int(it - st.begin()), m = int(st.size());
                view_.highwayTrack = st[size_t((i + (shift ? m - 1 : 1)) % m)];
                message(score_.tracks[size_t(view_.highwayTrack)].name);
            }
        } else if (view_.tracks.size() == 1) {
            showOnly((view_.tracks[0].track + (shift ? n - 1 : 1)) % n);
        }
    }
    if (ctrl && (pressed(ImGuiKey_Equal, true) || pressed(ImGuiKey_KeypadAdd, true))) {
        state_.zoom = std::min(kZoomMax, state_.zoom * 1.1f);
        layoutDirty_ = true;
    }
    if (ctrl && (pressed(ImGuiKey_Minus, true) || pressed(ImGuiKey_KeypadSubtract, true))) {
        state_.zoom = std::max(kZoomMin, state_.zoom / 1.1f);
        layoutDirty_ = true;
    }
    if (ctrl && pressed(ImGuiKey_0)) {
        state_.zoom = 1;
        layoutDirty_ = true;
    }
    if (!loaded_) return;
    if (ctrl && pressed(ImGuiKey_S) && modified()) save();
    if (ctrl && (pressed(ImGuiKey_Z, true) && !shift)) {
        if (hist_.Undo(score_, caret_)) afterEdit();
    }
    if (ctrl && (pressed(ImGuiKey_Y, true) || (shift && pressed(ImGuiKey_Z, true)))) {
        if (hist_.Redo(score_, caret_)) afterEdit();
    }
    if (ctrl && pressed(ImGuiKey_L)) {
        loop_ = !loop_;
        applyRange();
    }
    if (pressed(ImGuiKey_Space)) togglePlay();
    if (ctrl && pressed(ImGuiKey_G)) goToRequested_ = true;
    // Speed in steps of 5%.
    if (!ctrl && !alt && (pressed(ImGuiKey_LeftBracket, true) || pressed(ImGuiKey_RightBracket, true))) {
        double d = pressed(ImGuiKey_RightBracket, true) ? 0.05 : -0.05;
        speed_ = std::clamp(std::round((speed_ + d) * 20) / 20, kSpeedMin, kSpeedMax);
        player_.SetSpeed(speed_);
        message("Speed " + std::to_string(int(std::lround(speed_ * 100))) + "%");
    }
    // The loop moves on or back by its own length, for practising a run a
    // few bars at a time.
    if (!ctrl && alt && !editMode_ && vs_.hasSelection && (pressed(ImGuiKey_LeftArrow, true) || pressed(ImGuiKey_RightArrow, true))) {
        int dir = pressed(ImGuiKey_RightArrow, true) ? 1 : -1;
        int a = barOfTick(vs_.selFrom), z = barOfTick(std::max(vs_.selFrom, vs_.selTo - 1));
        int n = z - a + 1;
        int na = std::clamp(a + dir * n, 0, std::max(0, score_.Bars() - n));
        const auto& mbs = score_.masterBars;
        setSelection(mbs[size_t(na)].start, mbs[size_t(na + n - 1)].start + mbs[size_t(na + n - 1)].Duration());
        player_.Seek(selectionStart());
        ensureVisible(na, false);
        lastUserScroll_ = -10;
        return;
    }
    if (pressed(ImGuiKey_Home) && !ctrl) {
        player_.Seek(selectionStart());
        if (!vs_.hasSelection) wantScrollY_ = 0;
    }
    if (pressed(ImGuiKey_Escape)) {
        if (vs_.hasSelection) clearSelection();
        else if (editMode_) editMode_ = false;
    }
    if (!ctrl && !alt && pressed(ImGuiKey_M)) {
        state_.metronome = !state_.metronome;
        player_.SetClick(state_.metronome);
    }
    if (!ctrl && !alt && pressed(ImGuiKey_E)) {
        editMode_ = !editMode_;
        pendingDigit_ = -1;
        if (editMode_) {
            setHighway(false);
            ClampCaret(score_, caret_);
            ensureVisible(caret_.bar, false);
        }
        return;
    }
    if (editMode_) {
        editKeys();
        return;
    }
    // 1 to 9: the loops kept with the song.
    if (!ctrl && !alt && !shift)
        for (int i = 0; i < 9 && i < int(view_.loops.size()); i++)
            if (pressed(ImGuiKey(ImGuiKey_1 + i)) || pressed(ImGuiKey(ImGuiKey_Keypad1 + i))) {
                pickLoop(i);
                message("Loop: " + loopName(view_.loops[size_t(i)]));
            }
    if (!ctrl && !alt && pressed(ImGuiKey_C)) {
        state_.countIn = !state_.countIn;
        player_.SetCountIn(state_.countIn);
    }
    if (!ctrl && !alt && pressed(ImGuiKey_H)) {
        if (ImGui::GetIO().KeyShift) {
            state_.highwayStyle = HighwayStyle((int(state_.highwayStyle) + 1) % kHighwayStyles);
            setHighway(true);
        } else {
            setHighway(!view_.highway);
        }
    }
    if (!ctrl && !alt && pressed(ImGuiKey_V)) {
        view_.horizontal = !view_.horizontal;
        layoutDirty_ = true;
    }
    // Arrows step a bar through what's played.
    if (pressed(ImGuiKey_LeftArrow, true) || pressed(ImGuiKey_RightArrow, true)) {
        int dir = pressed(ImGuiKey_RightArrow, true) ? 1 : -1;
        int play = std::max(0, seq_.PlayAt(player_.Position()));
        double into = player_.Position() - seq_.plays[size_t(play)].sec;
        if (dir < 0 && into > 0.6) dir = 0;  // back to this bar's start first
        int to = std::clamp(play + dir, 0, int(seq_.plays.size()) - 1);
        player_.Seek(seq_.plays[size_t(to)].sec);
        int bar = seq_.plays[size_t(to)].bar;
        ensureVisible(bar, false);
        lastUserScroll_ = -10;
    }
}

void App::editKeys() {
    ImGuiIO& io = ImGui::GetIO();
    auto pressed = [](ImGuiKey key, bool repeat = true) { return ImGui::IsKeyPressed(key, repeat); };
    const bool ctrl = io.KeyCtrl, alt = io.KeyAlt, shift = io.KeyShift;
    ClampCaret(score_, caret_);
    Caret before = caret_;
    // Moving.
    if (alt && pressed(ImGuiKey_UpArrow)) {
        if (!edit([&] { return MoveString(score_, caret_, +1); })) message("Can't move it up a string", true);
    } else if (alt && pressed(ImGuiKey_DownArrow)) {
        if (!edit([&] { return MoveString(score_, caret_, -1); })) message("Can't move it down a string", true);
    } else if (pressed(ImGuiKey_UpArrow)) {
        caret_.string = std::min(caret_.string + 1, std::max(1, score_.tracks[size_t(caret_.track)].staves[size_t(caret_.staff)].Strings()));
    } else if (pressed(ImGuiKey_DownArrow)) {
        caret_.string = std::max(1, caret_.string - 1);
    } else if (ctrl && pressed(ImGuiKey_LeftArrow)) {
        CaretNextBar(score_, caret_, -1);
    } else if (ctrl && pressed(ImGuiKey_RightArrow)) {
        CaretNextBar(score_, caret_, +1);
    } else if (pressed(ImGuiKey_LeftArrow)) {
        CaretNextBeat(score_, caret_, -1);
    } else if (pressed(ImGuiKey_RightArrow)) {
        CaretNextBeat(score_, caret_, +1);
    } else if (pressed(ImGuiKey_PageDown) || pressed(ImGuiKey_PageUp)) {
        // Between the staves of a track and between tracks shown.
        int dir = pressed(ImGuiKey_PageDown) ? 1 : -1;
        std::vector<std::pair<int, int>> rows;
        for (const auto& v : view_.tracks)
            for (int s = 0; s < int(score_.tracks[size_t(v.track)].staves.size()); s++) rows.push_back({v.track, s});
        auto it = std::find(rows.begin(), rows.end(), std::make_pair(caret_.track, caret_.staff));
        int i = it == rows.end() ? 0 : int(it - rows.begin()) + dir;
        i = std::clamp(i, 0, int(rows.size()) - 1);
        caret_.track = rows[size_t(i)].first;
        caret_.staff = rows[size_t(i)].second;
        ClampCaret(score_, caret_);
    }
    if (caret_.bar != before.bar || caret_.beat != before.beat || caret_.track != before.track) {
        pendingDigit_ = -1;
        ensureVisible(caret_.bar, false);
        if (!player_.Playing()) {
            const Staff& st = score_.tracks[size_t(caret_.track)].staves[size_t(caret_.staff)];
            const auto& beats = st.bars[size_t(caret_.bar)].voices[size_t(caret_.voice)].beats;
            seekTick(score_.masterBars[size_t(caret_.bar)].start + beats[size_t(caret_.beat)].start);
        }
    }
    if (caret_.string != before.string) pendingDigit_ = -1;
    if (shift && pressed(ImGuiKey_Delete, false)) {
        Caret c = caret_;
        edit([&] { return DeleteBeat(score_, c); });
        caret_ = c;
        ClampCaret(score_, caret_);
        return;
    }
    if (ctrl || alt) {
        if (ctrl && pressed(ImGuiKey_Delete)) {
            Caret c = caret_;
            edit([&] { return DeleteBeat(score_, c); });
            caret_ = c;
            ClampCaret(score_, caret_);
        }
        return;
    }
    // Frets: a second digit soon after the first makes 10 and up.
    for (int d = 0; d <= 9; d++) {
        if (!pressed(ImGuiKey(ImGuiKey_0 + d), false) && !pressed(ImGuiKey(ImGuiKey_Keypad0 + d), false)) continue;
        int fret = d;
        bool same = pendingDigit_ >= 0 && now_ - pendingDigitAt_ < kDigitWait && pendingCaret_.bar == caret_.bar &&
                    pendingCaret_.beat == caret_.beat && pendingCaret_.string == caret_.string && pendingCaret_.track == caret_.track;
        if (same && pendingDigit_ * 10 + d <= kMaxFret) {
            fret = pendingDigit_ * 10 + d;
            hist_.MergeNext();  // "12" is one step to undo
        }
        edit([&] { return SetFret(score_, caret_, fret); });
        // Changed or not (the fret already there, typed again), a second
        // digit may follow.
        pendingDigit_ = fret < 10 ? d : -1;
        pendingDigitAt_ = now_;
        pendingCaret_ = caret_;
        if (!Editable(score_.tracks[size_t(caret_.track)].staves[size_t(caret_.staff)]))
            message("Only stringed tracks with tab can be edited", true);
    }
    if (pressed(ImGuiKey_Delete, false) || pressed(ImGuiKey_Backspace, false)) edit([&] { return DeleteNote(score_, caret_); });
    if (pressed(ImGuiKey_KeypadAdd, false) || pressed(ImGuiKey_Equal, false))  // = or + on the main row
        edit([&] { return ChangeDuration(score_, caret_, +1); });
    if (pressed(ImGuiKey_KeypadSubtract, false) || pressed(ImGuiKey_Minus, false)) edit([&] { return ChangeDuration(score_, caret_, -1); });
    if (pressed(ImGuiKey_Period, false) || pressed(ImGuiKey_KeypadDecimal, false)) edit([&] { return ToggleDot(score_, caret_); });
    if (pressed(ImGuiKey_Slash, false) || pressed(ImGuiKey_KeypadDivide, false)) edit([&] { return ToggleTriplet(score_, caret_); });
    if (pressed(ImGuiKey_Insert, false)) edit([&] { return InsertBeat(score_, caret_); });
    if (pressed(ImGuiKey_R, false)) edit([&] { return MakeRest(score_, caret_); });
    struct {
        ImGuiKey key;
        Effect effect;
    } techniques[] = {
        // Guitar Pro 7's keys, and a few easier to remember.
        {ImGuiKey_H, Effect::HammerPull}, {ImGuiKey_S, Effect::Slide},    {ImGuiKey_B, Effect::Bend},
        {ImGuiKey_V, Effect::Vibrato},    {ImGuiKey_P, Effect::PalmMute}, {ImGuiKey_X, Effect::Dead},
        {ImGuiKey_O, Effect::Ghost},      {ImGuiKey_G, Effect::Ghost},    {ImGuiKey_I, Effect::LetRing},
        {ImGuiKey_L, Effect::Tie},        {ImGuiKey_T, Effect::Tie},      {ImGuiKey_Semicolon, Effect::Accent},
        {ImGuiKey_A, Effect::Accent}};
    for (const auto& t : techniques)
        if (pressed(t.key, false)) edit([&] { return ToggleEffect(score_, caret_, t.effect); });
}

}  // namespace fw
