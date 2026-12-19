// The score view: its header, the page or line of music, the caret, and
// the mouse on it (seeking, selecting bars).
#include "app.h"

#include <algorithm>
#include <cmath>

#include "app_internal.h"
#include "fx.h"

namespace fw {

void App::scoreHeader(ImDrawList* dl, ImVec2 o, float width) {
    if (view_.horizontal) return;
    const Palette& p = PaletteOf(state_.theme);
    const float k = state_.zoom * scale_;
    // Left-aligned with the music; the tuning is on the toolbar.
    float x = o.x + size::kLeft * k;
    float y = o.y + 22 * k;
    auto line = [&](ImFont* f, float size, const std::string& s, ImU32 col) {
        if (s.empty()) return;
        dl->AddText(f, size, ImVec2(x, y), col, s.c_str());
        y += f->CalcTextSizeA(size, 1e9f, 0, s.c_str()).y + 4 * k;
    };
    line(scoreBold_, 28 * k, score_.title.empty() ? u8(fs::u8path(path_).stem()) : score_.title, U32(p.ink));
    line(scoreFont_, 16 * k, score_.subtitle, U32(p.muted));
    std::string by = score_.artist;
    if (!score_.album.empty()) by += (by.empty() ? "" : "  \xC2\xB7  ") + score_.album;
    line(scoreFont_, 17 * k, by, U32(p.muted));
    std::string credits = creditsText();
    if (!credits.empty()) dl->AddText(scoreFont_, 13 * k, ImVec2(x, y + 4 * k), U32(p.muted), credits.c_str());
    (void)width;
}

std::string App::creditsText() const {
    std::string credits;
    if (!score_.music.empty()) credits = "Music by " + score_.music;
    if (!score_.words.empty() && score_.words != score_.music) credits += (credits.empty() ? "" : "   ") + std::string("Words by ") + score_.words;
    if (!score_.tab.empty()) credits += (credits.empty() ? "" : "   ") + std::string("Tab by ") + score_.tab;
    return credits;
}

void App::scoreView(ImVec2 size) {
    const Palette& p = PaletteOf(state_.theme);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, U32(p.paper));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("score", size, 0, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoMove);
    ImGui::PopStyleVar();
    const float k = state_.zoom * scale_;
    float viewW = ImGui::GetContentRegionAvail().x;
    float width = view_.horizontal ? 1e9f : std::max(300.0f * scale_, viewW);
    if (layoutDirty_ || std::fabs(width - layoutWidth_) > 0.5f || layoutZoom_ != state_.zoom) relayout(width);
    if (followSystem_ == -2) {
        ensureVisible(caret_.bar, true);
        seekTick(score_.masterBars[size_t(caret_.bar)].start);
        followSystem_ = -1;
    }
    if (wantScrollY_ >= 0) {
        ImGui::SetScrollY(wantScrollY_);
        wantScrollY_ = -1;
        glideY_ = -1;
    }
    // Following the playing line glides to the next line over a moment,
    // so the eye can follow it; a jump of more than a screen or two snaps.
    if (glideY_ >= 0) {
        float cur = ImGui::GetScrollY(), target = std::min(glideY_, ImGui::GetScrollMaxY());
        float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
        if (std::fabs(target - cur) < 1 || std::fabs(target - cur) > 2.5f * ImGui::GetWindowHeight()) {
            ImGui::SetScrollY(target);
            glideY_ = -1;
        } else {
            ImGui::SetScrollY(cur + (target - cur) * std::min(1.0f, dt * 14));
        }
    }
    if (wantScrollX_ >= 0) {
        ImGui::SetScrollX(wantScrollX_);
        wantScrollX_ = -1;
    }
    scoreScrollY_ = ImGui::GetScrollY();
    scoreScrollX_ = ImGui::GetScrollX();
    scoreViewH_ = ImGui::GetWindowHeight();
    scoreViewY_ = ImGui::GetWindowPos().y;
    scoreViewW_ = ImGui::GetWindowWidth();
    float header = headerHeight();
    ImVec2 origin = ImGui::GetCursorScreenPos();
    scoreOrigin_ = ImVec2(origin.x, origin.y + header);
    ImGui::Dummy(ImVec2(std::max(layout_.width, 10.0f), header + layout_.height + 60 * k));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    scoreHeader(dl, origin, viewW);

    // The cursor: where playing is, as a written tick.
    double pos = cursorSec(smoothPosition());
    vs_.cursorTick = (player_.Playing() || pos > 0.001) && !seq_.plays.empty() ? seq_.WrittenTick(score_, pos) : -1;
    vs_.playing = player_.Playing();
    vs_.showCaret = editMode_;
    vs_.caret = caret_;
    // A digit just typed waits a moment for a second one.
    vs_.caretWait = editMode_ && pendingDigit_ >= 0 ? float(std::clamp(1 - (now_ - pendingDigitAt_) / kDigitWait, 0.0, 1.0)) : 0;
    if (vs_.caretWait > 0) moving_ = true;
    // The caret glides to where it's moved to rather than jumping there
    // (within a line; onto another line it's simply there).
    vs_.caretDX = vs_.caretDY = 0;
    if (editMode_) {
        ImVec2 target = caretPoint();
        const int sys = layout_.SystemOf(caret_.bar);
        if (target.x < 0 || sys != caretSystem_ || caretShown_.x < 0) caretShown_ = target;
        caretSystem_ = sys;
        if (target.x >= 0) {
            const float step = std::min(1.0f, std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f) * 32);
            caretShown_.x += (target.x - caretShown_.x) * step;
            caretShown_.y += (target.y - caretShown_.y) * step;
            if (std::fabs(target.x - caretShown_.x) < 0.5f && std::fabs(target.y - caretShown_.y) < 0.5f) caretShown_ = target;
            else moving_ = true;
            vs_.caretDX = caretShown_.x - target.x;
            vs_.caretDY = caretShown_.y - target.y;
        }
    } else {
        caretShown_ = ImVec2(-1, -1);
    }

    ViewStyle st;
    st.bg = U32(p.paper);
    st.text = U32(p.ink);
    st.muted = U32(p.muted);
    st.line = U32(p.staff);
    st.accent = U32(p.accent);
    st.accentSoft = U32(p.accent, 0.18f);
    st.select = U32(p.select);
    st.warn = U32(p.warn);
    // Fret numbers bold and a size up, so they read at a glance.
    st.fret = scoreBold_;
    st.fretSize = 15.5f * k;
    st.label = scoreFont_;
    st.labelSize = 11 * k;
    st.bold = scoreBold_;
    st.boldSize = 13 * k;
    st.music = music_;
    st.scale = k;
    st.glow = state_.theme == Theme::Light ? 0.4f : 1.0f;
    ImVec2 clipMin = ImGui::GetWindowPos(), clipMax(clipMin.x + scoreViewW_, clipMin.y + scoreViewH_);
    vs_.visX0 = clipMin.x - scoreOrigin_.x - 40 * k;
    vs_.visX1 = clipMax.x - scoreOrigin_.x + 40 * k;
    for (size_t si = 0; si < layout_.systems.size(); si++) {
        const System& sys = layout_.systems[si];
        float top = scoreOrigin_.y + sys.y, bottom = top + sys.height;
        if (bottom < clipMin.y - 20 || top > clipMax.y + 20) continue;
        DrawSystem(dl, scoreOrigin_, score_, layout_, int(si), st, vs_);
    }
    // One long line, scrolled along: the rows' names stay at the left.
    if (view_.horizontal && !layout_.systems.empty() && scoreScrollX_ > 4 * k) {
        const System& sys = layout_.systems[0];
        float gx = clipMin.x, gw = 0;
        for (const auto& r : sys.rows) {
            const Track& t = score_.tracks[size_t(r.track)];
            std::string name = t.shortName.empty() ? t.name : t.shortName;
            if (name.size() > 14) name = name.substr(0, 14);
            gw = std::max(gw, ImGui::CalcTextSize(name.c_str()).x);
        }
        gw += 34 * k;
        float sysTop = scoreOrigin_.y + sys.y;
        // The names' ground floats over the score: it throws a soft
        // shadow to its right rather than ending in a hard line.
        dl->AddRectFilled(ImVec2(gx, sysTop), ImVec2(gx + gw, sysTop + sys.height), U32(p.paper));
        fx::HGradient(dl, ImVec2(gx + gw, sysTop), ImVec2(gx + gw + 14 * k, sysTop + sys.height), IM_COL32(0, 0, 0, int(255 * ShadowOf(state_.theme) * 0.6f)), IM_COL32(0, 0, 0, 0));
        dl->AddLine(ImVec2(gx + gw, sysTop), ImVec2(gx + gw, sysTop + sys.height), U32(p.staff, 0.6f), 1);
        for (size_t ri = 0; ri < sys.rows.size(); ri++) {
            const Row& r = sys.rows[ri];
            const Track& t = score_.tracks[size_t(r.track)];
            float y0 = sysTop + r.y + r.top, y1 = sysTop + r.y + r.Bottom(), ym = std::round((y0 + y1) / 2);
            // Each row is washed with its track's colour, as in the
            // mixer, with a dot of it by the name.
            const ImU32 tc = U32(trackColour(t));
            fx::HGradient(dl, ImVec2(gx, y0 - 5 * k), ImVec2(gx + gw, y1 + 5 * k), fx::Fade(tc, state_.theme == Theme::Light ? 0.12f : 0.16f), tc & ~IM_COL32_A_MASK);
            if (ri > 0 && sys.rows[ri - 1].track == r.track) {
                const char* kind = r.kind == RowKind::Tab ? "TAB" : "";
                if (*kind) dl->AddText(ImVec2(gx + 22 * k, ym - ImGui::GetFontSize() / 2), U32(p.muted), kind);
                continue;
            }
            std::string name = t.shortName.empty() ? t.name : t.shortName;
            if (name.empty()) name = "Track " + std::to_string(r.track + 1);
            if (name.size() > 14) name = name.substr(0, 14);
            dl->AddCircleFilled(ImVec2(gx + 12 * k, ym), 3.5f * k, tc, 14);
            dl->AddText(ImVec2(gx + 22 * k, ym - ImGui::GetFontSize() / 2), U32(p.ink), name.c_str());
        }
    }
    scoreMouse(scoreOrigin_, ImGui::IsWindowHovered());

    // Follow the cursor while playing.
    // While playing, the playing bar stays in view: scrolled away from, it's
    // brought back as soon as the wheel or scroll bar stops.
    const bool userScrolling = now_ - lastUserScroll_ < 0.8 || ImGui::IsMouseDragging(ImGuiMouseButton_Left);
    if (player_.Playing() && vs_.cursorTick >= 0 && !userScrolling) {
        int bar = barOfTick(int(vs_.cursorTick));
        int si = layout_.SystemOf(bar);
        if (view_.horizontal) {
            const BarBox* b = layout_.Box(bar);
            if (b) {
                const auto& mb = score_.masterBars[size_t(bar)];
                float x = b->XAt(int(vs_.cursorTick) - mb.start, mb.Duration());
                if (x < scoreScrollX_ + scoreViewW_ * 0.1f || x > scoreScrollX_ + scoreViewW_ * 0.7f)
                    ImGui::SetScrollX(std::max(0.0f, x - scoreViewW_ * 0.25f));
            }
        } else if (si >= 0) {
            const System& sys = layout_.systems[size_t(si)];
            float top = header + sys.y, bottom = top + sys.height;
            bool outOfView = top < scoreScrollY_ - 1 || std::min(bottom, top + scoreViewH_ * 0.8f) > scoreScrollY_ + scoreViewH_ + 1;
            const bool moved = si != followSystem_;
            followSystem_ = si;
            bool nextVisible = true;
            if (si + 1 < int(layout_.systems.size())) {
                const System& n = layout_.systems[size_t(si + 1)];
                nextVisible = header + n.y + n.height <= scoreScrollY_ + scoreViewH_;
            }
            if (outOfView || (moved && (bottom > scoreScrollY_ + scoreViewH_ || !nextVisible)))
                glideY_ = std::max(0.0f, top - std::min(scoreViewH_ * 0.12f, 40 * k));
            // A line wider than the window (a dense bar zoomed in) scrolls
            // along with the playing note.
            if (layout_.width > scoreViewW_) {
                const BarBox* bb = layout_.Box(bar);
                if (bb) {
                    const auto& mb = score_.masterBars[size_t(bar)];
                    float x = bb->XAt(int(vs_.cursorTick) - mb.start, mb.Duration());
                    if (x < scoreScrollX_ + 20 * k || x > scoreScrollX_ + scoreViewW_ - 60 * k)
                        ImGui::SetScrollX(std::clamp(x - scoreViewW_ * 0.3f, 0.0f, ImGui::GetScrollMaxX()));
                }
            } else if (scoreScrollX_ > 0) {
                ImGui::SetScrollX(0);
            }
        }
    }
    if (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0 && !ImGui::GetIO().KeyCtrl) {
        lastUserScroll_ = now_;
        glideY_ = -1;
        // One long line: the wheel scrolls along it.
        if (view_.horizontal && !ImGui::GetIO().KeyShift)
            ImGui::SetScrollX(std::clamp(ImGui::GetScrollX() - ImGui::GetIO().MouseWheel * 120 * k, 0.0f, ImGui::GetScrollMaxX()));
    }
    // Paging keys, when nothing else wants them.
    if (pageKey_ != 0) {
        lastUserScroll_ = now_;
        if (view_.horizontal) {
            float x = pageKey_ == 2 ? ImGui::GetScrollMaxX() : pageKey_ == -2 ? 0 : ImGui::GetScrollX() + pageKey_ * scoreViewW_ * 0.85f;
            ImGui::SetScrollX(std::clamp(x, 0.0f, ImGui::GetScrollMaxX()));
        } else {
            float y = pageKey_ == 2 ? ImGui::GetScrollMaxY() : pageKey_ == -2 ? 0 : ImGui::GetScrollY() + pageKey_ * scoreViewH_ * 0.85f;
            ImGui::SetScrollY(std::clamp(y, 0.0f, ImGui::GetScrollMaxY()));
        }
        pageKey_ = 0;
    }
    // Dragging a selection past the edge scrolls.
    if (dragging_ && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        ImVec2 m = ImGui::GetIO().MousePos, wp = ImGui::GetWindowPos();
        float edge = 30 * scale_, speed = 600 * scale_ * ImGui::GetIO().DeltaTime;
        if (m.y > wp.y + scoreViewH_ - edge) ImGui::SetScrollY(std::min(ImGui::GetScrollMaxY(), ImGui::GetScrollY() + speed));
        if (m.y < wp.y + edge) ImGui::SetScrollY(std::max(0.0f, ImGui::GetScrollY() - speed));
        if (m.x > wp.x + scoreViewW_ - edge) ImGui::SetScrollX(std::min(ImGui::GetScrollMaxX(), ImGui::GetScrollX() + speed));
        if (m.x < wp.x + edge) ImGui::SetScrollX(std::max(0.0f, ImGui::GetScrollX() - speed));
        lastUserScroll_ = now_;
    }
    // Ctrl+wheel zooms.
    if (ImGui::IsWindowHovered() && ImGui::GetIO().KeyCtrl && ImGui::GetIO().MouseWheel != 0) {
        state_.zoom = std::clamp(state_.zoom * (ImGui::GetIO().MouseWheel > 0 ? 1.1f : 1 / 1.1f), kZoomMin, kZoomMax);
        layoutDirty_ = true;
    }
    chromeShadow(dl, clipMin, ImVec2(scoreViewW_, scoreViewH_));
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

// caretPoint is where the edit caret is on the layout: its beat's x and its
// string's y (the system's top where the staff has no tab); −1s if it
// isn't on the page.
ImVec2 App::caretPoint() const {
    const BarBox* b = layout_.Box(caret_.bar);
    const int si = layout_.SystemOf(caret_.bar);
    if (!b || si < 0 || caret_.track < 0 || caret_.track >= int(score_.tracks.size())) return ImVec2(-1, -1);
    const Track& t = score_.tracks[size_t(caret_.track)];
    if (caret_.staff < 0 || caret_.staff >= int(t.staves.size())) return ImVec2(-1, -1);
    const Staff& st = t.staves[size_t(caret_.staff)];
    if (size_t(caret_.bar) >= st.bars.size()) return ImVec2(-1, -1);
    const Bar& bar = st.bars[size_t(caret_.bar)];
    if (caret_.voice < 0 || caret_.voice >= int(bar.voices.size())) return ImVec2(-1, -1);
    const auto& beats = bar.voices[size_t(caret_.voice)].beats;
    if (caret_.beat < 0 || caret_.beat >= int(beats.size())) return ImVec2(-1, -1);
    const int on = b->OnsetAt(beats[size_t(caret_.beat)].start);
    const System& sys = layout_.systems[size_t(si)];
    float y = sys.y;
    for (const Row& r : sys.rows)
        if (r.track == caret_.track && r.staff == caret_.staff && r.kind == RowKind::Tab) y = sys.y + r.y + r.top + r.gap * float(st.Strings() - caret_.string);
    return ImVec2(on >= 0 ? b->onsetX[size_t(on)] : b->notesX, y);
}

void App::scoreMouse(ImVec2 origin, bool hovered) {
    ImGuiIO& io = ImGui::GetIO();
    ImVec2 rel(io.MousePos.x - origin.x, io.MousePos.y - origin.y);
    auto onsetEnd = [&](const Hit& h) {
        const BarBox* b = layout_.Box(h.bar);
        const auto& mb = score_.masterBars[size_t(h.bar)];
        if (!b || h.onset < 0 || h.onset + 1 >= int(b->onsets.size())) return mb.start + mb.Duration();
        return mb.start + b->onsets[size_t(h.onset + 1)];
    };
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        // Double-click selects the bar (Shift: from the selection to it).
        Hit h = HitTest(score_, layout_, rel);
        if (h.ok) {
            const auto& mb = score_.masterBars[size_t(h.bar)];
            int a = mb.start, b = mb.start + mb.Duration();
            if (io.KeyShift && vs_.hasSelection) a = std::min(a, vs_.selFrom), b = std::max(b, vs_.selTo);
            dragging_ = false;
            setSelection(a, b);
            if (!player_.Playing()) seekTick(a);
            return;
        }
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        Hit h = HitTest(score_, layout_, rel);
        if (h.ok) {
            if (io.KeyShift && vs_.hasSelection) {
                int a = std::min(vs_.selFrom, h.tick);
                int b = std::max(vs_.selTo, onsetEnd(h));
                setSelection(a, b);
                return;
            }
            if (touch_) {
                // A finger: a tap plays from there and a drag scrolls (see
                // touchPan), so the selection waits for a long press.
                touchDown_ = true;
                touchSelect_ = false;
                touchAnchor_ = h.tick;
                touchEnd_ = onsetEnd(h);
                dragStart_ = io.MousePos;
                pressAt_ = now_;
            } else {
                touchSelect_ = false;
                dragging_ = true;
                dragAnchor_ = h.tick;
                dragStart_ = io.MousePos;
            }
            // The caret goes to the beat clicked, on its string.
            const Track& t = score_.tracks[size_t(h.track)];
            const Staff& st = t.staves[size_t(h.staff)];
            caret_.track = h.track;
            caret_.staff = h.staff;
            caret_.bar = h.bar;
            const Bar& bar = st.bars[size_t(h.bar)];
            int rel2 = h.tick - score_.masterBars[size_t(h.bar)].start;
            // The voice with a beat starting there, preferring the current one.
            int voice = std::clamp(caret_.voice, 0, int(bar.voices.size()) - 1);
            auto startsAt = [&](int v) {
                for (const auto& b : bar.voices[size_t(v)].beats)
                    if (b.grace == Grace::None && b.start == rel2 && !b.empty) return true;
                return false;
            };
            if (!startsAt(voice))
                for (int v = 0; v < int(bar.voices.size()); v++)
                    if (startsAt(v)) {
                        voice = v;
                        break;
                    }
            caret_.voice = voice;
            caret_.beat = std::max(0, BeatAt(bar.voices[size_t(voice)], rel2));
            if (h.string > 0) caret_.string = h.string;
            ClampCaret(score_, caret_);
            pendingDigit_ = -1;
        }
    }
    if (touchDown_ && pinching_) touchDown_ = false;
    if (touchDown_) {
        const float moved = std::fabs(io.MousePos.x - dragStart_.x) + std::fabs(io.MousePos.y - dragStart_.y);
        if (!io.MouseDown[0]) {
            touchDown_ = false;
            if (!panning_ && moved <= 10 * scale_) {
                if (vs_.hasSelection && (touchAnchor_ < vs_.selFrom || touchAnchor_ >= vs_.selTo)) clearSelection();
                seekTick(touchAnchor_);
            }
        } else if (panning_ || moved > 10 * scale_) {
            touchDown_ = false;
        } else if (now_ - pressAt_ > 0.45) {
            // Held still: select from here, and dragging stretches it.
            touchDown_ = false;
            touchSelect_ = true;
            dragging_ = true;
            dragAnchor_ = touchAnchor_;
            vs_.hasSelection = true;
            vs_.selFrom = touchAnchor_;
            vs_.selTo = touchEnd_;
        }
    }
    if (dragging_) {
        Hit h = HitTest(score_, layout_, rel);
        float moved = touchSelect_ ? 1e9f : std::fabs(io.MousePos.x - dragStart_.x) + std::fabs(io.MousePos.y - dragStart_.y);
        if (h.ok && moved > 6 * scale_) {
            int a = std::min(dragAnchor_, h.tick);
            int b = std::max(dragAnchor_, h.tick);
            // The end takes in the beat it's on.
            Hit end = h.tick >= dragAnchor_ ? h : HitTest(score_, layout_, ImVec2(dragStart_.x - origin.x, dragStart_.y - origin.y));
            b = std::max(b, onsetEnd(end));
            vs_.hasSelection = true;
            vs_.selFrom = a;
            vs_.selTo = b;
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dragging_ = false;
            if (moved <= 6 * scale_) {
                // A click: play from there, and drop the selection unless it's inside it.
                if (vs_.hasSelection && (dragAnchor_ < vs_.selFrom || dragAnchor_ >= vs_.selTo)) clearSelection();
                seekTick(dragAnchor_);
            } else {
                setSelection(vs_.selFrom, vs_.selTo);
                if (!player_.Playing()) seekTick(vs_.selFrom);
            }
        }
    }
}

}  // namespace fw
