// The highway (H) in place of the score: fretboard lanes for strings, a
// falling keyboard roll, a drum kit; their Notes and View controls and
// the track picker.
#include "app.h"

#include <algorithm>
#include <cmath>

#include "app_internal.h"
#include "colours.h"
#include "drumview.h"
#include "highwayview.h"
#include "pianoview.h"
#include "singview.h"

namespace fw {

void App::setHighway(bool on) {
    if (view_.highway == on) return;
    view_.highway = on;
    if (on) {
        editMode_ = false;
        pendingDigit_ = -1;
    } else if (loaded_ && !seq_.plays.empty()) {
        // Back on the score on the highway's instrument: as well as the
        // tracks shown before if it was one of them, or alone if not.
        const int track = highwayTrack();
        bool shown = false;
        for (const auto& v : view_.tracks) shown |= v.track == track;
        if (track >= 0 && !shown) {
            defaultTracks(track);
            layoutDirty_ = true;
        }
        // Back on the score where the highway had got to.
        int play = std::max(0, seq_.PlayAt(player_.Position()));
        ensureVisible(seq_.plays[size_t(play)].bar, true);
    }
}

std::vector<int> App::highwayTracks() const {
    std::vector<int> out;
    for (int t = 0; t < int(score_.tracks.size()); t++) {
        const Track& tr = score_.tracks[size_t(t)];
        if (!tr.staves.empty() && (IsDrums(tr) || IsVocal(tr) || !tr.Main().tuning.empty())) out.push_back(t);
    }
    return out;
}

int App::highwayTrack() const {
    auto st = highwayTracks();
    if (std::find(st.begin(), st.end(), view_.highwayTrack) != st.end()) return view_.highwayTrack;
    for (const auto& v : view_.tracks)
        if (std::find(st.begin(), st.end(), v.track) != st.end()) return v.track;
    return st.empty() ? -1 : st.front();
}

// highwayTrackPicker puts the highway's tracks top left, one button each
// as the styles are top right; a list instead when they don't fit before
// right. Picking one changes only the highway, not the score's tracks.
void App::highwayTrackPicker(ImVec2 at, float right, int track) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_;
    auto st = highwayTracks();
    if (st.empty() || track < 0) return;
    auto nameOf = [&](int t) {
        const Track& tr = score_.tracks[size_t(t)];
        std::string n = tr.name.empty() ? "Track " + std::to_string(t + 1) : tr.name;
        if (n.size() > 32) n = n.substr(0, 30) + "\xE2\x80\xA6";
        return n;
    };
    std::vector<std::string> labels;
    float tw = 0;
    for (int t : st) {
        labels.push_back(nameOf(t) + "##hwt" + std::to_string(t));
        tw += ImGui::CalcTextSize(labels.back().c_str(), nullptr, true).x + 20 * k;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto frame = [&](float w) { floatFrame(dl, ImVec2(at.x - 1, at.y - 1), ImVec2(at.x + w + 1, at.y + ImGui::GetFontSize() + 14 * k + 1)); };
    const char* tip = "The track on the highway (Tab / Shift+Tab: next / previous)";
    if (st.size() == 1 || at.x + tw <= right) {
        frame(tw);
        ImGui::SetCursorScreenPos(at);
        for (size_t i = 0; i < st.size(); i++) {
            if (i) ImGui::SameLine(0, 0);
            if (pill(labels[i].c_str(), st[i] == track, st.size() > 1 ? tip : nullptr)) view_.highwayTrack = st[i];
        }
        return;
    }
    // Too many to fit: the one shown, and a list.
    std::string label = nameOf(track) + "      ##hwtl";
    float w = ImGui::CalcTextSize(label.c_str(), nullptr, true).x + 20 * k;
    frame(w);
    ImGui::SetCursorScreenPos(at);
    if (pill(label.c_str(), true, tip)) ImGui::OpenPopup("hwtracks");
    ImVec2 c(at.x + w - 14 * k, at.y + (ImGui::GetFontSize() + 14 * k) / 2);
    dl->AddTriangleFilled(ImVec2(c.x - 4 * k, c.y - 2 * k), ImVec2(c.x + 4 * k, c.y - 2 * k), ImVec2(c.x, c.y + 3 * k), U32(p.text, 0.8f));
    ImGui::SetNextWindowPos(ImVec2(at.x - 1, at.y + ImGui::GetFontSize() + 18 * k), ImGuiCond_Appearing);
    popupFade("hwtracks");
    if (!ImGui::BeginPopup("hwtracks")) {
        popupClosed("hwtracks");
        return;
    }
    popupBegun("hwtracks");
    for (int t : st) {
        const Track& tr = score_.tracks[size_t(t)];
        std::string row = nameOf(t) + "##hwr" + std::to_string(t);
        if (ImGui::Selectable(row.c_str(), t == track, 0, ImVec2(220 * k, touch_ ? rowH() : 0))) view_.highwayTrack = t;
        if (!compact_) {
            ImGui::SameLine(230 * k);
            if (touch_) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowH() - ImGui::GetFontSize()) / 2);
            ImGui::TextColored(p.muted, "%s", IsDrums(tr) ? "Drums" : instrumentName(tr.program));
        }
    }
    ImGui::EndPopup();
    ImGui::PopStyleVar();
}

// highwayBasics fills in what every highway view is drawn from, but for
// how far ahead it shows: the time, the loop, the font, scale and theme.
void App::highwayBasics(ViewDraw& d, double pos) {
    d.now = pos;
    double a = 0, b = 0;
    d.selection = selectionSpan(a, b);
    d.selA = a;
    d.selB = b;
    d.looping = loop_;
    d.rest = restSec();
    if (d.rest > 0) {
        int beats = 4;
        seq_.BarBeats(a, beats, d.restBeat);
    }
    d.label = ui_;
    d.k = scale_;
    d.theme = state_.theme;
}

// highwayShown notes, for the overview strip, where we are and the bars
// coming down.
void App::highwayShown(double pos, double ahead) {
    vs_.cursorTick = (player_.Playing() || pos > 0.001) && !seq_.plays.empty() ? seq_.WrittenTick(score_, cursorSec(pos)) : -1;
    if (!seq_.plays.empty()) {
        hwFirstBar_ = seq_.plays[size_t(std::max(0, seq_.PlayAt(pos)))].bar;
        hwLastBar_ = seq_.plays[size_t(std::max(0, seq_.PlayAt(std::min(seq_.length, pos + ahead))))].bar;
    }
}

// highwayButtons puts Notes and View top right of a highway view (at, size),
// after the three styles when the view is the strings', and begins View's
// list: true if it's open, for the caller to fill and end with
// highwayListEnd.
bool App::highwayButtons(ImVec2 at, ImVec2 size, const HighwayButtons& ids) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_;
    static const char* names[kHighwayStyles] = {"Lanes##hs", "Fretboard##hs", "Scroll##hs"};
    static const char* tips[kHighwayStyles] = {"A lane per string, as in Guitar Hero (Shift+H)", "Notes at their fret and string, as in Rocksmith (Shift+H)",
                                               "A tab staff scrolling past a play line, as in a classic rhythm game (Shift+H)"};
    float sw = 0;
    if (ids.styles)
        for (const char* nm : names) sw += ImGui::CalcTextSize(nm, nullptr, true).x + 20 * k;
    // The three styles are one control, as the views on the toolbar
    // are; Notes and View are a button each beside it.
    const float notesW = ImGui::CalcTextSize("Notes").x + 20 * k, viewW = ImGui::CalcTextSize("View    ").x + 20 * k, gap = 9 * k;
    const float extraW = ids.extra ? ImGui::CalcTextSize(ids.extra, nullptr, true).x + 20 * k + gap : 0;
    // Too narrow for them beside the track's name (a phone): the styles go
    // at the top of View's list instead.
    const bool stylesListed = ids.styles && notesW + gap + viewW + extraW + sw + gap + 180 * k > size.x - 42 * k;
    const bool stylesShown = ids.styles && !stylesListed;
    const float w = (stylesShown ? sw + gap + notesW + gap + viewW : notesW + gap + viewW) + extraW, ph = ImGui::GetFontSize() + 14 * k;
    hwStyleW_ = w;
    ImVec2 pa(std::round(at.x + size.x - w - 14 * k), std::round(at.y + 10 * k));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto frame = [&](float x, float fw) { floatFrame(dl, ImVec2(x - 1, pa.y - 1), ImVec2(x + fw + 1, pa.y + ph + 1)); };
    const float notesX = (stylesShown ? pa.x + sw + gap : pa.x) + extraW;
    if (stylesShown) frame(pa.x, sw);
    if (ids.extra) frame(notesX - extraW, extraW - gap);
    frame(notesX, notesW);
    frame(notesX + notesW + gap, viewW);
    ImGui::SetCursorScreenPos(pa);
    if (stylesShown) {
        for (int i = 0; i < kHighwayStyles; i++) {
            if (i) ImGui::SameLine(0, 0);
            if (pill(names[i], state_.highwayStyle == HighwayStyle(i), tips[i])) state_.highwayStyle = HighwayStyle(i);
        }
        ImGui::SameLine(0, gap);
    }
    if (ids.extra) {
        const bool hit = pill(ids.extra, false, ids.extraTip);
        if (ids.extraClicked) *ids.extraClicked = hit;
        ImGui::SameLine(0, gap);
    }
    if (pill(ids.notes, state_.highwayNotes, ids.notesTip)) state_.highwayNotes = !state_.highwayNotes;
    ImGui::SameLine(0, gap);
    // View opens a list: an arrow says so, as on the track list.
    const bool viewOpen = ImGui::IsPopupOpen(ids.list);
    if (pill(ids.view, viewOpen, ids.viewTip)) ImGui::OpenPopup(ids.list);
    ImVec2 c(std::round(pa.x + w - 13 * k), std::round(pa.y + ph / 2));
    dl->AddTriangleFilled(ImVec2(c.x - 4 * k, c.y - 2 * k), ImVec2(c.x + 4 * k, c.y - 2 * k), ImVec2(c.x, c.y + 3 * k), U32(viewOpen ? p.accent : p.muted));
    ImGui::SetNextWindowPos(ImVec2(pa.x + w + 1, pa.y + ph + 5 * k), ImGuiCond_Appearing, ImVec2(1, 0));
    popupFade(ids.list);
    if (!ImGui::BeginPopup(ids.list)) {
        popupClosed(ids.list);
        return false;
    }
    popupBegun(ids.list);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * k, 8 * k));
    if (stylesListed) {
        ImGui::TextDisabled("Style");
        static const char* plain[kHighwayStyles] = {"Lanes", "Fretboard", "Scroll"};
        for (int i = 0; i < kHighwayStyles; i++) {
            if (i) ImGui::SameLine(0, 0);
            if (pill(plain[i], state_.highwayStyle == HighwayStyle(i), nullptr)) state_.highwayStyle = HighwayStyle(i);
        }
        ImGui::Separator();
    }
    return true;
}

void App::highwayListEnd() {
    ImGui::PopStyleVar();
    ImGui::EndPopup();
    ImGui::PopStyleVar();
}

// viewSlider is a row of a View list: what it sets, the slider, and the
// line left open beside it for the caller to write the value.
bool App::viewSlider(const char* title, const char* id, float* v, float lo, float hi) {
    ImGui::TextDisabled("%s", title);
    bool changed = slider(id, v, lo, hi, 220 * scale_, U32(PaletteOf(state_.theme).accent));
    ImGui::SameLine(0, 10 * scale_);
    ImGui::AlignTextToFramePadding();
    return changed;
}

// aheadSlider is the row that sets how far ahead a view shows.
void App::aheadSlider(const char* id) {
    viewSlider(touch_ ? "Shows ahead (pinch)" : "Shows ahead (Ctrl+wheel)", id, &state_.highwayAhead, kAheadMin, kAheadMax);
    ImGui::Text("%.1f s", state_.highwayAhead);
}

// highwayEnd is what every highway view ends with: the wheel, the shadow
// of the bars above, and the track picker over it all. The wheel moves
// through the song a beat at a time; Ctrl+wheel shows more or less of
// what's coming (up shows less, spread wider), or in the scroll style
// runs it faster or slower.
void App::highwayEnd(ImVec2 at, ImVec2 size, int track, bool scroll) {
    const float k = scale_;
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsWindowHovered() && io.MouseWheel != 0) {
        if (io.KeyCtrl) {
            float f = io.MouseWheel > 0 ? 1.1f : 1 / 1.1f;
            if (scroll) state_.scrollSpeed = std::clamp(state_.scrollSpeed * f, kScrollSpeedMin, kScrollSpeedMax);
            else state_.highwayAhead = std::clamp(state_.highwayAhead / f, kAheadMin, kAheadMax);
        } else {
            double beat = std::max(0.05, seq_.BeatSecAt(score_, player_.Position()));
            player_.Seek(std::clamp(player_.Position() - double(io.MouseWheel) * beat, 0.0, seq_.length));
        }
    }
    // A finger drags the song along: down (or left, scrolling) brings
    // what's coming closer, a beat for every 60 points.
    if (touch_ && !pinching_ && ImGui::IsWindowHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 8 * k)) {
        const float d = scroll ? -io.MouseDelta.x : io.MouseDelta.y;
        if (d != 0) {
            double beat = std::max(0.05, seq_.BeatSecAt(score_, player_.Position()));
            player_.Seek(std::clamp(player_.Position() + double(d) / (60 * k) * beat, 0.0, seq_.length));
        }
    }
    chromeShadow(ImGui::GetWindowDrawList(), at, size);
    highwayTrackPicker(ImVec2(std::round(at.x + 14 * k), std::round(at.y + 10 * k)), at.x + size.x - hwStyleW_ - 28 * k, track);
}

void App::pianoView(ImVec2 size, int track) {
    if (track != pianoTrack_ || pianoStamp_ != seqStamp_) {
        piano_ = BuildPianoRoll(score_, seq_, track);
        pianoTrack_ = track;
        pianoStamp_ = seqStamp_;
    }
    double pos = smoothPosition();
    PianoDraw d;
    d.roll = &piano_;
    highwayBasics(d, pos);
    d.ahead = double(state_.highwayAhead) * speed_;
    d.names = state_.highwayNotes;
    d.inverse = state_.pianoInverse;
    d.number = highwaySmall_ ? highwaySmall_ : scoreBold_;
    highwayShown(pos, d.ahead);
    ImVec2 at = ImGui::GetCursorScreenPos();
    DrawPiano(ImGui::GetWindowDrawList(), at, size, d);
    if (highwayButtons(at, size, {"Notes##pn", "Note names on the notes (N)", "View    ##pv", "How far ahead, key colours", "pnview"})) {
        aheadSlider("##pa");
        check("Inverse key colours (dark keyboard)", &state_.pianoInverse);
        ImGui::TextDisabled("Colours");
        colourGrid({{HandKey(0), {HandColour(0, state_.theme), "Right hand"}}, {HandKey(1), {HandColour(1, state_.theme), "Left hand"}}}, 2, ColourSet::Hands);
        highwayListEnd();
    }
    highwayEnd(at, size, track);
}

// The sing view: a vocal part's notes scrolling past, as SingStar shows
// them, with the lyrics underneath. It shows more of the song than the
// other views, for reading ahead.
void App::singView(ImVec2 size, int track) {
    if (track != singTrack_ || singStamp_ != seqStamp_ || singLyrics_ != lyricsVersion_) {
        sing_ = BuildSingChart(score_, seq_, track, &view_.lyrics);
        singTrack_ = track;
        singStamp_ = seqStamp_;
        singLyrics_ = lyricsVersion_;
    }
    double pos = smoothPosition();
    SingDraw d;
    d.chart = &sing_;
    highwayBasics(d, pos);
    d.ahead = double(state_.highwayAhead) * 2 * speed_;
    d.names = state_.highwayNotes;
    d.lyric = scoreBold_;
    d.number = highwaySmall_ ? highwaySmall_ : scoreBold_;
    highwayShown(pos, d.ahead);
    ImVec2 at = ImGui::GetCursorScreenPos();
    DrawSing(ImGui::GetWindowDrawList(), at, size, d);
    bool findLyrics = false;
    HighwayButtons ids{"Notes##sn", "Note names on the notes (N)", "View    ##sv", "How far ahead", "sgview"};
    ids.extra = "Lyrics##sl";
    ids.extraTip = sing_.found ? "Lyrics found online: change them, or put back the tab's own" : "Find lyrics online for this track";
    ids.extraClicked = &findLyrics;
    const bool listOpen = highwayButtons(at, size, ids);
    if (findLyrics) {
        lyricsRequested_ = true;
        view_.highwayTrack = track;
    }
    if (listOpen) {
        aheadSlider("##sa");
        highwayListEnd();
    }
    highwayEnd(at, size, track);
}

void App::drumView(ImVec2 size, int track) {
    if (track != drumTrack_ || drumStamp_ != seqStamp_ || drumLeft_ != state_.drumsLeftHanded) {
        drums_ = BuildDrumChart(score_, seq_, track, state_.drumsLeftHanded);
        drumTrack_ = track;
        drumStamp_ = seqStamp_;
        drumLeft_ = state_.drumsLeftHanded;
    }
    double pos = smoothPosition();
    DrumDraw d;
    d.chart = &drums_;
    highwayBasics(d, pos);
    d.ahead = double(state_.highwayAhead) * speed_;
    d.speed = speed_;
    d.names = state_.highwayNotes;
    d.splitKick = state_.drumsSplitKick;
    d.spread = state_.drumsWidth;
    d.number = highwaySmall_ ? highwaySmall_ : scoreBold_;
    highwayShown(pos, d.ahead);
    ImVec2 at = ImGui::GetCursorScreenPos();
    DrawDrums(ImGui::GetWindowDrawList(), at, size, d);
    if (highwayButtons(at, size, {"Notes##dn", "Each piece's name on its notes (N)", "View    ##dv", "How far ahead, which way round the kit is", "drview"})) {
        aheadSlider("##da");
        viewSlider("Kit width", "##dw", &state_.drumsWidth, kDrumsWidthMin, kDrumsWidthMax);
        ImGui::Text("%d%%", int(std::lround(state_.drumsWidth * 100)));
        check("Left-handed kit", &state_.drumsLeftHanded);
        check("Split double kick", &state_.drumsSplitKick);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("With two pedals, each foot's kicks on its own half of the lanes.");
        ImGui::TextDisabled("Colours");
        {
            // The kit's pieces, as they stand left to right, the kick last.
            std::vector<const KitPiece*> order;
            for (const auto& kp : drums_.kit.pieces) order.push_back(&kp);
            std::stable_sort(order.begin(), order.end(), [](const KitPiece* a, const KitPiece* b) {
                return (a->piece == Piece::Kick) != (b->piece == Piece::Kick) ? b->piece == Piece::Kick : a->x < b->x;
            });
            std::vector<std::pair<std::string, std::pair<ImVec4, std::string>>> items;
            for (const KitPiece* kp : order) items.push_back({DrumColourKey(kp->piece), {PieceColour(kp->piece, state_.theme), kp->label}});
            colourGrid(items, 4, ColourSet::Drums);
        }
        highwayListEnd();
    }
    highwayEnd(at, size, track);
}

void App::highwayView(ImVec2 size) {
    SetChosenColours(state_.colours, state_.theme == Theme::Light);  // the colours picked in the View lists
    const Palette& p = PaletteOf(state_.theme);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, U32(p.paper));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("highway", size, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImGui::PopStyleVar();
    int track = highwayTrack();
    if (track >= 0 && IsDrums(score_.tracks[size_t(track)])) drumView(size, track);
    else if (track >= 0 && IsVocal(score_.tracks[size_t(track)])) singView(size, track);
    else if (track >= 0 && IsKeyboard(score_.tracks[size_t(track)])) pianoView(size, track);
    else stringsView(size, track);
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void App::stringsView(ImVec2 size, int track) {
    // A split eight-string's other half, joined on if wanted.
    bool named = false;
    int partner = PairTrack(score_, track, &named);
    int pair = partner >= 0 && (view_.highwayPair == 1 || (view_.highwayPair == 0 && named)) ? partner : -1;
    bool fresh = track != hwTrack_ || hwStamp_ != seqStamp_ || pair != hw_.pair;
    if (fresh) {
        hw_ = BuildHighway(score_, seq_, track, pair);
        hwTrack_ = track;
        hwStamp_ = seqStamp_;
    }
    double pos = smoothPosition();
    float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    HighwayDraw d;
    d.hw = &hw_;
    highwayBasics(d, pos);
    // Notes take the same real time to come down at any speed; zooming in
    // shows less of the song, spread further apart. Fast runs are spread
    // out too, eased so the highway doesn't lurch.
    // The scrolling staff is wider than the highway is deep: it shows more.
    const HighwayStyle style = state_.highwayStyle;
    double base = (style == HighwayStyle::Scroll ? 3.0 / state_.scrollSpeed : double(state_.highwayAhead)) * speed_;
    const double a = d.selA, b = d.selB;
    const bool looped = d.Looped();
    double loopA = looped ? a : 0, loopB = looped ? b : 0;
    double ahead = LookAhead(hw_, pos, base, loopA, loopB);
    if (fresh || hwAhead_ <= 0 || hwAhead_ > base || hwAhead_ < base * 0.6) hwAhead_ = ahead;
    hwAhead_ += (ahead - hwAhead_) * std::min(1.0f, dt * 1.5f);
    d.ahead = hwAhead_;
    highwayShown(pos, d.ahead);
    d.fret = highwaySmall_ ? highwaySmall_ : scoreBold_;
    d.fretLarge = highwayFont_;
    d.fretboard = style == HighwayStyle::Fretboard;
    d.depth = state_.highwayDepth;
    d.flip = state_.Flip();
    d.notes = state_.highwayNotes;
    d.scroll = style == HighwayStyle::Scroll;
    if (d.fretboard) {
        // The frets shown follow the hand: all the notes in view if they
        // fit, eased so the neck glides rather than jumps, and left
        // alone while a run stays inside them. A loop is taken whole, so
        // the neck keeps still for a lick being practised.
        float lo = 0, hi = 0;
        double to = pos + (looped ? std::max(d.ahead, b - a) : d.ahead);
        bool found = FretWindow(hw_, pos - 0.05, to, lo, hi, loopA, loopB);
        // In a rest, the neck gets ready for where the next note is.
        if (!found && !looped)
            if (const Gem* next = NextGem(hw_, pos)) found = FretWindow(hw_, next->sec, next->sec + d.ahead, lo, hi);
        bool unset = fresh || hwWantHi_ <= hwWantLo_;
        if (found) {
            if (unset) hwWantLo_ = hwWantHi_ = 0;
            FollowFrets(lo, hi, hwWantLo_, hwWantHi_);
        }
        if (hwWantHi_ > hwWantLo_) {
            float ease = std::min(1.0f, dt * 3.5f);
            if (unset || std::fabs(hwWantLo_ - hwLo_) > 14) ease = 1;
            hwLo_ += (hwWantLo_ - hwLo_) * ease;
            hwHi_ += (hwWantHi_ - hwHi_) * ease;
        }
        d.fretLo = hwLo_;
        d.fretHi = hwHi_;
    } else {
        hwWantLo_ = hwWantHi_ = 0;  // back on the fretboard, the neck starts where the notes are
    }
    ImVec2 at = ImGui::GetCursorScreenPos();
    DrawHighway(ImGui::GetWindowDrawList(), at, size, d);
    if (highwayButtons(at, size, {"Notes##hn", "Note names on the notes in place of frets (N)", "View    ##hv", "How far ahead, perspective, strings", "hwview", true})) {
        const float k = scale_;
        if (state_.highwayStyle == HighwayStyle::Scroll) {
            viewSlider(touch_ ? "Scroll speed (pinch)" : "Scroll speed (Ctrl+wheel)", "##ss", &state_.scrollSpeed, kScrollSpeedMin, kScrollSpeedMax);
            ImGui::Text("%.1f\xC3\x97", state_.scrollSpeed);
        } else {
            aheadSlider("##ha");
            viewSlider("Perspective", "##hd", &state_.highwayDepth, kDepthMin, kDepthMax);
            ImGui::TextUnformatted(state_.highwayDepth < 3 ? "gentle" : state_.highwayDepth < 6 ? "medium" : "steep");
        }
        ImGui::Dummy(ImVec2(230 * k + ImGui::CalcTextSize("medium").x, 0));
        const char* flipText = state_.highwayStyle == HighwayStyle::Lanes       ? "Lowest string on the right"
                               : state_.highwayStyle == HighwayStyle::Fretboard ? "Lowest string at the bottom (as tab)"
                                                                                : "Lowest string at the top";
        check(flipText, &state_.Flip());
        ImGui::TextDisabled("Colours");
        {
            // The strings, highest first as in tab, named by their tuning.
            std::vector<std::pair<std::string, std::pair<ImVec4, std::string>>> items;
            const int n = hw_.strings;
            for (int s = n; s >= 1; s--) {
                std::string name = size_t(s - 1) < hw_.tuning.size() ? NoteName(hw_.tuning[size_t(s - 1)], FlatTuning(hw_.tuning)) : std::to_string(s);
                items.push_back({StringKey(StringSlot(s, n)), {LaneColour(s, n, state_.theme), name}});
            }
            colourGrid(items, n > 6 ? 4 : 3, ColourSet::Strings);
        }
        if (partner >= 0) {
            const Track& pt = score_.tracks[size_t(partner)];
            std::string lbl = "Join with \"" + (pt.name.empty() ? "Track " + std::to_string(partner + 1) : pt.name) + "\" as one " +
                              std::to_string(score_.tracks[size_t(track)].Main().Strings() + 1) + "-string";
            bool on = pair >= 0;
            if (check(lbl.c_str(), &on)) view_.highwayPair = on ? 1 : 2;
        }
        highwayListEnd();
    }
    highwayEnd(at, size, track, state_.highwayStyle == HighwayStyle::Scroll);
}

}  // namespace fw
