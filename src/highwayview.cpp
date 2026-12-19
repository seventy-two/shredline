#include "highwayview.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "colours.h"
#include "fx.h"

namespace fw {

namespace {

// stringName is a string's name (1 the lowest), spelt as the toolbar
// spells the tuning.
std::string stringName(const Highway& hw, int string) { return NoteName(hw.tuning[size_t(string - 1)], FlatTuning(hw.tuning)); }

// The frets with dots on a guitar's neck.
bool inlay(int fret) {
    int f = fret % 12;
    return f == 0 || f == 3 || f == 5 || f == 7 || f == 9;
}

// One gem to draw, at t seconds from the hit line; o is what was added to
// its time to bring it round again in a loop.
struct Item {
    double t, end, o;
    const Gem* g;
};

// Writing beside a gem, kept until the gems are drawn so it lies over
// them, the nearest first so that far ones give way where they'd collide.
struct Label {
    double t;
    ImVec2 at, size;
    float font;
    ImU32 col;
    const std::string* text;
};

// A palm-muted note's strike is this much as bright as an open one's: a
// thud, not a ring.
const float kMuteLight = 0.45f;

// How brightly a strike still shows, `age` seconds after it: all of it
// at first, gone in about a third of a second.
float flashOf(double age) { return age < 0 || age > 0.4 ? 0.0f : std::exp(float(-age) / 0.1f); }

// How lit each string is from the last note struck on it (index by
// string, 1 the lowest): notes that aren't picked light it less.
std::vector<float> flashes(const std::vector<Item>& items, int strings) {
    std::vector<float> f(size_t(strings + 1), 0);
    for (const Item& it : items) {
        if (it.t > 0 || it.g->grace) continue;
        float v = flashOf(-it.t) * (it.g->legato ? 0.6f : 1.0f) * (it.g->ghost ? 0.5f : 1.0f) * (it.g->palmMute ? kMuteLight : 1.0f);
        f[size_t(it.g->string)] = std::max(f[size_t(it.g->string)], v);
    }
    return f;
}

// How near the next note on each string is (index by string): 1 as it
// lands, 0 when it's `reach` seconds off or more. A string's target at
// the hit line wakes as its note comes in.
std::vector<float> nearnesses(const std::vector<Item>& items, int strings, double reach) {
    std::vector<float> f(size_t(strings + 1), 0);
    for (const Item& it : items) {
        if (it.t <= 0 || it.t >= reach || it.g->grace) continue;
        float v = 1 - float(it.t / reach);
        f[size_t(it.g->string)] = std::max(f[size_t(it.g->string)], v * v);
    }
    return f;
}

// A palm-muted stretch of a string in view, from a time to a time ahead
// of the hit line: from a muted note on to the next, or at the end of the
// stretch over most of that note's own length, where it's `closed`.
struct Mute {
    double a, b;
    const Gem* g;
    bool closed;
};

std::vector<Mute> mutesOf(const std::vector<Item>& items, double now, double from, double to, double loopEnd = 1e18) {
    std::vector<Mute> out;
    for (const Item& it : items) {
        const Gem& g = *it.g;
        if (!g.palmMute || g.grace) continue;
        double len = g.muteEnd - g.sec;
        double end = std::min(it.t + (g.muteJoins ? len : len * 0.8), loopEnd + it.o - now);
        double a = std::max(from, it.t), b = std::min(to, end);
        // The last of a struck note's own stretch is only a scrap at the
        // hit line, where the note has its jaws anyway.
        if (!g.muteJoins && it.t <= from && b - a < 0.03 * (to - from)) continue;
        if (b > a) out.push_back({a, b, &g, !g.muteJoins && end <= to});
    }
    return out;
}

// A section's name on a soft wash of the accent, which fades out to the
// right: it marks the section without boxing it in.
void sectionLabel(ImDrawList* dl, ImFont* f, float fs, ImVec2 at, const std::string& name, ImVec4 accent, float alpha) {
    ImVec2 ts = f->CalcTextSizeA(fs, 1e9f, 0, name.c_str());
    fx::HGradient(dl, ImVec2(at.x - fs * 0.45f, at.y - fs * 0.1f), ImVec2(at.x + ts.x + fs * 1.6f, at.y + ts.y + fs * 0.1f), U32(accent, 0.2f * alpha), U32(accent, 0));
    dl->AddText(f, fs, at, U32(accent, alpha), name.c_str());
}

// The light behind the highway, where it runs off into the distance.
// Not on OLED: its ground stays true black.
void backdrop(ImDrawList* dl, ImVec2 centre, float rx, float ry, Theme theme) {
    if (theme == Theme::Oled) return;
    fx::Glow(dl, centre, rx, ry, U32(PaletteOf(theme).accent, theme == Theme::Light ? 0.07f : 0.13f));
}

// A note's outline: top left, top right, bottom right, bottom left. Not
// always a rectangle: on the fretboard it leans with the neck.
struct Quad {
    ImVec2 p[4];
};

Quad rectQ(ImVec2 a, ImVec2 b) { return Quad{{a, ImVec2(b.x, a.y), b, ImVec2(a.x, b.y)}}; }

// A point in a quad: u across it from its left, v down it from its top,
// each 0 to 1 (or a little beyond, for something beside it).
ImVec2 inQ(const Quad& q, float u, float v) {
    ImVec2 t(q.p[0].x + (q.p[1].x - q.p[0].x) * u, q.p[0].y + (q.p[1].y - q.p[0].y) * u);
    ImVec2 b(q.p[3].x + (q.p[2].x - q.p[3].x) * u, q.p[3].y + (q.p[2].y - q.p[3].y) * u);
    return ImVec2(t.x + (b.x - t.x) * v, t.y + (b.y - t.y) * v);
}

// A part of a quad, from (u0, v0) to (u1, v1).
Quad partQ(const Quad& q, float u0, float v0, float u1, float v1) { return Quad{{inQ(q, u0, v0), inQ(q, u1, v0), inQ(q, u1, v1), inQ(q, u0, v1)}}; }

// textOnQ writes text centred in the upright box from a to b, then bends
// it onto q (the box's place in perspective), so it lies on the face as
// the face lies on the highway: tilted with the strings, nearer side
// bigger.
void textOnQ(ImDrawList* dl, ImFont* f, float fs, ImVec2 a, ImVec2 b, const Quad& q, ImU32 col, const char* s) {
    ImVec2 ts = f->CalcTextSizeA(fs, 1e9f, 0, s);
    const int from = dl->VtxBuffer.Size;
    dl->AddText(f, fs, ImVec2((a.x + b.x) / 2 - ts.x / 2, (a.y + b.y) / 2 - ts.y / 2), col, s);
    const float w = std::max(1e-3f, b.x - a.x), h = std::max(1e-3f, b.y - a.y);
    for (int i = from; i < dl->VtxBuffer.Size; i++) {
        ImVec2& v = dl->VtxBuffer[i].pos;
        v = inQ(q, (v.x - a.x) / w, (v.y - a.y) / h);
    }
}

void fillQ(ImDrawList* dl, const Quad& q, ImU32 col) { dl->AddQuadFilled(q.p[0], q.p[1], q.p[2], q.p[3], col); }
void lineQ(ImDrawList* dl, const Quad& q, ImU32 col, float th) { dl->AddPolyline(q.p, 4, col, ImDrawFlags_Closed, th); }

// How a note's body is drawn. Light says how it sounds: a picked note has
// a bright top edge, one that isn't picked has none, and a palm-muted one
// is matt, with no shine at all.
struct GemLook {
    ImVec4 fill;    // its string's colour, or grey for a dead note
    ImVec4 hollow;  // an open string's middle
    float alpha = 1;
    float h = 0;     // its height in pixels: small ones get less detail
    float line = 1;  // an open string's outline, in pixels
    bool open = false, plain = false, picked = true, mute = false;
    float pop = 0;  // how fresh its strike is, 1 fading to 0: it's lit white for a moment
};

void gemBody(ImDrawList* dl, const Quad& q, const GemLook& l, float k) {
    if (l.open) {
        // Open strings: hollow, the string's colour round a dark middle.
        fillQ(dl, q, U32(Mixed(l.hollow, l.fill, 0.5f * l.pop), 0.9f * l.alpha));
        lineQ(dl, q, U32(Mixed(l.fill, kWhite, 0.5f * l.pop), l.alpha), l.line);
        return;
    }
    const float a = (l.plain ? 0.8f : 1.0f) * l.alpha;
    const ImVec4 fill = Mixed(l.fill, kWhite, 0.55f * l.pop);
    if (l.h < 5 * k) {
        fillQ(dl, q, U32(fill, a));
        return;
    }
    // A deeper, richer shade of its colour for its foot: darker and a
    // touch more saturated, so it doesn't go grey.
    const float lum = 0.3f * fill.x + 0.59f * fill.y + 0.11f * fill.z;
    ImVec4 deep = Mixed(fill, ImVec4(fill.x * 1.25f - lum * 0.25f, fill.y * 1.25f - lum * 0.25f, fill.z * 1.25f - lum * 0.25f, 1), 0.6f);
    deep = Mixed(deep, kBlack, 0.3f);
    if (l.mute) {
        // Matt: lit evenly, no shine.
        fx::QuadGradient(dl, q.p[0], q.p[1], q.p[2], q.p[3], U32(fill, a), U32(Mixed(fill, deep, 0.5f), a));
        if (l.h > 12 * k && !l.plain) fillQ(dl, partQ(q, 0, 0.9f, 1, 1), U32(deep, l.alpha));
        return;
    }
    // Lit from above: pale at the top, its full colour through the middle,
    // deep at its foot.
    const Quad top = partQ(q, 0, 0, 1, 0.45f), bot = partQ(q, 0, 0.45f, 1, 1);
    fx::QuadGradient(dl, top.p[0], top.p[1], top.p[2], top.p[3], U32(Mixed(fill, kWhite, 0.32f), a), U32(fill, a));
    fx::QuadGradient(dl, bot.p[0], bot.p[1], bot.p[2], bot.p[3], U32(fill, a), U32(deep, a));
    if (l.plain || l.h < 3 * k) return;
    if (l.h > 10 * k) {
        // Light off its sides: each edge a shade brighter than its middle.
        for (int side = 0; side < 2; side++) {
            const Quad e = side == 0 ? partQ(q, 0, 0, 0.12f, 1) : partQ(q, 0.88f, 0, 1, 1);
            const int from = dl->VtxBuffer.Size;
            fillQ(dl, e, U32(kWhite, 0.16f * l.alpha));
            const ImVec2 lit = side == 0 ? e.p[0] : e.p[1], dim = side == 0 ? e.p[1] : e.p[0];
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, from, dl->VtxBuffer.Size, lit, ImVec2(dim.x, lit.y), U32(kWhite, 0.16f * l.alpha), U32(kWhite, 0));
        }
        // Gloss over its upper part, fading down, and a sheen cut across it
        // on a slant.
        const Quad gl = partQ(q, 0.05f, 0.08f, 0.95f, 0.48f);
        fx::QuadGradient(dl, gl.p[0], gl.p[1], gl.p[2], gl.p[3], U32(kWhite, (l.picked ? 0.24f : 0.12f) * l.alpha), U32(kWhite, 0.02f * l.alpha));
        if (l.picked) {
            const ImVec2 s0 = inQ(q, 0.14f, 0.0f), s1 = inQ(q, 0.3f, 0.0f), s2 = inQ(q, 0.18f, 1.0f), s3 = inQ(q, 0.02f, 1.0f);
            dl->AddQuadFilled(s0, s1, s2, s3, U32(kWhite, 0.07f * l.alpha));
        }
    }
    // A bright lip on top of picked notes, and a dark line at the foot.
    if (l.picked) fillQ(dl, partQ(q, 0, 0, 1, 0.08f), U32(Mixed(fill, kWhite, 0.6f), l.alpha));
    if (l.h > 12 * k) fillQ(dl, partQ(q, 0, 0.92f, 1, 1), U32(Mixed(deep, kBlack, 0.25f), l.alpha));
}

// tapRim marks a tapped note (the picking hand's): a fine ring just inside
// its edge, a pale tint of its own colour (a deeper one on white), so it
// reads as a note set apart without a frame round it.
void tapRim(ImDrawList* dl, const Quad& q, ImVec4 fill, bool light, float alpha, float k, float sc) {
    const float in = 0.11f;  // inset, as a part of its height
    float h = std::fabs(q.p[3].y - q.p[0].y), w = std::fabs(q.p[1].x - q.p[0].x);
    float u = std::min(0.3f, in * h / std::max(1.0f, w));
    Quad r = partQ(q, u, in, 1 - u, 1 - in);
    ImVec4 c = Mixed(fill, light ? ImVec4(0, 0, 0, 1) : ImVec4(1, 1, 1, 1), light ? 0.35f : 0.65f);
    lineQ(dl, r, U32(c, 0.9f * alpha), std::max(1.0f, 1.6f * k * sc));
}

}  // namespace

ImVec4 LaneColour(int string, int strings, Theme theme) {
    if (int c = Chosen().strings[StringSlot(string, strings)]; c >= 0) return ColourOf(c);
    static const unsigned six[6] = {0xF05A5E, 0xF2C94C, 0x4C9BF2, 0xF2994A, 0x5CCB7A, 0xB58CF8};
    static const unsigned low[2] = {0x45C8C8, 0xF27EC0};
    int i = string - 1 - std::max(0, strings - 6);
    unsigned c = i >= 0 ? six[std::min(i, 5)] : low[std::min(-i - 1, 1)];
    ImVec4 v = ColourOf(c);
    if (theme == Theme::Light) v = Mixed(v, ImVec4(0, 0, 0, 1), 0.22f);
    return v;
}

namespace {

// The scrolling style: a tab staff, highest string at the top, the song
// coming in from the right to a still play line on the left.
// label is what's written on a note: its fret, or its note's name.
const std::string& label(const Gem& g, const HighwayDraw& d) { return d.notes ? g.note : g.text; }

void drawScroll(ImDrawList* dl, ImVec2 pos, ImVec2 size, const HighwayDraw& d) {
    const Palette& pal = PaletteOf(d.theme);
    const float k = d.k;
    const Highway& hw = *d.hw;
    const int n = hw.strings;
    const bool light = d.theme == Theme::Light;
    ImFont* lf = d.label ? d.label : ImGui::GetFont();
    ImFont* ff = d.fret ? d.fret : ImGui::GetFont();
    const ImVec4 dark = ColourOf(0x111114);

    // The staff: rows as tall as fit, the play line a fifth of the way in.
    // Above it, room for the view's buttons, then the chords and sections
    // over the staff; on a tall screen (a phone upright) the rows may be
    // taller, to fill more of it.
    const float topRoom = 108 * k, bottomRoom = 40 * k;
    const float row = std::clamp((size.y - topRoom - bottomRoom) / float(n), 24 * k, (size.y > size.x * 1.2f ? 84 : 62) * k);
    const float staffH = row * float(n - 1);
    const float y0 = pos.y + topRoom + std::max(0.0f, (size.y - topRoom - bottomRoom - staffH) / 2);
    // The highest string at the top, as tab has it, or the lowest if flipped.
    auto yOf = [&](int s) { return y0 + row * float(d.flip ? s - 1 : n - s); };
    const float left = pos.x + 56 * k, right = pos.x + size.x - 16 * k;
    const float hitX = pos.x + std::clamp(size.x * 0.18f, 120 * k, 300 * k);
    const double past = -(hitX - left) / std::max(1.0f, right - hitX) * d.ahead;
    const float pps = (right - hitX) / float(d.ahead);  // pixels a second
    auto xOf = [&](double t) { return hitX + float(t) * pps; };
    const float top = y0 - row * 0.6f, bottom = y0 + staffH + row * 0.6f;  // either way up

    // Times to draw, as the other styles: a loop comes round again.
    const Rounds rounds = RoundsOf(d);
    const std::vector<double>& offsets = rounds.offsets;
    const bool loop = rounds.loop;
    auto inLoop = [&](double sec) { return rounds.Has(sec); };

    // The staff's ground, lit a little from above, and the selection on it.
    if (!light) backdrop(dl, ImVec2(hitX, (top + bottom) / 2), size.x * 0.3f, (bottom - top) * 0.9f, d.theme);
    ImVec4 surf = light ? Mixed(pal.card, ImVec4(0, 0, 0, 1), 0.04f) : Mixed(pal.paper, ImVec4(1, 1, 1, 1), d.theme == Theme::Oled ? 0.06f : 0.045f);
    // It runs out softly where the notes have gone by, on the left, rather
    // than stopping at an edge.
    {
        const ImU32 gt = U32(Mixed(surf, kWhite, light ? 0.5f : 0.025f)), gb = U32(Mixed(surf, kBlack, light ? 0.02f : 0.12f));
        const ImU32 rule = U32(pal.staff, 0.5f), clear = ~ImU32(IM_COL32_A_MASK);
        const float in = std::min(left + 70 * k, hitX - 30 * k), y0r = std::round(top), y1r = std::round(bottom);
        dl->AddRectFilledMultiColor(ImVec2(left, top), ImVec2(in, bottom), gt & clear, gt, gb, gb & clear);
        fx::VGradient(dl, ImVec2(in, top), ImVec2(right, bottom), gt, gb);
        for (float y : {y0r, y1r}) {
            fx::HGradient(dl, ImVec2(left, y), ImVec2(in, y + 1), rule & clear, rule);
            dl->AddRectFilled(ImVec2(in, y), ImVec2(right, y + 1), rule);
        }
    }
    if (d.selection)
        for (double o : offsets) {
            double a = std::max(past, d.selA + o - d.now), b = std::min(d.ahead, d.selB + o - d.now);
            if (b > a) dl->AddRectFilled(ImVec2(xOf(a), top), ImVec2(xOf(b), bottom), U32(pal.select, 0.6f));
            // Where a loop comes round: each later round's start, and
            // this one's while it's still ahead (in a rest between rounds).
            if (loop && (o > 0 || d.selA > d.now)) {
                double t = d.selA + o - d.now;
                if (t > past && t < d.ahead) dl->AddLine(ImVec2(xOf(t), top - 6 * k), ImVec2(xOf(t), bottom + 6 * k), U32(pal.accent, 0.8f), 2.5f * k);
            }
        }
    // Past the play line it dims.
    dl->AddRectFilled(ImVec2(left, top), ImVec2(hitX, bottom), U32(pal.paper, 0.45f));

    // Strings, thicker low, with their names at the left.
    for (int s = 1; s <= n; s++) {
        ImVec4 c = LaneColour(s, n, d.theme);
        dl->AddLine(ImVec2(left, yOf(s)), ImVec2(right, yOf(s)), U32(c, 0.45f), (1.0f + 0.3f * float(n - s)) * k);
        const std::string nm = stringName(hw, s);
        const char* name = nm.c_str();
        ImVec2 ts = lf->CalcTextSizeA(15 * k, 1e9f, 0, name);
        dl->AddText(lf, 15 * k, ImVec2(left - ts.x - 12 * k, yOf(s) - ts.y / 2), U32(c, 0.9f), name);
    }

    // Bar and beat lines, bar numbers and sections over them, chord names
    // and hand positions above the staff.
    float labelY = top - 22 * k, chordY = top - 44 * k;
    float lastRight = -1e9f;
    // A rest between a loop's rounds is counted in beat lines too.
    for (double t : RestBeats(d)) dl->AddLine(ImVec2(xOf(t), top), ImVec2(xOf(t), bottom), U32(pal.staff, 0.3f), 1 * k);
    for (double o : offsets) {
        double lo = d.now - o + past, hi = d.now - o + d.ahead;
        auto it = std::lower_bound(hw.lines.begin(), hw.lines.end(), lo, [](const HighwayLine& l, double v) { return l.sec < v; });
        for (; it != hw.lines.end() && it->sec <= hi; ++it) {
            if (!inLoop(it->sec)) continue;
            float x = xOf(it->sec + o - d.now);
            if (it->barStart) {
                dl->AddLine(ImVec2(x, top), ImVec2(x, bottom), U32(pal.staff, 0.95f), 2 * k);
                char buf[16];
                std::snprintf(buf, sizeof buf, "%d", it->bar + 1);
                dl->AddText(lf, 13 * k, ImVec2(x + 4 * k, top - 17 * k), U32(pal.muted), buf);
                if (!it->section.empty()) {
                    ImVec2 ts = lf->CalcTextSizeA(16 * k, 1e9f, 0, it->section.c_str());
                    float sx = std::max(x + 30 * k, lastRight + 8 * k);
                    sectionLabel(dl, lf, 16 * k, ImVec2(sx, chordY - 4 * k), it->section, pal.accent, 1);
                    lastRight = sx + ts.x;
                }
            } else {
                dl->AddLine(ImVec2(x, top), ImVec2(x, bottom), U32(pal.staff, 0.3f), 1 * k);
            }
        }
        auto ct = std::lower_bound(hw.chords.begin(), hw.chords.end(), lo, [](const HighwayChord& c, double v) { return c.sec < v; });
        for (; ct != hw.chords.end() && ct->sec <= hi; ++ct)
            if (inLoop(ct->sec)) dl->AddText(lf, 16 * k, ImVec2(xOf(ct->sec + o - d.now) - 4 * k, labelY - 4 * k), U32(pal.text, 0.9f), ct->name.c_str());
        for (size_t i = 0; i < hw.positions.size(); i++) {
            const HandPosition& hp = hw.positions[i];
            if (hp.sec < lo || hp.sec > hi || !inLoop(hp.sec) || (i > 0 && hw.positions[i - 1].fret == hp.fret)) continue;
            char buf[16];
            std::snprintf(buf, sizeof buf, "%dfr", hp.fret);
            float x = xOf(hp.sec + o - d.now);
            ImVec2 ts = lf->CalcTextSizeA(13 * k, 1e9f, 0, buf);
            dl->AddText(lf, 13 * k, ImVec2(x - ts.x / 2, bottom + 6 * k), U32(pal.accent, 0.85f), buf);
        }
    }

    // The notes in view.
    std::vector<Item> items;
    for (double o : offsets) {
        double lo = d.now - o + past - hw.longest, hi = d.now - o + d.ahead + 0.2;
        auto it = std::lower_bound(hw.gems.begin(), hw.gems.end(), lo, [](const Gem& g, double v) { return g.sec < v; });
        for (; it != hw.gems.end() && it->sec <= hi; ++it) {
            if (!inLoop(it->sec)) continue;
            double t = it->sec + o - d.now, e = std::min(it->endSec, loop ? d.selB : it->endSec) + o - d.now;
            if (e < past && t < past) continue;
            items.push_back({t, e, o, &*it});
        }
    }
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.t < b.t; });

    // What's sounding on each string now.
    std::vector<int> sounding(size_t(n + 1), -1);
    for (size_t i = 0; i < items.size(); i++)
        if (items[i].t <= 0.0 && (items[i].end > 0.0 || items[i].t > -0.08)) sounding[size_t(items[i].g->string)] = int(i);

    const float gh = row * 0.74f, baseW = std::max(gh * 1.25f, 30 * k);
    // Each note's width: no wider than the gap to the next on its string.
    std::vector<float> width(items.size(), baseW);
    std::vector<double> nextT(items.size(), 1e9);  // when the next note on the same string comes
    {
        std::vector<int> lastOn(size_t(n + 1), -1);
        for (size_t i = 0; i < items.size(); i++) {
            int s = items[i].g->string;
            if (items[i].g->grace) {
                width[i] = baseW * 0.55f;
                continue;
            }
            if (lastOn[size_t(s)] >= 0) {
                size_t j = size_t(lastOn[size_t(s)]);
                // Notes are centred on their time, so two neighbours share
                // the gap between them: each is kept to it less a space, so
                // they never touch. A muted pair gets more space, as their
                // rails would otherwise close it and a muted run read as
                // one block.
                float gap = float(items[i].t - items[j].t) * pps;
                bool muted = items[j].g->palmMute || items[i].g->palmMute;
                float sep = muted ? std::max(5 * k, gap * 0.22f) : 3 * k;
                float cap = std::max(std::min(6 * k, gap * 0.6f), gap - sep);
                width[j] = std::min(width[j], cap);
                width[i] = std::min(width[i], cap);
                nextT[j] = items[i].t;
            }
            lastOn[size_t(s)] = int(i);
        }
    }

    // Palm mutes: the muted stretch of a string is a channel, a shade
    // darker than the staff, between two rails in the string's colour
    // that run from the first muted note to where the mute lets go.
    // A muted note is a little less tall, so there's ground to see
    // between it and its jaws.
    const float railAt = gh / 2 + std::max(1 * k, row * 0.04f), railW = std::max(1 * k, row * 0.03f), muteH = 0.8f;
    for (const Mute& m : mutesOf(items, d.now, 0, d.ahead, loop ? d.selB : 1e18)) {
        ImVec4 c = LaneColour(m.g->string, n, d.theme);
        float y = yOf(m.g->string), xa = xOf(m.a), xb = xOf(m.b);
        dl->AddRectFilled(ImVec2(xa, y - railAt), ImVec2(xb, y + railAt), IM_COL32(0, 0, 0, int(255 * (light ? 0.07f : 0.26f))));
        for (float side : {-1.0f, 1.0f}) dl->AddRectFilled(ImVec2(xa, y + side * railAt - railW / 2), ImVec2(xb, y + side * railAt + railW / 2), U32(c, 0.8f));
        if (m.closed) dl->AddRectFilled(ImVec2(xb - railW, y - railAt - railW), ImVec2(xb, y + railAt + railW), U32(c, 0.8f));
    }

    // Sustains, along their string.
    for (size_t i = 0; i < items.size(); i++) {
        const Item& it = items[i];
        const Gem& g = *it.g;
        // A palm-muted note doesn't ring: its channel shows how long it's held.
        if (it.end - it.t < 0.2 || g.dead || g.grace || g.palmMute) continue;
        double a = std::max(0.0, it.t), b = std::min(d.ahead, it.end);
        if (b <= a) continue;
        ImVec4 c = LaneColour(g.string, n, d.theme);
        float y = yOf(g.string), th = gh * 0.32f;
        // While it's held it's lit: brighter, with a soft light round it.
        const bool held = it.t <= 0 && !g.ghost;
        if (held && !light) fx::GlowH(dl, y, xOf(a), xOf(b), th * 1.6f, U32(c, 0.22f));
        if (!g.vibrato) {
            dl->AddRectFilled(ImVec2(xOf(a), y - th / 2), ImVec2(xOf(b), y + th / 2), U32(c, g.ghost ? 0.25f : held ? 0.75f : 0.45f));
            // A brighter core, and a line across where the note stops.
            const ImU32 core = U32(Mixed(c, light ? kBlack : kWhite, light ? 0.25f : 0.55f), g.ghost ? 0.2f : held ? 0.9f : 0.45f);
            dl->AddRectFilled(ImVec2(xOf(a), y - th * 0.15f), ImVec2(xOf(b), y + th * 0.15f), core);
            if (it.end <= d.ahead) dl->AddRectFilled(ImVec2(xOf(b) - 2 * k, y - th * 0.85f), ImVec2(xOf(b), y + th * 0.85f), U32(Mixed(c, light ? kBlack : kWhite, 0.3f), g.ghost ? 0.35f : 0.8f));
        } else {
            std::vector<ImVec2> pts;
            int steps = std::max(4, int((xOf(b) - xOf(a)) / (3 * k)));
            for (int j = 0; j <= steps; j++) {
                float x = xOf(a) + (xOf(b) - xOf(a)) * float(j) / float(steps);
                float wob = std::sin((x - hitX + float(d.now) * pps) * 0.12f / k) * th * 0.6f;
                pts.push_back(ImVec2(x, y + wob));
            }
            dl->AddPolyline(pts.data(), int(pts.size()), U32(c, 0.7f), 0, std::max(1.5f, th * 0.55f));
        }
    }

    // Legato: a wire from the note it comes from.
    for (const auto& it : items) {
        const Gem& g = *it.g;
        if (!g.legato || g.from < 0 || g.from >= int(hw.gems.size())) continue;
        const Gem& f = hw.gems[size_t(g.from)];
        float xa = xOf(f.sec + it.o - d.now), xb = xOf(it.t);
        if (xb < left || xa > right) continue;
        float ya = yOf(f.string), yb = yOf(g.string);
        ImVec4 c = LaneColour(g.string, n, d.theme);
        ImVec2 mid((xa + xb) / 2, std::min(ya, yb) - row * 0.45f);
        dl->AddBezierQuadratic(ImVec2(xa, ya - gh * 0.3f), mid, ImVec2(xb, yb - gh * 0.3f), U32(c, it.t < 0 ? 0.3f : 0.7f), 1.6f * k);
    }

    // Chords: a frame round the notes struck together.
    for (size_t i = 0; i < items.size();) {
        size_t j = i;
        int lo = 99, hi = 0;
        float w = baseW;
        while (j < items.size() && std::fabs(items[j].t - items[i].t) < 1e-4) {
            if (!items[j].g->grace) {
                lo = std::min(lo, items[j].g->string);
                hi = std::max(hi, items[j].g->string);
                w = std::min(w, width[j]);
            }
            j++;
        }
        double t = items[i].t;
        if (hi > lo && t > past && t <= d.ahead) {
            float x = xOf(t), pad = 4 * k;
            float fade = t < 0 ? 0.4f : 1;
            ImVec2 a(x - w / 2 - pad, yOf(hi) - gh / 2 - pad), b(x + w / 2 + pad, yOf(lo) + gh / 2 + pad);
            dl->AddRectFilled(a, b, U32(pal.ink, 0.07f * fade));
            dl->AddRect(a, b, U32(pal.ink, 0.4f * fade), 0, 0, 1.2f * k);
        }
        i = j;
    }

    // The play line, with a soft light round it; a string just struck
    // flashes in its frame there.
    const std::vector<float> flash = flashes(items, n), due = nearnesses(items, n, 0.2 * d.ahead);
    if (!light) fx::GlowV(dl, hitX, top - 10 * k, bottom + 10 * k, 14 * k, U32(pal.accent, 0.22f));
    dl->AddRectFilled(ImVec2(hitX - 1.5f * k, top - 10 * k), ImVec2(hitX + 1.5f * k, bottom + 10 * k), U32(pal.accent));
    // A small marker at each of its ends.
    for (float side : {-1.0f, 1.0f}) {
        float y = side < 0 ? top - 10 * k : bottom + 10 * k;
        dl->AddTriangleFilled(ImVec2(hitX - 5.5f * k, y + side * 1.5f * k), ImVec2(hitX + 5.5f * k, y + side * 1.5f * k), ImVec2(hitX, y - side * 6 * k), U32(pal.accent));
    }
    for (int s = 1; s <= n; s++) {
        ImVec4 c = LaneColour(s, n, d.theme);
        float y = yOf(s), hw2 = baseW / 2 + 3 * k, hh = gh / 2 + 3 * k, f = flash[size_t(s)];
        ImVec2 fa(hitX - hw2, y - hh), fb(hitX + hw2, y + hh);
        if (f > 0.02f) {
            fx::Halo(dl, fa, fb, (6 + 12 * (1 - f)) * k, U32(c, (light ? 0.35f : 0.55f) * f));
            // Light runs back along the string from the strike (on white
            // it would only be a smear).
            if (!light) fx::HGradient(dl, ImVec2(hitX + hw2, y - gh * 0.3f), ImVec2(hitX + hw2 + row * 3.5f, y + gh * 0.3f), U32(c, 0.28f * f), U32(c, 0));
        }
        const float wake = sounding[size_t(s)] >= 0 ? 1 : due[size_t(s)];
        if (wake > 0.02f && f <= 0.02f) dl->AddRectFilled(fa, fb, U32(c, 0.12f * wake));
        dl->AddRect(fa, fb, U32(c, 0.3f + 0.65f * wake), 0, 0, (1.2f + 0.6f * wake) * k);
    }

    // The notes, furthest first so nearer ones lie on top.
    std::vector<float> detailEnd(size_t(n + 1), -1e9f);
    std::vector<std::pair<ImVec2, size_t>> details;  // drawn after, over the notes
    for (size_t idx = items.size(); idx-- > 0;) {
        const Item& it = items[idx];
        const Gem& g = *it.g;
        if (it.t > d.ahead + 0.1 || it.t < past) continue;
        float w = width[idx], h = g.grace ? gh * 0.7f : g.palmMute ? gh * muteH : gh;
        double t = it.t;
        float alpha = 1;
        bool lit = false;
        if (t <= 0) {
            // Struck: it waits on the play line while it rings, unless the
            // next note on the string is already arriving; then it goes.
            if (sounding[size_t(g.string)] == int(idx) && it.end > 0 && xOf(nextT[idx]) - hitX > w + 2 * k) {
                t = 0;
                lit = true;
            } else {
                alpha = std::clamp(float(1 - t / past), 0.0f, 1.0f) * 0.45f;
            }
        }
        float x = xOf(t), y = yOf(g.string);
        if (g.grace) x -= w * 0.6f;
        ImVec4 c = LaneColour(g.string, n, d.theme);
        ImVec4 fill = g.dead ? Mixed(pal.muted, ImVec4(0.5f, 0.5f, 0.5f, 1), 0.3f) : c;
        if (g.ghost) alpha *= 0.55f;
        ImVec2 a(x - w / 2, y - h / 2), b(x + w / 2, y + h / 2);
        if (g.legato) {
            // Not picked: slimmer, no bright top.
            a.y += h * 0.12f;
            b.y -= h * 0.12f;
        }
        // Struck: it glows, a muted note much less. Otherwise it throws a
        // little shadow on the staff.
        if (lit) fx::Halo(dl, a, b, (g.palmMute ? 7 : 13) * k, U32(c, (light ? 0.4f : 0.6f) * (g.palmMute ? 0.55f : 1.0f)));
        else if (alpha > 0.5f) dl->AddRectFilled(ImVec2(a.x + 1 * k, b.y), ImVec2(b.x + 1 * k, b.y + 2.5f * k), IM_COL32(0, 0, 0, int(255 * (light ? 0.14f : 0.4f) * alpha)));
        bool open = g.fret == 0 && !g.dead;
        GemLook look;
        look.fill = fill;
        look.hollow = light ? pal.card : dark;
        look.alpha = alpha;
        look.h = b.y - a.y;
        look.line = 2.5f * k;
        look.open = open;
        look.picked = !g.legato;
        look.mute = g.palmMute;
        if (lit) look.pop = flashOf(-it.t) * (g.palmMute ? kMuteLight : 1.0f);
        gemBody(dl, rectQ(a, b), look, k);
        if (!open && g.tap) tapRim(dl, rectQ(a, b), fill, light, alpha, k, 1);
        // Palm muted: a jaw over and under it, where its string's rails run.
        if (g.palmMute && !g.grace)
            for (float side : {-1.0f, 1.0f}) dl->AddRectFilled(ImVec2(a.x, y + side * railAt - railW), ImVec2(b.x, y + side * railAt + railW), U32(Mixed(c, kWhite, 0.5f * look.pop), alpha));
        if (!g.repeat || lit) {
            float fs = (b.y - a.y) * (label(g, d).size() > 2 ? 0.78f : 0.9f);
            ImVec2 ts = ff->CalcTextSizeA(fs, 1e9f, 0, label(g, d).c_str());
            if (ts.x > w * 0.94f) {
                fs *= w * 0.94f / ts.x;
                ts = ff->CalcTextSizeA(fs, 1e9f, 0, label(g, d).c_str());
            }
            if (fs >= 8 * k) {
                ImFont* tf = d.fretLarge && fs > ff->FontSize * 1.15f ? d.fretLarge : ff;
                if (tf != ff) ts = tf->CalcTextSizeA(fs, 1e9f, 0, label(g, d).c_str());
                dl->AddText(tf, fs, ImVec2(x - ts.x / 2, y - ts.y / 2), open ? U32(c, alpha) : U32(dark, alpha), label(g, d).c_str());
            }
        }
        // How it's reached, small at its top left.
        if (!g.mark.empty() && alpha > 0.5f) {
            ImVec2 ts = lf->CalcTextSizeA(12 * k, 1e9f, 0, g.mark.c_str());
            dl->AddText(lf, 12 * k, ImVec2(a.x - ts.x - 2 * k, a.y - ts.y * 0.55f), U32(Mixed(c, pal.text, 0.5f), alpha), g.mark.c_str());
        }
        if (!g.detail.empty() && alpha > 0.5f) details.push_back({ImVec2(x, g.palmMute ? std::min(a.y, y - railAt - railW) : a.y), idx});
    }
    // What's done with each note, above it, nearest first; ones that would
    // run into the one before on the string are left out.
    std::sort(details.begin(), details.end(), [](const auto& a, const auto& b) { return a.first.x < b.first.x; });
    for (const auto& [at, idx] : details) {
        const Gem& g = *items[idx].g;
        ImVec2 ts = lf->CalcTextSizeA(12 * k, 1e9f, 0, g.detail.c_str());
        float x = at.x - ts.x / 2;
        float& end = detailEnd[size_t(g.string)];
        if (x < end + 4 * k) continue;
        end = x + ts.x;
        ImVec4 c = LaneColour(g.string, n, d.theme);
        dl->AddText(lf, 12 * k, ImVec2(x, at.y - ts.y - 1 * k), U32(Mixed(c, pal.text, 0.45f)), g.detail.c_str());
    }

    // On the right the staff and what's on it come in out of the ground,
    // over the last stretch, rather than at an edge.
    {
        const ImU32 ground = U32(pal.paper);
        fx::HGradient(dl, ImVec2(right - 44 * k, top - 60 * k), ImVec2(right, bottom + 30 * k), ground & ~IM_COL32_A_MASK, ground);
        dl->AddRectFilled(ImVec2(right, top - 60 * k), ImVec2(pos.x + size.x, bottom + 30 * k), ground);
    }

    // Nothing coming: say when the next note is.
    bool coming = false;
    for (const auto& it : items)
        if (it.t > 0) coming = true;
    if (!coming && !loop)
        if (const Gem* next = NextGem(hw, d.now)) {
            int bars = BarsBetween(hw, d.now, next->sec);
            char buf[64];
            if (bars > 1) std::snprintf(buf, sizeof buf, "Next note in %d bars, at bar %d", bars, next->bar + 1);
            else std::snprintf(buf, sizeof buf, "Next note at bar %d", next->bar + 1);
            ImVec2 ts = lf->CalcTextSizeA(17 * k, 1e9f, 0, buf);
            dl->AddText(lf, 17 * k, ImVec2((hitX + right) / 2 - ts.x / 2, (top + bottom) / 2 - ts.y / 2), U32(pal.muted), buf);
        }
}

// A hand position in view, from a time to a time ahead of the hit line.
struct Span {
    double a, b;
    const HandPosition* p;
    bool moved;  // the hand got here from somewhere else, at a
};

std::vector<Span> handSpans(const HighwayDraw& d, const Rounds& r, double past) {
    const Highway& hw = *d.hw;
    std::vector<Span> spans;
    for (double o : r.offsets) {
        double lo = d.now - o + past, hi = d.now - o + d.ahead;
        for (int i = std::max(0, PositionAt(hw, lo)); i < int(hw.positions.size()) && hw.positions[size_t(i)].sec < hi; i++) {
            const HandPosition& p = hw.positions[size_t(i)];
            double a = p.sec, b = i + 1 < int(hw.positions.size()) ? hw.positions[size_t(i + 1)].sec : 1e18;
            bool moved = i > 0 && hw.positions[size_t(i - 1)].fret != p.fret && a >= lo && r.Has(a);
            if (r.loop) {
                a = std::max(a, r.a);
                b = std::min(b, r.b);
            }
            a = std::max(a, lo);
            b = std::min(b, hi);
            if (b > a) spans.push_back({a + o - d.now, b + o - d.now, &p, moved});
        }
    }
    return spans;
}

// The gems in view, far ones first so near ones draw over them.
std::vector<Item> itemsInView(const HighwayDraw& d, const Rounds& r, double past) {
    const Highway& hw = *d.hw;
    std::vector<Item> items;
    for (double o : r.offsets) {
        double lo = d.now - o + past - hw.longest, hi = d.now - o + d.ahead;
        auto it = std::lower_bound(hw.gems.begin(), hw.gems.end(), lo, [](const Gem& g, double v) { return g.sec < v; });
        for (; it != hw.gems.end() && it->sec <= hi; ++it) {
            if (!r.Has(it->sec)) continue;
            double t = it->sec + o - d.now, e = std::min(it->endSec, r.loop ? r.b : it->endSec) + o - d.now;
            if (e < past && t < past) continue;
            items.push_back({t, e, o, &*it});
        }
    }
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.t > b.t; });
    return items;
}

// What's sounding on each string now, for the hit line: a note stays
// there while it rings (a moment at least), then goes. Also whether
// anything is in sight at all.
std::vector<const Gem*> soundingOf(const std::vector<Item>& items, int strings, bool& coming) {
    std::vector<const Gem*> sounding(size_t(strings + 1), nullptr);
    coming = false;
    for (const auto& it : items) {
        if (it.t > 0) coming = true;
        if (it.t <= 0.0 && (it.end > 0.0 || it.t > -0.08) && !sounding[size_t(it.g->string)]) {
            sounding[size_t(it.g->string)] = it.g;
            coming = true;
        }
    }
    return sounding;
}

// The writing, nearest first; far ones that would lie over it are left out.
void drawLabels(ImDrawList* dl, std::vector<Label>& labels, ImFont* lf, float k) {
    std::stable_sort(labels.begin(), labels.end(), [](const Label& a, const Label& b) { return a.t < b.t; });
    std::vector<ImVec4> taken;
    for (const Label& l : labels) {
        ImVec4 r(l.at.x - 2 * k, l.at.y, l.at.x + l.size.x + 2 * k, l.at.y + l.size.y);
        bool clash = false;
        for (const ImVec4& o : taken)
            if (r.x < o.z && r.z > o.x && r.y < o.w && r.w > o.y) {
                clash = true;
                break;
            }
        if (clash) continue;
        taken.push_back(r);
        dl->AddText(lf, l.font, l.at, l.col, l.text->c_str());
    }
}

// Nothing in sight: say when the next note is, on a patch of `back` if
// there's one to keep the highway's lines out of it.
void drawNextNote(ImDrawList* dl, const HighwayDraw& d, ImFont* lf, ImVec2 centre, ImU32 back = 0) {
    const Gem* next = NextGem(*d.hw, d.now);
    if (!next) return;
    int bars = BarsBetween(*d.hw, d.now, next->sec);
    char buf[64];
    if (bars > 1) std::snprintf(buf, sizeof buf, "Next note in %d bars, at bar %d", bars, next->bar + 1);
    else std::snprintf(buf, sizeof buf, "Next note at bar %d", next->bar + 1);
    float fs = 17 * d.k;
    ImVec2 ts = lf->CalcTextSizeA(fs, 1e9f, 0, buf);
    if (back) dl->AddRectFilled(ImVec2(centre.x - ts.x / 2 - 12 * d.k, centre.y - ts.y / 2 - 6 * d.k), ImVec2(centre.x + ts.x / 2 + 12 * d.k, centre.y + ts.y / 2 + 6 * d.k), back);
    dl->AddText(lf, fs, ImVec2(centre.x - ts.x / 2, centre.y - ts.y / 2), U32(PaletteOf(d.theme).muted), buf);
}

// The lanes style, as in Guitar Hero: the highway is the strings side by
// side, the lowest on the left, and a note comes down its string's lane.
void drawLanes(ImDrawList* dl, ImVec2 pos, ImVec2 size, const HighwayDraw& d) {
    const Palette& pal = PaletteOf(d.theme);
    const float k = d.k;
    const Highway& hw = *d.hw;
    const int n = hw.strings;

    float bottom = std::clamp(size.y * 0.16f, 56 * k, 96 * k);
    Perspective P = MakePerspective(pos.x, pos.y, size.x, size.y, bottom, d.ahead, d.depth * 0.75f);
    // The lowest string on the left, or on the right if flipped.
    auto across = [&](int s) { return d.flip ? -LaneAcross(s, n) : LaneAcross(s, n); };
    const double past = -0.2 * d.ahead;  // how far past the hit line the highway is drawn
    const float laneW = 2 * P.halfW / float(n);
    // Where a note is drawn, t seconds ahead. A grace note keeps to the
    // left, clear of the number of the note it leads to.
    auto place = [&](const Gem& g, double t) -> ImVec2 { return ImVec2(P.X(across(g.string) - (g.grace ? 0.62f / float(n) : 0), t), P.Y(t)); };
    // A note's size at the hit line. Notes that aren't picked are
    // narrower, so the ones to pick stand out.
    const float baseH = laneW * 0.4f;
    auto baseW = [&](const Gem& g) { return laneW * (g.grace ? 0.3f : g.legato ? 0.58f : 0.74f); };
    bool light = d.theme == Theme::Light;
    ImFont* lf = d.label ? d.label : ImGui::GetFont();
    ImFont* ff = d.fret ? d.fret : ImGui::GetFont();
    auto quad = [&](float l, float r, double a, double b, ImU32 col) {
        dl->AddQuadFilled(ImVec2(P.X(l, a), P.Y(a)), ImVec2(P.X(r, a), P.Y(a)), ImVec2(P.X(r, b), P.Y(b)), ImVec2(P.X(l, b), P.Y(b)), col);
    };

    backdrop(dl, ImVec2(P.cx, P.Y(d.ahead)), size.x * 0.42f, size.y * 0.5f, d.theme);
    // The highway's surface, fading into the distance, in strips.
    {
        ImVec4 surf = light ? Mixed(pal.card, ImVec4(0, 0, 0, 1), 0.05f) : Mixed(pal.paper, ImVec4(1, 1, 1, 1), d.theme == Theme::Oled ? 0.06f : 0.05f);
        const int strips = 32;
        double t0 = past, t1 = d.ahead;
        for (int i = 0; i < strips; i++) {
            double a = t0 + (t1 - t0) * i / strips, b = t0 + (t1 - t0) * (i + 1) / strips;
            float alpha = 1 - std::pow(float(std::max(0.0, b) / d.ahead), 3.0f);
            ImVec4 c = surf;
            c.w = std::clamp(alpha, 0.0f, 1.0f);
            quad(-1, 1, a, b, U32(c));
        }
        // Its edges, with a little of the accent's light on them.
        ImU32 edge = U32(pal.staff, 0.9f);
        for (float side : {-1.0f, 1.0f}) {
            ImVec2 a(P.X(side, past), P.Y(past)), b(P.X(side, d.ahead), P.Y(d.ahead));
            if (d.theme == Theme::Dark) dl->AddLine(a, b, U32(pal.accent, 0.09f), 7 * k);
            dl->AddLine(a, b, edge, 1.5f * k);
        }
    }

    Rounds rounds = RoundsOf(d);
    std::vector<Item> items = itemsInView(d, rounds, past);
    const std::vector<Mute> mutes = mutesOf(items, d.now, 0, d.ahead, rounds.loop ? rounds.b : 1e18);
    // How far off something is, for fading it: 1 at the hit line, less far away.
    auto nearness = [&](double t, float least) { return 1 - (1 - least) * float(std::clamp(t / d.ahead, 0.0, 1.0)); };

    // The selection, shaded on the surface.
    if (d.selection) {
        for (double o : rounds.offsets) {
            double a = std::max(past, d.selA + o - d.now), b = std::min(d.ahead, d.selB + o - d.now);
            if (b <= a) continue;
            quad(-1, 1, a, b, U32(pal.select, 0.6f));
            if (rounds.loop && (o > 0 || d.selA > d.now)) {
                double t = d.selA + o - d.now;
                if (t > past && t < d.ahead)
                    dl->AddLine(ImVec2(P.X(-1, t), P.Y(t)), ImVec2(P.X(1, t), P.Y(t)), U32(pal.accent, 0.8f), 2.5f * k * P.Scale(t));
            }
        }
    }

    // Palm mutes: the muted stretch of a string's lane is a channel, a
    // shade darker than the highway, between two rails (drawn below, over
    // the lines across).
    const float railAt = 0.86f / float(n);  // a rail's distance from its string, across the highway
    for (const Mute& m : mutes) {
        float x = across(m.g->string);
        ImU32 shade = IM_COL32(0, 0, 0, int(255 * (light ? 0.08f : 0.36f)));
        fx::QuadGradient(dl, ImVec2(P.X(x - railAt, m.b), P.Y(m.b)), ImVec2(P.X(x + railAt, m.b), P.Y(m.b)), ImVec2(P.X(x + railAt, m.a), P.Y(m.a)),
                         ImVec2(P.X(x - railAt, m.a), P.Y(m.a)), fx::Fade(shade, nearness(m.b, 0.3f)), fx::Fade(shade, nearness(m.a, 0.3f)));
    }

    // Faint lines between the lanes, then the strings down the middle of
    // each, thicker low.
    for (int i = 1; i < n; i++) {
        float x = -1 + 2.0f * float(i) / float(n);
        const int seg = 4;
        for (int j = 0; j < seg; j++) {
            double a = d.ahead * j / seg, b = d.ahead * (j + 1) / seg;
            dl->AddLine(ImVec2(P.X(x, a), P.Y(a)), ImVec2(P.X(x, b), P.Y(b)), U32(pal.staff, 0.3f * nearness(a, 0.0f)), 1);
        }
    }
    for (int s = 1; s <= n; s++) {
        ImVec4 c = LaneColour(s, n, d.theme);
        float th = (1.0f + 0.35f * float(n - s)) * k;
        const int seg = 8;
        for (int i = 0; i < seg; i++) {
            double a = past + (d.ahead - past) * i / seg, b = past + (d.ahead - past) * (i + 1) / seg;
            float fade = 1 - float(std::max(0.0, a) / d.ahead);
            dl->AddLine(ImVec2(P.X(across(s), a), P.Y(a)), ImVec2(P.X(across(s), b), P.Y(b)), U32(c, 0.30f * fade + 0.05f),
                        th * std::sqrt(P.Scale(a)));
        }
    }

    // Bar and beat lines across, bar numbers and sections beside them;
    // beat lines through a rest between a loop's rounds too.
    for (double t : RestBeats(d)) {
        const float y = P.Y(t);
        dl->AddLine(ImVec2(P.X(-1, t), y), ImVec2(P.X(1, t), y), U32(pal.staff, 0.35f * (1 - float(t / d.ahead))), std::max(1.0f, 1.0f * k * P.Scale(t)));
    }
    for (double o : rounds.offsets) {
        double lo = d.now - o + past, hi = d.now - o + d.ahead;
        auto it = std::lower_bound(hw.lines.begin(), hw.lines.end(), lo, [](const HighwayLine& l, double v) { return l.sec < v; });
        for (; it != hw.lines.end() && it->sec <= hi; ++it) {
            if (!rounds.Has(it->sec)) continue;
            double t = it->sec + o - d.now;
            float sc = P.Scale(t), y = P.Y(t);
            float fade = 1 - float(std::max(0.0, t) / d.ahead);
            if (it->barStart) {
                dl->AddLine(ImVec2(P.X(-1, t), y), ImVec2(P.X(1, t), y), U32(pal.staff, 0.9f * fade + 0.1f), std::max(1.0f, 2.2f * k * sc));
                float fs = std::max(12 * k, 15 * k * sc);
                char buf[16];
                std::snprintf(buf, sizeof buf, "%d", it->bar + 1);
                ImVec2 ts = lf->CalcTextSizeA(fs, 1e9f, 0, buf);
                dl->AddText(lf, fs, ImVec2(P.X(-1, t) - ts.x - 10 * k * std::max(0.5f, sc), y - ts.y / 2), U32(pal.muted, 0.35f + 0.65f * fade), buf);
                if (!it->section.empty()) {
                    float ss = std::max(12 * k, 16 * k * sc);
                    ImVec2 ss2 = lf->CalcTextSizeA(ss, 1e9f, 0, it->section.c_str());
                    // Above the line, clear of a hand position named on it.
                    sectionLabel(dl, lf, ss, ImVec2(P.X(1, t) + 12 * k * sc, y - ss2.y - 1 * k), it->section, pal.accent, 0.35f + 0.65f * fade);
                }
            } else {
                dl->AddLine(ImVec2(P.X(-1, t), y), ImVec2(P.X(1, t), y), U32(pal.staff, 0.35f * fade), std::max(1.0f, 1.0f * k * sc));
            }
        }
        auto ct = std::lower_bound(hw.chords.begin(), hw.chords.end(), lo, [](const HighwayChord& c, double v) { return c.sec < v; });
        for (; ct != hw.chords.end() && ct->sec <= hi; ++ct) {
            if (!rounds.Has(ct->sec)) continue;
            double t = ct->sec + o - d.now;
            if (t < 0) continue;
            float sc = P.Scale(t), fs = 17 * k * std::max(0.6f, sc);
            float fade = 1 - float(t / d.ahead);
            ImVec2 ts = lf->CalcTextSizeA(fs, 1e9f, 0, ct->name.c_str());
            dl->AddText(lf, fs, ImVec2(P.X(-1, t) - ts.x - 44 * k * std::max(0.6f, sc), P.Y(t) - ts.y / 2), U32(pal.text, fade), ct->name.c_str());
        }
    }
    // Lanes don't show where on the neck a note is, so each move of the
    // hand is named at the side: the fret its first finger goes to.
    for (const Span& sp : handSpans(d, rounds, past)) {
        if (!sp.moved || sp.a < 0) continue;
        float sc = P.Scale(sp.a), y = P.Y(sp.a), fade = 1 - float(sp.a / d.ahead);
        float fs = std::max(12 * k, 15 * k * sc);
        char buf[16];
        std::snprintf(buf, sizeof buf, "%dfr", sp.p->fret);
        float x = P.X(1, sp.a);
        dl->AddLine(ImVec2(x, y), ImVec2(x + 8 * k * sc, y), U32(pal.accent, 0.4f + 0.6f * fade), std::max(1.5f, 3 * k * sc));
        dl->AddText(lf, fs, ImVec2(x + 12 * k * std::max(0.5f, sc), y + 1 * k), U32(pal.text, 0.3f + 0.6f * fade), buf);
    }

    const ImVec4 dark = ColourOf(0x111114);
    bool coming = false;
    std::vector<const Gem*> sounding = soundingOf(items, n, coming);

    // The rails of the palm mutes: they close where the mute lets go.
    for (const Mute& m : mutes) {
        ImVec4 c = LaneColour(m.g->string, n, d.theme);
        float x = across(m.g->string);
        ImU32 near = U32(c, 0.85f * nearness(m.a, 0.25f)), far = U32(c, 0.85f * nearness(m.b, 0.25f));
        float wa = std::max(0.6f, laneW * 0.011f * P.Scale(m.a)), wb = std::max(0.6f, laneW * 0.011f * P.Scale(m.b));
        for (float side : {-1.0f, 1.0f}) {
            ImVec2 pa(P.X(x + side * railAt, m.a), P.Y(m.a)), pb(P.X(x + side * railAt, m.b), P.Y(m.b));
            fx::QuadGradient(dl, ImVec2(pb.x - wb, pb.y), ImVec2(pb.x + wb, pb.y), ImVec2(pa.x + wa, pa.y), ImVec2(pa.x - wa, pa.y), far, near);
        }
        if (m.closed) dl->AddLine(ImVec2(P.X(x - railAt, m.b) - wb, P.Y(m.b)), ImVec2(P.X(x + railAt, m.b) + wb, P.Y(m.b)), far, std::max(1.0f, 2 * wb));
    }

    // Sustains first, under every gem: a ribbon with a brighter core, and
    // a line across where the note stops. A palm-muted note has none: it
    // doesn't ring, and its channel shows how long it's held.
    for (const auto& it : items) {
        const Gem& g = *it.g;
        if (it.end - it.t < 0.22 || g.dead || g.grace || g.palmMute) continue;
        double a = std::max(0.0, it.t), b = std::min(d.ahead, it.end);
        if (b <= a) continue;
        ImVec4 c = LaneColour(g.string, n, d.theme);
        float tail = laneW * 0.13f;
        float halfA = tail * P.Scale(a), halfB = tail * P.Scale(b);
        // While it's held it's lit: brighter, with a soft light round it.
        const bool held = it.t <= 0 && !g.ghost;
        float alpha = g.ghost ? 0.25f : held ? 0.8f : 0.5f;
        ImVec2 pa = place(g, a), pb = place(g, b);
        if (held)
            dl->AddQuadFilled(ImVec2(pa.x - halfA * 2.4f, pa.y), ImVec2(pa.x + halfA * 2.4f, pa.y), ImVec2(pb.x + halfB * 2.4f, pb.y),
                              ImVec2(pb.x - halfB * 2.4f, pb.y), U32(c, light ? 0.12f : 0.18f));
        if (!g.vibrato) {
            dl->AddQuadFilled(ImVec2(pa.x - halfA, pa.y), ImVec2(pa.x + halfA, pa.y), ImVec2(pb.x + halfB, pb.y), ImVec2(pb.x - halfB, pb.y), U32(c, alpha));
            const ImU32 core = U32(Mixed(c, light ? kBlack : kWhite, light ? 0.25f : 0.55f), g.ghost ? 0.2f : held ? 0.9f : 0.45f);
            dl->AddQuadFilled(ImVec2(pa.x - halfA * 0.3f, pa.y), ImVec2(pa.x + halfA * 0.3f, pa.y), ImVec2(pb.x + halfB * 0.3f, pb.y), ImVec2(pb.x - halfB * 0.3f, pb.y), core);
            if (it.end <= d.ahead)
                dl->AddLine(ImVec2(pb.x - halfB * 1.7f, pb.y), ImVec2(pb.x + halfB * 1.7f, pb.y), U32(Mixed(c, light ? kBlack : kWhite, 0.3f), alpha + 0.15f),
                            std::max(1.0f, 2 * k * P.Scale(b)));
        } else {
            // Vibrato: the tail wobbles.
            std::vector<ImVec2> pts;
            int steps = std::max(4, int((b - a) / 0.03));
            for (int i = 0; i <= steps; i++) {
                double t = a + (b - a) * i / steps;
                float sc = P.Scale(t);
                float wob = std::sin(float((t + d.now) * 6.2831853 * 6)) * tail * 1.1f * sc;
                ImVec2 q = place(g, t);
                pts.push_back(ImVec2(q.x + wob, q.y));
            }
            dl->AddPolyline(pts.data(), int(pts.size()), U32(c, alpha + 0.2f), 0, std::max(1.5f, tail * 0.9f * P.Scale(a)));
        }
    }

    // Notes joined without picking: a wire from the one before on the
    // string, so a legato run reads as a chain.
    for (const auto& it : items) {
        const Gem& g = *it.g;
        if (g.from < 0 || it.t <= 0 || it.t > d.ahead) continue;
        const Gem& f = hw.gems[size_t(g.from)];
        if (!rounds.Has(f.sec)) continue;
        double tf = std::max(0.0, f.sec + it.o - d.now);
        if (tf >= it.t) continue;
        ImVec2 pa = place(f, tf), pb = place(g, it.t);
        float fade = 1 - float(it.t / d.ahead) * 0.6f;
        ImU32 col = U32(Mixed(LaneColour(g.string, n, d.theme), pal.text, 0.3f), 0.85f * fade);
        float ha = laneW * 0.05f * P.Scale(tf), hb = laneW * 0.05f * P.Scale(it.t);
        dl->AddQuadFilled(ImVec2(pa.x - ha, pa.y), ImVec2(pa.x + ha, pa.y), ImVec2(pb.x + hb, pb.y), ImVec2(pb.x - hb, pb.y), col);
    }

    // Chords: a frame round the notes struck together.
    for (size_t i = 0; i < items.size();) {
        size_t j = i;
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        int count = 0;
        double t = items[i].t;
        float sc = P.Scale(t);
        while (j < items.size() && std::fabs(items[j].t - t) < 1e-4) {
            const Gem& g = *items[j].g;
            if (!g.grace) {
                ImVec2 q = place(g, t);
                float hw2 = baseW(g) * sc / 2, hh = baseH * sc / 2;
                x0 = std::min(x0, q.x - hw2);
                x1 = std::max(x1, q.x + hw2);
                y0 = std::min(y0, q.y - hh);
                y1 = std::max(y1, q.y + hh);
                count++;
            }
            j++;
        }
        if (count > 1 && t > 0 && t <= d.ahead) {
            float pad = 2 * k * sc;
            float fade = 1 - float(t / d.ahead) * 0.6f;
            ImVec2 a(x0 - pad, y0 - pad), b(x1 + pad, y1 + pad);
            dl->AddRectFilled(a, b, U32(pal.ink, 0.10f * fade));
            dl->AddRect(a, b, U32(pal.ink, 0.35f * fade), 0, 0, std::max(1.0f, 1.2f * k * sc));
        }
        i = j;
    }

    std::vector<Label> labels;
    // room is the space up to the next gem on the string: crowded gems
    // get flatter rather than piling up, down to slivers far off.
    // pop is how fresh its strike is (1 just struck, fading to 0).
    auto gem = [&](const Gem& g, double t, float x, float y, float sc, float alpha, bool lit, float room, float pop = 0) {
        ImVec4 c = LaneColour(g.string, n, d.theme);
        bool plain = g.repeat && !lit;  // no number: it's the one before again
        if (g.palmMute) pop *= kMuteLight;
        const float swell = sc * (1 + 0.1f * pop);  // struck: it swells for a moment
        float gw = baseW(g) * swell, gh = baseH * (g.grace ? 0.75f : plain ? 0.5f : 1.0f) * swell;
        gh = std::max(std::min(gh, room * 0.84f), std::min(gh, 2.5f * k));
        if (plain) gw *= 0.8f;
        ImVec2 a(x - gw / 2, y - gh / 2), b(x + gw / 2, y + gh / 2);
        bool open = g.fret == 0 && !g.dead;
        ImVec4 fill = g.dead ? Mixed(pal.muted, ImVec4(0.5f, 0.5f, 0.5f, 1), 0.3f) : c;
        if (g.ghost) alpha *= 0.55f;
        // Struck: it glows, a muted note much less. Coming: it throws a
        // little shadow on the highway.
        if (lit) fx::Halo(dl, a, b, (g.palmMute ? 9 : 16) * k * sc, U32(c, (light ? 0.4f : 0.6f) * (g.palmMute ? 0.55f : 1.0f) * alpha));
        else if (gh > 6 * k) fx::VGradient(dl, ImVec2(a.x, b.y), ImVec2(b.x, b.y + gh * 0.32f), IM_COL32(0, 0, 0, int(255 * (light ? 0.16f : 0.38f) * alpha)), IM_COL32(0, 0, 0, 0));
        GemLook look;
        look.fill = fill;
        look.hollow = light ? pal.card : dark;
        look.alpha = alpha;
        look.h = gh;
        look.line = std::clamp(3 * k * sc, 1.0f, std::max(1.0f, gh * 0.3f));
        look.open = open;
        look.plain = plain;
        look.picked = !g.legato;
        look.mute = g.palmMute;
        look.pop = pop;
        gemBody(dl, rectQ(a, b), look, k);
        // Tapped notes are ringed inside: they're the other hand's.
        if (!open && g.tap && gh > 6 * k) tapRim(dl, rectQ(a, b), fill, light, alpha, k, std::min(1.0f, sc));
        // Palm muted: a jaw either side of it, where its lane's rails run.
        float jaw = 0;
        if (g.palmMute && !g.grace) {
            float jx = railAt * P.halfW * sc, jw = std::max(1.0f, laneW * 0.02f * sc);
            jaw = jx + jw;
            for (float side : {-1.0f, 1.0f}) dl->AddRectFilled(ImVec2(x + side * jx - jw, a.y), ImVec2(x + side * jx + jw, b.y), U32(Mixed(c, kWhite, 0.5f * pop), alpha));
        }
        float fs = gh * (label(g, d).size() > 2 ? 0.78f : 0.92f);
        float textW = open ? std::min(gw, gh * 2.4f) : gw;
        if (fs >= 9 * k && !plain) {
            ImVec2 ts = ff->CalcTextSizeA(fs, 1e9f, 0, label(g, d).c_str());
            if (ts.x > textW * 0.92f) {
                fs *= textW * 0.92f / ts.x;
                ts = ff->CalcTextSizeA(fs, 1e9f, 0, label(g, d).c_str());
            }
            ImU32 tc = open ? U32(c, alpha) : U32(dark, alpha);
            // Big numbers from the font made big, so they stay sharp.
            ImFont* tf = d.fretLarge && fs > (d.fret ? d.fret->FontSize : 26) * 1.15f ? d.fretLarge : ff;
            if (tf != ff) ts = tf->CalcTextSizeA(fs, 1e9f, 0, label(g, d).c_str());
            dl->AddText(tf, fs, ImVec2(x - ts.x / 2, y - ts.y / 2), tc, label(g, d).c_str());
        }
        ImU32 lc = U32(Mixed(c, pal.text, 0.45f), alpha);
        // How it's reached, to its left.
        if (!g.mark.empty() && gh >= 12 * k) {
            float ms = std::clamp(gh * 0.62f, 12 * k, 22 * k);
            ImVec2 ts = lf->CalcTextSizeA(ms, 1e9f, 0, g.mark.c_str());
            labels.push_back({t, ImVec2(a.x - ts.x - 3 * k * sc, y - ts.y / 2), ts, ms, lc, &g.mark});
        }
        // What's done with it: above it, or to its right when the next
        // note is in the way.
        if (!g.detail.empty() && sc > 0.4f) {
            float ls = std::max(12 * k, 15 * k * sc);
            ImVec2 ts = lf->CalcTextSizeA(ls, 1e9f, 0, g.detail.c_str());
            bool beside = room < gh + ts.y + 4 * k;
            ImVec2 at = beside ? ImVec2(std::max(b.x, x + jaw) + 4 * k * sc, y - ts.y / 2) : ImVec2(x - ts.x / 2, a.y - ts.y - 2 * k * sc);
            labels.push_back({t, at, ts, ls, lc, &g.detail});
        }
    };

    // The hit line, lit, with a target per string. A string just struck
    // flashes: its target fills and glows, and light runs a little way
    // up its lane, under the notes.
    const std::vector<float> flash = flashes(items, n), due = nearnesses(items, n, 0.3 * d.ahead);
    {
        float hitW = laneW * 0.74f, hitH = laneW * 0.42f;
        for (int s = 1; s <= n; s++) {
            float f = flash[size_t(s)];
            if (f < 0.02f) continue;
            ImVec4 c = LaneColour(s, n, d.theme);
            float l = across(s) - 0.74f / float(n), r = across(s) + 0.74f / float(n);
            double far = 0.3 * d.ahead;
            fx::QuadGradient(dl, ImVec2(P.X(l, far), P.Y(far)), ImVec2(P.X(r, far), P.Y(far)), ImVec2(P.X(r, 0), P.Y(0)), ImVec2(P.X(l, 0), P.Y(0)),
                             U32(c, 0), U32(c, (light ? 0.22f : 0.3f) * f));
        }
        const float x0 = P.X(-1, 0) - 4 * k, x1 = P.X(1, 0) + 4 * k;
        if (!light) fx::GlowH(dl, P.hitY, x0, x1, 12 * k, U32(pal.accent, 0.2f));
        dl->AddLine(ImVec2(x0, P.hitY), ImVec2(x1, P.hitY), U32(pal.text, light ? 0.6f : 0.75f), 2 * k);
        for (int s = 1; s <= n; s++) {
            ImVec4 c = LaneColour(s, n, d.theme);
            float x = P.X(across(s), 0), f = flash[size_t(s)];
            ImVec2 a(x - hitW / 2, P.hitY - hitH / 2), b(x + hitW / 2, P.hitY + hitH / 2);
            dl->AddRectFilled(a, b, U32(pal.paper, light ? 0.5f : 0.4f));  // a pad, set into the highway
            if (f > 0.02f) {
                fx::Halo(dl, a, b, (8 + 14 * (1 - f)) * k, U32(c, (light ? 0.35f : 0.55f) * f));
                dl->AddRectFilled(a, b, U32(c, 0.3f * f));
            }
            const float wake = sounding[size_t(s)] ? 1 : due[size_t(s)];
            if (wake > 0.02f && f <= 0.02f) dl->AddRectFilled(a, b, U32(c, 0.14f * wake));
            dl->AddRect(a, b, U32(c, 0.45f + 0.55f * wake), 0, 0, (1.5f + 0.8f * wake) * k);
        }
        // String names under it.
        float ny = P.hitY + hitH / 2 + 8 * k;
        for (int s = 1; s <= n; s++) {
            const std::string nm = stringName(hw, s);
            const char* name = nm.c_str();
            ImVec2 ts = lf->CalcTextSizeA(15 * k, 1e9f, 0, name);
            dl->AddText(lf, 15 * k, ImVec2(P.X(across(s), 0) - ts.x / 2, ny), U32(LaneColour(s, n, d.theme), 0.85f), name);
        }
    }

    // What's sounding sits on the hit line, under the notes arriving,
    // unless the next to arrive is the same note again with no number
    // of its own: then it stays on top, so the fret is always in sight.
    std::vector<bool> sameNext(size_t(n + 1), false);
    for (const auto& it : items)
        if (it.t > 0) sameNext[size_t(it.g->string)] = it.g->repeat;  // the nearest is the last seen
    auto struck = [&](bool onTop) {
        for (const auto& it : items) {
            const Gem& g = *it.g;
            if (it.t > 0 || sounding[size_t(g.string)] != &g || sameNext[size_t(g.string)] != onTop) continue;
            ImVec2 q = place(g, 0);
            gem(g, 0, q.x, q.y, 1, 1, true, 1e9f, flashOf(-it.t));
        }
    };
    struck(false);
    // The gem drawn last on each string, which is the next one struck
    // after the one being drawn.
    struct Drawn {
        float x = 0, y = 1e9f, w = 0;
    };
    std::vector<Drawn> above(size_t(n + 1));
    for (const auto& it : items) {
        const Gem& g = *it.g;
        if (it.t > d.ahead || it.t <= 0) continue;
        float alpha = std::min(1.0f, float((d.ahead - it.t) / (d.ahead * 0.15)));  // fade in at the far end
        ImVec2 q = place(g, it.t);
        float sc = P.Scale(it.t), gw = baseW(g) * sc;
        Drawn& prev = above[size_t(g.string)];
        bool overlaps = prev.y < 1e8f && std::fabs(q.x - prev.x) < (gw + prev.w) / 2;
        float room = overlaps && !g.grace ? q.y - prev.y : 1e9f;
        if (!g.grace) prev = {q.x, q.y, gw};
        gem(g, it.t, q.x, q.y, sc, std::clamp(alpha, 0.0f, 1.0f), false, room);
    }
    struck(true);

    drawLabels(dl, labels, lf, k);
    if (!coming && !rounds.loop) drawNextNote(dl, d, lf, ImVec2(P.cx, P.Y(d.ahead * 0.22)));
}

// The fretboard style, as in Rocksmith: the strings stand across the foot
// of the panel as a wall of fret wires, the lowest string at the top, and
// the highway runs away behind it, a lane to each fret. A note comes down
// its fret's lane at its string's height and lands on the string. It's
// seen through a Camera, from above and a little to the right.
void drawFretboard(ImDrawList* dl, ImVec2 pos, ImVec2 size, const HighwayDraw& d) {
    const Palette& pal = PaletteOf(d.theme);
    const float k = d.k;
    const Highway& hw = *d.hw;
    const int n = hw.strings;
    const bool light = d.theme == Theme::Light;
    ImFont* lf = d.label ? d.label : ImGui::GetFont();
    ImFont* ff = d.fret ? d.fret : ImGui::GetFont();
    const ImVec4 dark = ColourOf(0x111114), white(1, 1, 1, 1), black(0, 0, 0, 1);
    // Big numbers from the font made big, so they stay sharp.
    auto digits = [&](float fs) { return d.fretLarge && fs > ff->FontSize * 1.15f ? d.fretLarge : ff; };
    auto centred = [&](ImFont* f, float fs, ImVec2 c, ImU32 col, const char* s) {
        ImVec2 ts = f->CalcTextSizeA(fs, 1e9f, 0, s);
        dl->AddText(f, fs, ImVec2(c.x - ts.x / 2, c.y - ts.y / 2), col, s);
    };

    // The wall of strings: more of the panel for more strings, and room
    // under it at the front for the fret numbers.
    const float stackH = std::clamp(size.y * (0.22f + 0.01f * float(n)), 104 * k, 250 * k);
    const float gap = stackH / float(n);
    // String 1, the lowest, at the top as Rocksmith has it, or at the
    // bottom as tab has it if flipped.
    auto heightOf = [&](int s) { return gap * (d.flip ? float(s - 1) + 0.5f : float(n - s) + 0.5f); };
    const float frontRoom = std::clamp(size.y * 0.085f, 44 * k, 60 * k);
    const float bottomY = pos.y + size.y;
    // The far end of the floor is `deep` times as far off as the wall, and
    // drawn far enough down the panel for the top string's notes there.
    const float deep = std::max(1.0f, d.depth * 1.25f);
    const float farY = pos.y + 46 * k + stackH / (1 + deep);
    // The frets shown fill most of the panel's width at the wall.
    const float fretLo = d.fretLo, fretHi = std::max(d.fretHi, d.fretLo + 1);
    const float fretMid = (fretLo + fretHi) / 2, fretW = size.x * 0.8f / (fretHi - fretLo);
    auto X = [&](float wire) { return (wire - fretMid) * fretW; };
    const float numSize = std::clamp(fretW * 0.26f, 17 * k, 30 * k);  // the fret numbers along the front

    // The camera, turned a little so the neck recedes to the left. That
    // brings the right of the wall forward and down, so it's set twice:
    // the second time with the frets shown centred and the lowest of the
    // front numbers inside the panel.
    const float focal = size.x * 0.8f, yaw = 0.09f, pitch = 0.13f;
    float floorY = bottomY - frontRoom, ax = pos.x + size.x / 2;
    Camera cam;
    float zNum = 0, horizonY = 0;
    for (int pass = 0; pass < 2; pass++) {
        horizonY = (farY * (1 + deep) - floorY) / deep;
        cam = MakeCamera(focal, yaw, pitch, ax, floorY, horizonY);
        // The numbers lie on the floor in front of the wall.
        zNum = cam.Away((floorY - horizonY) / (floorY + frontRoom * 0.5f - horizonY) - 1);
        if (pass) break;
        float l = cam.Project(X(fretLo), 0, 0).x, r = cam.Project(X(fretHi), 0, 0).x;
        ax += pos.x + size.x / 2 - (l + r) / 2;
        float low = cam.Project(X(fretHi), 0, zNum).y + numSize * 0.62f;
        floorY -= std::max(0.0f, low - (bottomY - 3 * k));
    }
    const float zFar = cam.Away(deep);
    // The floor comes on under the wall to the foot of the panel, and
    // past it on the left, where it's drawn higher.
    const double past = (1 / (1.3 * (bottomY - horizonY) / (floorY - horizonY)) - 1) / deep * d.ahead;
    auto Z = [&](double t) { return float(t / d.ahead) * zFar; };
    auto proj = [&](float x, float y, double t) { return cam.Project(x, y, Z(t)); };
    auto at = [&](float x, float y, double t) {
        Camera::Point p = cam.Project(x, y, Z(t));
        return ImVec2(p.x, p.y);
    };
    auto floorQuad = [&](float l, float r, double a, double b, ImU32 col) { dl->AddQuadFilled(at(l, 0, a), at(r, 0, a), at(r, 0, b), at(l, 0, b), col); };
    auto fadeOf = [&](double t) { return 1 - float(std::clamp(t / d.ahead, 0.0, 1.0)); };

    // The neck: the road is the frets shown and half a fret either side;
    // the rest of it lies beside the road as far as the panel shows.
    const int lastWire = std::max(24, int(std::ceil(fretHi)) + 1);
    const float xMin = -3 * focal, xMax = 2.4f * focal;  // well past the panel's edges, still in front of the camera
    const float roadL = std::max(0.0f, fretLo - 0.5f), roadR = std::min(float(lastWire), fretHi + 0.5f);
    const float neckL = std::max(X(0), xMin), neckR = std::min(X(float(lastWire)), xMax);

    // Where the hand is at a time, for open strings: they're drawn across
    // it, or as near to it as the frets shown go. Its middle, and how
    // wide it is.
    auto handAt = [&](double sec, float& width) -> float {
        float span = 3.6f, mid = fretMid;
        int i = PositionAt(hw, sec + 1e-6);
        if (i < 0 && !hw.positions.empty()) i = 0;
        if (i >= 0) {
            const HandPosition& p = hw.positions[size_t(i)];
            span = float(p.span) * 0.92f;
            mid = float(p.fret - 1) + float(p.span) / 2;
        }
        span = std::min(span, (fretHi - fretLo) * 0.8f);
        width = fretW * span;
        return X(std::clamp(mid, fretLo + span / 2, fretHi - span / 2));
    };
    auto inHand = [&](double sec, int fret) {
        int i = PositionAt(hw, sec + 1e-6);
        if (i < 0) return false;
        const HandPosition& p = hw.positions[size_t(i)];
        return fret >= p.fret && fret < p.fret + p.span;
    };
    // Where a note is in the world, and where it's drawn t seconds ahead.
    auto xOf = [&](const Gem& g) {
        float w = 0;
        return g.fret == 0 ? handAt(g.sec, w) : X(float(g.fret) - 0.5f);
    };
    auto place = [&](const Gem& g, double t) { return proj(xOf(g), heightOf(g.string), t); };
    // A gem's outline, standing in the plane of the strings so it leans
    // with the neck: half a width and height in the world, grown by `grow`
    // pixels, and its top cut down to `top` of its height (for its lit
    // edge). Top left, top right, bottom right, bottom left.
    auto quad = [&](float cx, float cy, double t, float hw, float hh, float sc, float grow = 0, float top = 1) {
        float g = grow / std::max(0.05f, sc);
        hw += g;
        hh += g;
        float y0 = cy + hh, y1 = cy + hh - 2 * hh * top;
        return Quad{{at(cx - hw, y0, t), at(cx + hw, y0, t), at(cx + hw, y1, t), at(cx - hw, y1, t)}};
    };
    // A note's size at the wall. Notes that aren't picked are narrower,
    // so the ones to pick stand out.
    const float baseH = std::min(gap * 0.8f, fretW * 0.5f);
    auto baseW = [&](const Gem& g) {
        if (g.fret == 0 && !g.dead) {  // an open string spans the hand (a muted one is just a note)
            float w = 0;
            handAt(g.sec, w);
            return w;
        }
        return std::min(fretW * 0.8f, baseH * 2.4f) * (g.grace ? 0.65f : g.legato ? 0.8f : 1.0f);
    };

    // A palm-muted note has a jaw either side of it: how far from its
    // middle, and half how thick, in the world.
    const float jawW = baseH * 0.055f;
    auto railOf = [&](const Gem& g) { return baseW(g) / 2 + baseH * 0.2f; };

    Rounds rounds = RoundsOf(d);
    std::vector<Span> spans = handSpans(d, rounds, past);
    std::vector<Item> items = itemsInView(d, rounds, past);
    bool coming = false;
    std::vector<const Gem*> sounding = soundingOf(items, n, coming);
    // The hand's frets now.
    int handLo = 0, handHi = -1;
    for (const Span& sp : spans)
        if (sp.a <= 0 && sp.b > 0) {
            handLo = sp.p->fret;
            handHi = sp.p->fret + sp.p->span - 1;
        }

    backdrop(dl, at(0, stackH * 0.5f, d.ahead), size.x * 0.4f, size.y * 0.42f, d.theme);
    // The road's surface, fading into the distance, in strips.
    const ImVec4 surf = light ? Mixed(pal.card, black, 0.05f) : Mixed(pal.paper, white, d.theme == Theme::Oled ? 0.07f : 0.055f);
    {
        const int strips = 32;
        for (int i = 0; i < strips; i++) {
            double a = past + (d.ahead - past) * i / strips, b = past + (d.ahead - past) * (i + 1) / strips;
            float alpha = 1 - std::pow(float(std::max(0.0, b) / d.ahead), 3.0f);
            floorQuad(X(roadL), X(roadR), a, b, U32(surf, std::clamp(alpha, 0.0f, 1.0f)));
        }
    }

    // The selection, shaded on the road.
    if (d.selection) {
        for (double o : rounds.offsets) {
            double a = std::max(past, d.selA + o - d.now), b = std::min(d.ahead, d.selB + o - d.now);
            if (b <= a) continue;
            floorQuad(X(roadL), X(roadR), a, b, U32(pal.select, 0.6f));
            if (rounds.loop && (o > 0 || d.selA > d.now)) {
                double t = d.selA + o - d.now;
                if (t > past && t < d.ahead) dl->AddLine(at(X(roadL), 0, t), at(X(roadR), 0, t), U32(pal.accent, 0.8f), 2.5f * k * proj(0, 0, t).scale);
            }
        }
    }

    // Where the hand sits, lit along the floor: it steps sideways where
    // the hand has to move.
    for (const Span& sp : spans) {
        float l = std::max(neckL, X(float(sp.p->fret - 1))), r = std::min(neckR, X(float(sp.p->fret - 1 + sp.p->span)));
        if (r <= l) continue;
        const int seg = 6;
        for (int i = 0; i < seg; i++) {
            double a = sp.a + (sp.b - sp.a) * i / seg, b = sp.a + (sp.b - sp.a) * (i + 1) / seg;
            float fade = 1 - float(std::max(0.0, a) / d.ahead) * 0.8f;
            floorQuad(l, r, a, b, U32(pal.accent, (light ? 0.15f : 0.14f) * fade));
            ImU32 side = U32(pal.accent, 0.55f * fade);
            float th = std::max(1.0f, 1.8f * k * proj(0, 0, a).scale);
            dl->AddLine(at(l, 0, a), at(l, 0, b), side, th);
            dl->AddLine(at(r, 0, a), at(r, 0, b), side, th);
        }
        if (sp.moved && sp.a > 0) dl->AddLine(at(l, 0, sp.a), at(r, 0, sp.a), U32(pal.accent, 0.8f), std::max(1.5f, 3 * k * proj(0, 0, sp.a).scale));
    }

    // A lane to each fret: the wires run away along the floor, plainer
    // beside the road, the nut heavier.
    for (int w = 0; w <= lastWire; w++) {
        float x = X(float(w));
        if (x < xMin || x > xMax) continue;
        bool road = float(w) >= roadL && float(w) <= roadR;
        const int seg = 8;
        for (int i = 0; i < seg; i++) {
            double a = past + (d.ahead - past) * i / seg, b = past + (d.ahead - past) * (i + 1) / seg;
            float fade = 1 - float(std::max(0.0, a) / d.ahead);
            float alpha = road ? (w == 0 ? 0.9f : 0.5f) * fade + 0.05f : 0.3f * fade;
            dl->AddLine(at(x, 0, a), at(x, 0, b), U32(pal.staff, alpha), (w == 0 ? 3.0f : 1.2f) * k * std::sqrt(proj(0, 0, a).scale));
        }
    }

    // Fret numbers along a row of the floor, small: the frets with dots
    // on the neck, or all of a hand position's.
    auto floorNumbers = [&](double t, double sec, bool hand) {
        if (t < 0.1 * d.ahead || t > d.ahead) return;
        for (int f = std::max(1, int(std::ceil(roadL + 0.5f))); f <= int(std::floor(roadR + 0.5f)); f++) {
            bool in = inHand(sec, f);
            if (hand ? !in : !inlay(f)) continue;
            Camera::Point p = proj(X(float(f) - 0.5f), 0, t);
            float fs = std::min(32 * k * p.scale, 16 * k);
            if (fs < 9 * k) continue;
            char buf[16];
            std::snprintf(buf, sizeof buf, "%d", f);
            float fade = fadeOf(t);
            ImU32 col = in ? U32(Mixed(pal.accent, pal.text, 0.35f), 0.35f + 0.65f * fade) : U32(Mixed(pal.muted, pal.accent, 0.3f), 0.3f + 0.6f * fade);
            centred(digits(fs), fs, ImVec2(p.x, p.y - fs * 0.62f), col, buf);
        }
    };

    // Bar and beat lines across the road, bar numbers and sections beside
    // them, chord names over the strings' height; beat lines through a
    // rest between a loop's rounds too.
    for (double t : RestBeats(d)) {
        Camera::Point l = proj(X(roadL), 0, t), r = proj(X(roadR), 0, t);
        dl->AddLine(ImVec2(l.x, l.y), ImVec2(r.x, r.y), U32(pal.staff, 0.35f * (1 - float(t / d.ahead))), std::max(1.0f, 1.0f * k * proj(0, 0, t).scale));
    }
    for (double o : rounds.offsets) {
        double lo = d.now - o + past, hi = d.now - o + d.ahead;
        auto it = std::lower_bound(hw.lines.begin(), hw.lines.end(), lo, [](const HighwayLine& l, double v) { return l.sec < v; });
        for (; it != hw.lines.end() && it->sec <= hi; ++it) {
            if (!rounds.Has(it->sec)) continue;
            double t = it->sec + o - d.now;
            Camera::Point l = proj(X(roadL), 0, t), r = proj(X(roadR), 0, t);
            float sc = proj(0, 0, t).scale, fade = 1 - float(std::max(0.0, t) / d.ahead);
            if (it->barStart) {
                dl->AddLine(ImVec2(l.x, l.y), ImVec2(r.x, r.y), U32(pal.staff, 0.9f * fade + 0.1f), std::max(1.0f, 2.2f * k * sc));
                float fs = std::max(12 * k, 15 * k * l.scale);
                char buf[16];
                std::snprintf(buf, sizeof buf, "%d", it->bar + 1);
                ImVec2 ts = lf->CalcTextSizeA(fs, 1e9f, 0, buf);
                // Once it's come behind the wall its number is in the strings' way.
                if (t > 0.1 * d.ahead) dl->AddText(lf, fs, ImVec2(l.x - ts.x - 10 * k * std::max(0.5f, l.scale), l.y - ts.y / 2), U32(pal.muted, 0.35f + 0.65f * fade), buf);
                if (!it->section.empty() && t > 0.1 * d.ahead) {
                    float ss = std::max(12 * k, 16 * k * r.scale);
                    ImVec2 ss2 = lf->CalcTextSizeA(ss, 1e9f, 0, it->section.c_str());
                    sectionLabel(dl, lf, ss, ImVec2(r.x + 12 * k * r.scale, r.y - ss2.y - 1 * k), it->section, pal.accent, 0.35f + 0.65f * fade);
                }
                floorNumbers(t, it->sec, false);
            } else {
                dl->AddLine(ImVec2(l.x, l.y), ImVec2(r.x, r.y), U32(pal.staff, 0.35f * fade), std::max(1.0f, 1.0f * k * sc));
            }
        }
        auto ct = std::lower_bound(hw.chords.begin(), hw.chords.end(), lo, [](const HighwayChord& c, double v) { return c.sec < v; });
        for (; ct != hw.chords.end() && ct->sec <= hi; ++ct) {
            if (!rounds.Has(ct->sec)) continue;
            double t = ct->sec + o - d.now;
            if (t < 0) continue;
            Camera::Point p = proj(X(roadL), stackH * 1.05f, t);
            float fs = 17 * k * std::max(0.6f, p.scale);
            ImVec2 ts = lf->CalcTextSizeA(fs, 1e9f, 0, ct->name.c_str());
            dl->AddText(lf, fs, ImVec2(p.x - ts.x - 44 * k * std::max(0.6f, p.scale), p.y - ts.y / 2), U32(pal.text, 1 - float(t / d.ahead)), ct->name.c_str());
        }
    }
    // Where the hand moves, its new frets are named on the floor.
    for (const Span& sp : spans)
        if (sp.moved && sp.a > 0) floorNumbers(sp.a, sp.p->sec, true);

    // The chords coming: the notes struck together, and the box round
    // them in the world. Three notes or more fill the strings' height;
    // two are framed where they are.
    struct Chord {
        double t;
        float x0, x1, y0, y1;
        bool again;  // the same as the one before
    };
    std::vector<Chord> chords;
    for (size_t i = 0; i < items.size();) {
        size_t j = i;
        Chord c{items[i].t, 1e9f, -1e9f, 1e9f, -1e9f, true};
        int count = 0;
        for (; j < items.size() && std::fabs(items[j].t - c.t) < 1e-4; j++) {
            const Gem& g = *items[j].g;
            if (g.grace) continue;
            float x = xOf(g), y = heightOf(g.string), half = baseW(g) / 2;
            c.x0 = std::min(c.x0, x - half);
            c.x1 = std::max(c.x1, x + half);
            c.y0 = std::min(c.y0, y - baseH / 2);
            c.y1 = std::max(c.y1, y + baseH / 2);
            c.again = c.again && g.repeat;
            count++;
        }
        if (count > 1 && c.t > 0 && c.t <= d.ahead) {
            const float pad = 5 * k;
            c.x0 -= pad;
            c.x1 += pad;
            c.y0 = count > 2 ? 0 : c.y0 - pad;
            c.y1 = count > 2 ? stackH : c.y1 + pad;
            chords.push_back(c);
        }
        i = j;
    }

    // A stem from each coming note down to its fret on the floor, and a
    // pad there: the floor is where to read which fret it is. A chord has
    // one pad under its box instead.
    for (const Chord& c : chords) {
        double thick = (c.again ? 0.002 : 0.004) * d.ahead;
        floorQuad(c.x0, c.x1, c.t - thick, c.t + thick, U32(pal.ink, (c.again ? 0.2f : 0.32f) * (1 - float(c.t / d.ahead) * 0.85f)));
    }
    for (const auto& it : items) {
        const Gem& g = *it.g;
        if (it.t <= 0 || it.t > d.ahead || g.fret == 0 || g.chord) continue;
        Camera::Point q = place(g, it.t);
        // They go as the note comes over the wall, where its frame takes over.
        float fade = fadeOf(it.t) * std::clamp(float(it.t / d.ahead) * 25 - 0.5f, 0.0f, 1.0f);
        ImVec4 c = LaneColour(g.string, n, d.theme);
        float mid = X(float(g.fret) - 0.5f), half = (g.repeat ? 0.2f : 0.36f) * fretW;
        if (!g.repeat) dl->AddLine(ImVec2(q.x, q.y), at(mid, 0, it.t), U32(c, 0.3f * fade), std::max(1.0f, 1.5f * k * q.scale));
        double thick = 0.004 * d.ahead;
        floorQuad(mid - half, mid + half, it.t - thick, it.t + thick, U32(c, (light ? 0.6f : 0.5f) * fade));
    }

    // The wall: the fretboard behind the strings, dimming the floor that
    // shows through it. It's a dark wood (a pale one on light paper), a
    // little warm beside the cool ground, lit from above, with a faint
    // grain along it.
    {
        const bool oled = d.theme == Theme::Oled;
        const ImVec4 wood = light ? ColourOf(0xE3CFA8) : ColourOf(0x5A3D30);
        ImVec4 board = light ? Mixed(Mixed(pal.card, black, 0.08f), wood, 0.3f) : Mixed(Mixed(pal.paper, white, oled ? 0.03f : 0.02f), wood, oled ? 0.16f : 0.26f);
        ImVec2 a = at(neckL, 0, 0), b = at(neckR, 0, 0), c = at(neckR, stackH, 0), e = at(neckL, stackH, 0);
        // Its shadow on the floor in front of it.
        if (!oled) fx::QuadGradient(dl, a, b, at(neckR, -frontRoom * 0.4f, 0), at(neckL, -frontRoom * 0.4f, 0), IM_COL32(0, 0, 0, light ? 26 : 70), IM_COL32(0, 0, 0, 0));
        const float ba = light ? 0.78f : 0.84f;
        fx::QuadGradient(dl, e, c, b, a, U32(Mixed(board, white, light ? 0.35f : 0.05f), ba), U32(Mixed(board, black, light ? 0.03f : 0.22f), ba));
        for (int i = 0; i < 7; i++) {
            float y = stackH * (0.08f + 0.14f * float(i) + 0.05f * float((i * 5) % 3));
            dl->AddLine(at(neckL, y, 0), at(neckR, y, 0), U32(i % 2 && !light ? white : black, light ? 0.025f : i % 2 ? 0.025f : 0.1f), (1 + float(i % 3)) * k);
        }
        // Its edges: light catches the top one.
        dl->AddLine(a, b, U32(Mixed(pal.staff, black, 0.3f), 0.8f), 1.5f * k);
        dl->AddLine(e, c, U32(Mixed(pal.staff, pal.text, 0.25f), 0.8f), 1.5f * k);
        // Dots at the usual frets, two at the octave: pale, with a little
        // light on their upper side.
        const ImVec4 pearl = light ? Mixed(pal.card, pal.muted, 0.75f) : Mixed(board, pal.text, 0.34f);
        for (int f = 1; f <= lastWire; f++) {
            float x = X(float(f) - 0.5f);
            if (!inlay(f) || x < xMin || x > xMax) continue;
            bool two = f % 12 == 0;
            for (int i = 0; i < (two ? 2 : 1); i++) {
                Camera::Point p = proj(x, stackH * (two ? (i ? 0.75f : 0.25f) : 0.5f), 0);
                float r = std::min(gap * 0.3f, fretW * 0.11f) * p.scale;
                dl->AddCircleFilled(ImVec2(p.x, p.y), r, U32(pearl, light ? 0.55f : 0.8f), 20);
                dl->AddCircleFilled(ImVec2(p.x - r * 0.22f, p.y - r * 0.26f), r * 0.55f, U32(Mixed(pearl, white, 0.5f), light ? 0.45f : 0.3f), 14);
            }
        }
        // Fret wires stand as posts of metal, a shadow to one side and a
        // glint down the other; the hand's own brighter, the nut heavy and
        // pale as bone.
        ImVec4 post = light ? Mixed(pal.staff, black, 0.15f) : Mixed(pal.staff, white, 0.18f);
        for (int w = 0; w <= lastWire; w++) {
            float x = X(float(w));
            if (x < xMin || x > xMax) continue;
            Camera::Point p0 = proj(x, 0, 0), p1 = proj(x, stackH, 0);
            bool hand = handHi >= handLo && w >= handLo - 1 && w <= handHi;
            ImVec4 c = w == 0 ? Mixed(post, ColourOf(0xE6DCC6), light ? 0.25f : 0.5f) : hand ? Mixed(post, pal.text, 0.55f) : post;
            float th = (w == 0 ? 6.5f : hand ? 3.4f : 2.8f) * k * p0.scale;
            dl->AddLine(ImVec2(p0.x + th * 0.7f, p0.y), ImVec2(p1.x + th * 0.7f, p1.y), IM_COL32(0, 0, 0, light ? 22 : 90), th);
            dl->AddLine(ImVec2(p0.x, p0.y), ImVec2(p1.x, p1.y), U32(c, hand || w == 0 ? 1.0f : 0.85f), th);
            // On light paper the wires are dark, and a glint would only grey them.
            if (!light) dl->AddLine(ImVec2(p0.x - th * 0.22f, p0.y), ImVec2(p1.x - th * 0.22f, p1.y), U32(Mixed(c, white, 0.6f), hand || w == 0 ? 0.75f : 0.45f), std::max(1.0f, th * 0.3f));
        }
    }

    // The strings, bright and thick, the low ones thicker: a soft glow
    // under each, more of it while it sounds, and a flare of light just
    // as it's struck.
    const std::vector<float> flash = flashes(items, n);
    {
        for (int s = 1; s <= n; s++) {
            ImVec4 c = LaneColour(s, n, d.theme);
            ImVec2 a = at(xMin, heightOf(s), 0), b = at(xMax, heightOf(s), 0);
            bool on = sounding[size_t(s)] != nullptr;
            float th = (2.0f + 0.5f * float(n - s) * 6 / float(std::max(6, n))) * k;
            const float glow = light ? 0.55f : 1;  // on white a glow soon looks like a smear
            const float f = flash[size_t(s)];
            // Its shadow on the board, a little below it.
            dl->AddLine(ImVec2(a.x, a.y + th * 1.5f + 1.5f * k), ImVec2(b.x, b.y + th * 1.5f + 1.5f * k), IM_COL32(0, 0, 0, light ? 28 : 100), th);
            if (f > 0.02f) dl->AddLine(a, b, U32(c, 0.16f * f * glow), th * (6 + 5 * f));
            dl->AddLine(a, b, U32(c, (on ? 0.2f : 0.09f) * glow), th * 4.5f);
            dl->AddLine(a, b, U32(c, (on ? 0.34f : 0.2f) * glow), th * 2.2f);
            dl->AddLine(a, b, U32(on ? Mixed(c, light ? black : white, 0.15f + 0.3f * f) : c, on ? 1.0f : 0.9f), th);
            if (!light) dl->AddLine(a, b, U32(Mixed(c, white, 0.6f), on ? 0.8f : 0.45f), std::max(1.0f, th * 0.3f));
            // Its name at the panel's left edge, on a patch of paper.
            const std::string nm = stringName(hw, s);
            const char* name = nm.c_str();
            ImVec2 ts = lf->CalcTextSizeA(15 * k, 1e9f, 0, name);
            float x = pos.x + 12 * k, y = a.y + (b.y - a.y) * (x + ts.x / 2 - a.x) / std::max(1.0f, b.x - a.x);
            dl->AddRectFilled(ImVec2(pos.x, y - ts.y / 2 - 1 * k), ImVec2(x + ts.x + 6 * k, y + ts.y / 2 + 1 * k), U32(pal.paper, 0.9f));
            dl->AddText(lf, 15 * k, ImVec2(x, y - ts.y / 2), U32(c), name);
        }
    }

    // Where the next notes land: a hollow frame on the string at the
    // fret, brighter as its note comes near.
    {
        const double reach = 0.4 * d.ahead;
        std::vector<std::pair<int, int>> framed;  // string and fret, each once
        for (size_t i = items.size(); i-- > 0;) {  // the nearest first
            const Item& it = items[i];
            const Gem& g = *it.g;
            if (it.t <= 0 || it.t > reach || g.grace) continue;
            std::pair<int, int> key(g.string, g.fret);
            if (std::find(framed.begin(), framed.end(), key) != framed.end()) continue;
            framed.push_back(key);
            ImVec4 c = LaneColour(g.string, n, d.theme);
            Camera::Point p = proj(xOf(g), heightOf(g.string), 0);
            float nearness = 1 - float(it.t / reach);
            lineQ(dl, quad(xOf(g), heightOf(g.string), 0, baseW(g) / 2, baseH / 2, p.scale, 3 * k), U32(c, 0.15f + 0.8f * nearness * nearness),
                  (1.5f + 1.5f * nearness) * k);
            // A palm-muted note's frame has its jaws already.
            if (g.palmMute)
                for (float side : {-1.0f, 1.0f})
                    fillQ(dl, quad(xOf(g) + side * railOf(g), heightOf(g.string), 0, jawW, baseH / 2, p.scale, 3 * k), U32(c, 0.15f + 0.8f * nearness * nearness));
        }
    }

    // Palm mutes: two rails in the string's colour run back from a muted
    // note, either side of it at its string's height, to the next muted
    // note or to where the mute lets go, where they close.
    for (const Mute& m : mutesOf(items, d.now, 0, d.ahead, rounds.loop ? rounds.b : 1e18)) {
        const Gem& g = *m.g;
        ImVec4 c = LaneColour(g.string, n, d.theme);
        float x = xOf(g), y = heightOf(g.string), off = railOf(g);
        Camera::Point la = proj(x - off, y, m.a), lb = proj(x - off, y, m.b), ra = proj(x + off, y, m.a), rb = proj(x + off, y, m.b);
        const float fa = 1 - 0.6f * float(m.a / d.ahead), fb = 1 - 0.6f * float(m.b / d.ahead);
        ImU32 near = U32(c, 0.85f * fa), far = U32(c, 0.85f * fb);
        float wa = std::max(0.8f, jawW * 0.7f * la.scale), wb = std::max(0.8f, jawW * 0.7f * lb.scale);
        // Between them a band of the string's colour, faint, so the stretch
        // reads as one thing even where its rails are a pixel wide; fainter
        // still for a chord's, which lie one over another, and an open
        // string's, which is as wide as the hand.
        const float band = g.chord || g.fret == 0 ? 0.06f : 0.15f;
        fx::QuadGradient(dl, ImVec2(lb.x, lb.y), ImVec2(rb.x, rb.y), ImVec2(ra.x, ra.y), ImVec2(la.x, la.y), U32(c, band * fb), U32(c, band * fa));
        fx::QuadGradient(dl, ImVec2(lb.x - wb, lb.y), ImVec2(lb.x + wb, lb.y), ImVec2(la.x + wa, la.y), ImVec2(la.x - wa, la.y), far, near);
        fx::QuadGradient(dl, ImVec2(rb.x - wb, rb.y), ImVec2(rb.x + wb, rb.y), ImVec2(ra.x + wa, ra.y), ImVec2(ra.x - wa, ra.y), far, near);
        if (m.closed) dl->AddLine(ImVec2(lb.x, lb.y), ImVec2(rb.x, rb.y), far, std::max(1.0f, 2 * wb));
    }

    // Sustains first, under every gem: a ribbon at the string's height
    // (none for a palm-muted note, which doesn't ring).
    for (const auto& it : items) {
        const Gem& g = *it.g;
        if (it.end - it.t < 0.22 || g.dead || g.grace || g.palmMute) continue;
        // A chord strummed again soon needn't be tied to its last strum
        // by six more lines.
        if (g.repeat && g.chord && it.end - it.t < 0.6) continue;
        double a = std::max(0.0, it.t), b = std::min(d.ahead, it.end);
        if (b <= a) continue;
        ImVec4 c = LaneColour(g.string, n, d.theme);
        float tail = baseH * 0.3f;
        float alpha = g.ghost ? 0.25f : 0.5f;
        if (!g.vibrato) {
            // Lying along the string, as wide as a part of the gem: it
            // runs away up the screen, so its width is across it (at
            // least a pixel and a half, or far off it breaks into dashes).
            auto edges = [&](double t, ImVec2& l, ImVec2& r) {
                Camera::Point pl = proj(xOf(g) - tail * 0.7f, heightOf(g.string), t), pr = proj(xOf(g) + tail * 0.7f, heightOf(g.string), t);
                const float cxp = (pl.x + pr.x) / 2, cyp = (pl.y + pr.y) / 2, hw = std::max(0.75f, (pr.x - pl.x) / 2);
                l = ImVec2(cxp - hw, cyp);
                r = ImVec2(cxp + hw, cyp);
            };
            ImVec2 la, ra, lb, rb;
            edges(a, la, ra);
            edges(b, lb, rb);
            dl->AddQuadFilled(la, ra, rb, lb, U32(c, alpha));
        } else {
            const Camera::Point pa = place(g, a);
            // Vibrato: the tail wobbles.
            std::vector<ImVec2> pts;
            int steps = std::max(4, int((b - a) / 0.03));
            for (int i = 0; i <= steps; i++) {
                double t = a + (b - a) * i / steps;
                Camera::Point q = place(g, t);
                pts.push_back(ImVec2(q.x, q.y + std::sin(float((t + d.now) * 6.2831853 * 6)) * tail * 1.1f * q.scale));
            }
            dl->AddPolyline(pts.data(), int(pts.size()), U32(c, alpha + 0.2f), 0, std::max(1.5f, tail * 0.9f * pa.scale));
        }
    }

    // Notes joined without picking: a wire from the one before on the
    // string, so a legato run reads as a chain.
    for (const auto& it : items) {
        const Gem& g = *it.g;
        if (g.from < 0 || it.t <= 0 || it.t > d.ahead) continue;
        const Gem& f = hw.gems[size_t(g.from)];
        if (!rounds.Has(f.sec)) continue;
        double tf = std::max(0.0, f.sec + it.o - d.now);
        if (tf >= it.t) continue;
        Camera::Point pa = place(f, tf), pb = place(g, it.t);
        float fade = 1 - float(it.t / d.ahead) * 0.6f;
        dl->AddLine(ImVec2(pa.x, pa.y), ImVec2(pb.x, pb.y), U32(Mixed(LaneColour(g.string, n, d.theme), pal.text, 0.3f), 0.85f * fade),
                    std::max(1.5f, 3.5f * k * pb.scale));
    }

    // Chords: a box round the notes struck together, standing on the
    // floor as tall as the strings; two notes get only a frame. The same
    // chord again is just its outline.
    for (const Chord& c : chords) {
        float sc = proj((c.x0 + c.x1) / 2, 0, c.t).scale;
        float fade = 1 - float(c.t / d.ahead) * 0.85f;
        ImVec2 q[4] = {at(c.x0, c.y0, c.t), at(c.x1, c.y0, c.t), at(c.x1, c.y1, c.t), at(c.x0, c.y1, c.t)};
        // Chords come one behind another, so only the nearest few get
        // much of a fill.
        float fill = 0.07f * (c.t < d.ahead * 0.3 ? 1.0f : 0.35f);
        if (!c.again) dl->AddQuadFilled(q[0], q[1], q[2], q[3], U32(pal.ink, fill * fade));
        if (c.y0 > 0 && !c.again) {  // a frame's corners stand on the floor
            ImU32 leg = U32(pal.ink, 0.25f * fade);
            dl->AddLine(q[0], at(c.x0, 0, c.t), leg, std::max(1.0f, 1.2f * k * sc));
            dl->AddLine(q[1], at(c.x1, 0, c.t), leg, std::max(1.0f, 1.2f * k * sc));
        }
        dl->AddPolyline(q, 4, U32(pal.ink, (c.again ? 0.25f : 0.45f) * fade), ImDrawFlags_Closed, std::max(1.0f, 1.3f * k * sc));
    }

    std::vector<Label> labels;
    // room is the space up to the next gem on the string: crowded gems
    // get flatter rather than piling up, down to slivers far off.
    // flare is how fresh its strike is (1 just struck, fading to 0).
    auto gem = [&](const Gem& g, double t, float x, float y, float sc, float alpha, bool lit, float room, float flare = 0) {
        ImVec4 c = LaneColour(g.string, n, d.theme);
        bool plain = g.repeat && !lit;  // no number: it's the one before again
        float gw = baseW(g) * sc, gh = baseH * (g.grace ? 0.75f : plain ? 0.5f : 1.0f) * sc;
        gh = std::max(std::min(gh, room * 0.84f), std::min(gh, 2.5f * k));
        if (plain) gw *= 0.8f;
        ImVec2 a(x - gw / 2, y - gh / 2), b(x + gw / 2, y + gh / 2);
        // Its shape in the world, at its place on the highway.
        const float ws = std::max(0.05f, sc), wx = xOf(g), wy = heightOf(g.string);
        auto shape = [&](float grow = 0, float top = 1) { return quad(wx, wy, t, gw / ws / 2, gh / ws / 2, ws, grow, top); };
        bool open = g.fret == 0 && !g.dead;
        ImVec4 fill = g.dead ? Mixed(pal.muted, ImVec4(0.5f, 0.5f, 0.5f, 1), 0.3f) : c;
        if (g.ghost) alpha *= 0.55f;
        if (lit) {  // struck: it glows on its string, and a ring of light spreads from it; a muted note much less
            const float f = flare, m = g.palmMute ? 0.5f : 1.0f;
            if (!g.palmMute) fillQ(dl, shape(16 * k), U32(c, 0.07f * alpha));
            fillQ(dl, shape(10 * k), U32(c, 0.14f * m * alpha));
            fillQ(dl, shape(5 * k), U32(c, 0.28f * m * alpha));
            if (f > 0.03f && !g.palmMute) lineQ(dl, shape((6 + 22 * (1 - f)) * k), U32(Mixed(c, light ? black : white, 0.3f), 0.8f * f * alpha), std::max(1.0f, 2.5f * k * f));
        }
        Quad body = shape();
        GemLook look;
        look.fill = fill;
        look.hollow = light ? pal.card : dark;
        look.alpha = alpha;
        look.h = gh;
        look.line = std::clamp(3 * k * sc, 1.0f, std::max(1.0f, gh * 0.3f));
        look.open = open;
        look.plain = plain;
        look.picked = !g.legato;
        look.mute = g.palmMute;
        look.pop = flare * (g.palmMute ? kMuteLight : 1.0f);
        gemBody(dl, body, look, k);
        if (!open) {
            // A rim, so gems one behind another keep their edges.
            if (gh > 8 * k) lineQ(dl, body, U32(Mixed(fill, light ? black : white, light ? 0.25f : 0.3f), alpha), std::max(1.0f, 1.2f * k * std::min(1.0f, sc)));
            // Tapped notes are ringed inside: they're the other hand's.
            if (g.tap && gh > 6 * k) tapRim(dl, body, fill, light, alpha, k, std::min(1.0f, sc));
        }
        // Palm muted: a jaw either side of it, where its rails run.
        float jaw = 0;
        if (g.palmMute && !g.grace) {
            jaw = (railOf(g) + jawW) * sc - gw / 2;
            for (float side : {-1.0f, 1.0f})
                fillQ(dl, quad(wx + side * railOf(g), wy, t, jawW, gh / ws / 2, ws), U32(Mixed(c, white, 0.5f * look.pop), alpha));
        }
        float fs = gh * (label(g, d).size() > 2 ? 0.78f : 0.92f);
        float textW = open ? std::min(gw, gh * 2.4f) : gw;
        if (fs >= 9 * k && !plain) {
            ImVec2 ts = ff->CalcTextSizeA(fs, 1e9f, 0, label(g, d).c_str());
            if (ts.x > textW * 0.92f) fs *= textW * 0.92f / ts.x;
            textOnQ(dl, digits(fs), fs, a, b, body, open ? U32(c, alpha) : U32(dark, alpha), label(g, d).c_str());
        }
        ImU32 lc = U32(Mixed(c, pal.text, 0.45f), alpha);
        // How it's reached, to its left, or on the side its wire doesn't
        // come in from.
        float right = b.x + std::max(0.0f, jaw);
        if (!g.mark.empty() && gh >= 12 * k) {
            float ms = std::clamp(gh * 0.62f, 12 * k, 22 * k);
            ImVec2 ts = lf->CalcTextSizeA(ms, 1e9f, 0, g.mark.c_str());
            bool after = g.from >= 0 && hw.gems[size_t(g.from)].fret > 0 && hw.gems[size_t(g.from)].fret < g.fret;
            float mx = after ? b.x + 3 * k * sc : a.x - ts.x - 3 * k * sc;
            if (after) right = mx + ts.x;
            labels.push_back({t, ImVec2(mx, y - ts.y / 2), ts, ms, lc, &g.mark});
        }
        // What's done with it, to its right, clear of the strings either side.
        if (!g.detail.empty() && sc > 0.4f) {
            float ls = std::max(12 * k, 15 * k * sc);
            ImVec2 ts = lf->CalcTextSizeA(ls, 1e9f, 0, g.detail.c_str());
            labels.push_back({t, ImVec2(right + 4 * k * sc, y - ts.y / 2), ts, ls, lc, &g.detail});
        }
    };

    // What's sounding sits on its string, under the notes arriving,
    // unless the next to arrive is the same note again with no number
    // of its own: then it stays on top, so the fret is always in sight.
    std::vector<bool> sameNext(size_t(n + 1), false);
    for (const auto& it : items)
        if (it.t > 0) sameNext[size_t(it.g->string)] = it.g->repeat;  // the nearest is the last seen
    auto struck = [&](bool onTop) {
        for (const auto& it : items) {
            const Gem& g = *it.g;
            if (it.t > 0 || sounding[size_t(g.string)] != &g || sameNext[size_t(g.string)] != onTop) continue;
            Camera::Point q = place(g, 0);
            gem(g, 0, q.x, q.y, q.scale, 1, true, 1e9f, flashOf(-it.t));
        }
    };
    struck(false);
    // The gem drawn last on each string, which is the next one struck
    // after the one being drawn.
    struct Drawn {
        float x = 0, y = 1e9f, w = 0;
    };
    std::vector<Drawn> above(size_t(n + 1));
    for (const auto& it : items) {
        const Gem& g = *it.g;
        if (it.t > d.ahead || it.t <= 0) continue;
        float alpha = std::min(1.0f, float((d.ahead - it.t) / (d.ahead * 0.15)));  // fade in at the far end
        Camera::Point q = place(g, it.t);
        float gw = baseW(g) * q.scale;
        Drawn& prev = above[size_t(g.string)];
        bool overlaps = prev.y < 1e8f && std::fabs(q.x - prev.x) < (gw + prev.w) / 2;
        float room = overlaps && !g.grace ? q.y - prev.y : 1e9f;
        if (!g.grace) prev = {q.x, q.y, gw};
        gem(g, it.t, q.x, q.y, q.scale, std::clamp(alpha, 0.0f, 1.0f), false, room);
    }
    struck(true);

    drawLabels(dl, labels, lf, k);

    // Fret numbers along the front, on the floor before the wall: the
    // hand's frets bright, the ones about to be played in the accent
    // colour, the rest quiet; beside the road only the frets with dots.
    {
        std::vector<bool> soon(64, false);
        for (const auto& it : items)
            if (it.t >= -0.05 && it.t < d.ahead * 0.35 && it.g->fret > 0 && it.g->fret < 64) soon[size_t(it.g->fret)] = true;
        for (int f = 1; f <= lastWire && f < 64; f++) {
            float x = X(float(f) - 0.5f);
            if (x < xMin || x > xMax) continue;
            bool road = float(f) - 0.5f >= fretLo - 0.01f && float(f) - 0.5f <= fretHi + 0.01f;
            if (!road && !inlay(f)) continue;
            Camera::Point p = cam.Project(x, 0, zNum);
            bool hand = f >= handLo && f <= handHi;
            char buf[8];
            std::snprintf(buf, sizeof buf, "%d", f);
            float fs = numSize * (hand || soon[size_t(f)] ? 1.0f : 0.8f);
            ImU32 col = soon[size_t(f)] ? U32(pal.accent) : hand ? U32(pal.text) : inlay(f) ? U32(pal.muted, road ? 0.95f : 0.6f) : U32(pal.muted, 0.6f);
            centred(digits(fs), fs, ImVec2(p.x, p.y), col, buf);
        }
    }

    if (!coming && !rounds.loop) drawNextNote(dl, d, lf, at(0, 0, d.ahead * 0.3), U32(pal.paper, 0.85f));
}

}  // namespace

void DrawHighway(ImDrawList* dl, ImVec2 pos, ImVec2 size, const HighwayDraw& d) {
    const Palette& pal = PaletteOf(d.theme);
    const float k = d.k;
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), U32(pal.paper));
    if (!d.hw || d.hw->strings == 0) {
        const char* msg = "No highway for drums: pick a stringed track (Tab)";
        ImVec2 ts = ImGui::CalcTextSize(msg);
        dl->AddText(ImVec2(pos.x + (size.x - ts.x) / 2, pos.y + (size.y - ts.y) / 2), U32(pal.muted), msg);
        return;
    }
    ImFont* lf = d.label ? d.label : ImGui::GetFont();
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    if (d.scroll) drawScroll(dl, pos, size, d);
    else if (d.fretboard) drawFretboard(dl, pos, size, d);
    else drawLanes(dl, pos, size, d);
    if (!d.title.empty()) dl->AddText(lf, 15 * k, ImVec2(pos.x + 14 * k, pos.y + 10 * k), U32(pal.muted), d.title.c_str());
    dl->PopClipRect();
}

}  // namespace fw
