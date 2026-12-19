// Lyrics found online for a vocal track: looked for once when a tab with a
// vocal track but no words of its own opens, and searched for by hand
// from the Sing view's Lyrics button (to swap them, or put back the
// tab's own). The search is Shredline's own service, which asks LRCLIB.
#include "app.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <mutex>

#include "app_internal.h"
#include "imgui_internal.h"
#include "nlohmann/json.hpp"

namespace fw {

using json = nlohmann::json;

// A search's answer, filled in by whichever thread the fetch ends on.
struct LyricsReply {
    std::mutex mu;
    bool done = false;
    int status = 0;
    std::string body;
};

namespace {

std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += char(c);
        else out += '%', out += hex[c >> 4], out += hex[c & 15];
    }
    return out;
}

}  // namespace

// The artist and title to look for: the tab's own, or its file's name
// ("Artist - Title (ver 2 by …)").
void App::lyricsNames(std::string& artist, std::string& title) const {
    artist = Unbracketed(score_.artist);
    title = Unbracketed(score_.title);
    if (!artist.empty() && !title.empty()) return;
    std::string name = u8(fs::u8path(path_).stem());
    for (char& c : name)
        if (c == '_') c = ' ';
    const size_t dash = name.find(" - ");
    if (dash != std::string::npos) {
        if (artist.empty()) artist = Unbracketed(name.substr(0, dash));
        if (title.empty()) title = Unbracketed(name.substr(dash + 3));
    } else if (title.empty()) {
        title = Unbracketed(name);
    }
}

// The vocal track found lyrics would be for: the one on the highway if
// it's a voice; otherwise the lead voice (not backing vocals, a harmony
// or a delay), or any voice. For the search on opening, only if no voice
// has words of its own.
int App::lyricsTrackFor(bool needLyrics) const {
    const int n = int(score_.tracks.size());
    if (needLyrics)
        for (const Track& t : score_.tracks)
            if (IsVocal(t) && HasLyrics(t)) return -1;
    if (view_.highway && view_.highwayTrack >= 0 && view_.highwayTrack < n && IsVocal(score_.tracks[size_t(view_.highwayTrack)]))
        return view_.highwayTrack;
    int any = -1;
    for (int i = 0; i < n; i++) {
        const Track& t = score_.tracks[size_t(i)];
        if (!IsVocal(t)) continue;
        std::string name;
        for (char c : t.name) name += char(std::tolower(static_cast<unsigned char>(c)));
        const bool second = name.find("back") != std::string::npos || name.find("harmon") != std::string::npos ||
                            name.find("delay") != std::string::npos || name.find("choir") != std::string::npos;
        if (!second) return i;
        if (any < 0) any = i;
    }
    return any;
}

void App::lyricsOnOpen() {
    lyricsReply_.reset();
    lyricsResults_.clear();
    lyricsState_ = LyricsIdle;
    lyricsNames(lyricsArtist_, lyricsTitle_);
    if (view_.lyricsLooked || !view_.lyrics.Empty()) return;
    const int track = lyricsTrackFor(true);
    if (track < 0 || lyricsTitle_.empty()) return;
    lyricsTrack_ = track;
    lyricsSearch(true);
}

void App::lyricsSearch(bool automatic) {
    auto reply = std::make_shared<LyricsReply>();
    lyricsReply_ = reply;
    lyricsAuto_ = automatic;
    lyricsFile_ = path_;
    lyricsState_ = LyricsSearching;
    lyricsResults_.clear();
    const std::string url = plat_->Services() + "/api/lyrics/search?artist=" + urlEncode(lyricsArtist_) + "&title=" + urlEncode(lyricsTitle_);
    plat_->Fetch(url, [reply](int status, std::string body) {
        std::lock_guard<std::mutex> lock(reply->mu);
        reply->status = status;
        reply->body = std::move(body);
        reply->done = true;
    });
}

// lyricsPoll takes a search's answer when it's in: the list to pick from,
// or, for the search on opening, the best of it, used at once.
void App::lyricsPoll() {
    if (!lyricsReply_) return;
    int status;
    std::string body;
    {
        std::lock_guard<std::mutex> lock(lyricsReply_->mu);
        if (!lyricsReply_->done) return;
        status = lyricsReply_->status;
        body = std::move(lyricsReply_->body);
    }
    lyricsReply_.reset();
    if (lyricsFile_ != path_ || !loaded_) {
        lyricsState_ = LyricsIdle;  // a search for a file since closed
        return;
    }
    lyricsResults_.clear();
    if (status != 200) {
        lyricsState_ = status == 503 ? LyricsBusy : LyricsFailed;
        return;
    }
    try {
        json j = json::parse(body);
        if (j.is_array())
            for (const json& m : j) {
                if (!m.is_object()) continue;
                FoundLyrics f;
                f.id = m.value("id", 0LL);
                f.artist = m.value("artist", std::string());
                f.title = m.value("title", std::string());
                f.album = m.value("album", std::string());
                f.duration = m.value("duration", 0.0);
                f.instrumental = m.value("instrumental", false);
                f.plain = m.value("plain", std::string());
                f.synced = m.value("synced", std::string());
                if (f.Empty() && !f.instrumental) continue;
                // The same words on another album: once.
                bool again = false;
                for (const FoundLyrics& g : lyricsResults_) again |= g.plain == f.plain && g.synced == f.synced && g.instrumental == f.instrumental;
                if (!again) lyricsResults_.push_back(std::move(f));
            }
    } catch (const std::exception&) {
        lyricsState_ = LyricsFailed;
        return;
    }
    lyricsState_ = lyricsResults_.empty() ? LyricsNone : LyricsFound;
    if (!lyricsAuto_) return;
    // On opening: the best match, if it's the song looked for.
    view_.lyricsLooked = true;
    const int best = BestLyrics(lyricsResults_, lyricsArtist_, lyricsTitle_, seq_.length);
    if (best >= 0) {
        useLyrics(lyricsResults_[size_t(best)], lyricsTrack_);
        message("Found lyrics for " + score_.tracks[size_t(lyricsTrack_)].name + " online. To change them, " + (touch_ ? "tap" : "click") + " Lyrics on its highway.");
    }
    SaveSettings();
}

void App::useLyrics(const FoundLyrics& f, int track) {
    view_.lyrics = f;
    view_.lyrics.track = track;
    view_.lyricsLooked = true;
    lyricsVersion_++;
}

void App::lyricsWindow() {
    if (lyricsRequested_) {
        ImGui::OpenPopup("Find lyrics");
        lyricsRequested_ = false;
        lyricsTrack_ = lyricsTrackFor(false);
        if (lyricsState_ != LyricsSearching && lyricsResults_.empty() && !lyricsTitle_.empty()) lyricsSearch(false);
        lyricsAuto_ = false;
    }
    const float k = scale_;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    popupFade("Find lyrics");
    const float in = eased_[ImHashStr("Find lyrics")];
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x / 2, vp->Pos.y + vp->Size.y / 2 - 10 * (1 - in) * k), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(vp->Size.x - 16 * k, vp->Size.y - 16 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24 * k, 20 * k));
    if (!ImGui::BeginPopupModal("Find lyrics", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::PopStyleVar();
        popupClosed("Find lyrics");
        return;
    }
    ImGui::PopStyleVar();
    popupBegun("Find lyrics");
    const Palette& p = PaletteOf(state_.theme);
    const float width = std::min(520 * k, vp->Size.x - 16 * k - 48 * k - ImGui::GetStyle().ScrollbarSize);
    ImGui::PushFont(title_);
    ImGui::TextUnformatted("Find lyrics");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(width, 2 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6 * k, 7 * k));
    const bool haveTrack = lyricsTrack_ >= 0 && lyricsTrack_ < int(score_.tracks.size());
    auto note = [&](const std::string& text) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    };
    if (haveTrack)
        note("Lyrics from LRCLIB, fitted to the notes of " + score_.tracks[size_t(lyricsTrack_)].name +
             ". They're spread a syllable a note, so they can drift where the tab's notes and the words differ.");
    else
        note("This tab has no vocal track to put lyrics on.");

    // Artist and title, and Search.
    bool search = false;
    {
        const float searchW = ImGui::CalcTextSize("Search").x + 32 * k;
        const float fieldW = (width - searchW - 2 * ImGui::GetStyle().ItemSpacing.x) / 2;
        auto field = [&](const char* id, const char* hint, std::string& value) {
            char buf[256];
            std::snprintf(buf, sizeof buf, "%s", value.c_str());
            ImGui::SetNextItemWidth(fieldW);
            if (ImGui::InputTextWithHint(id, hint, buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue)) search = true;
            value = buf;
        };
        field("##lyart", "Artist", lyricsArtist_);
        ImGui::SameLine();
        field("##lytitle", "Song", lyricsTitle_);
        ImGui::SameLine();
        ImGui::BeginDisabled(lyricsTitle_.empty() || lyricsState_ == LyricsSearching);
        search |= ImGui::Button("Search", ImVec2(searchW, 0));
        ImGui::EndDisabled();
    }
    if (search && !lyricsTitle_.empty()) lyricsSearch(false);

    // What's in use now.
    const bool own = haveTrack && HasLyrics(score_.tracks[size_t(lyricsTrack_)]);
    const bool usingFound = haveTrack && !view_.lyrics.Empty() && view_.lyrics.track == lyricsTrack_;
    {
        std::string now = usingFound ? "In use: " + view_.lyrics.title + " by " + view_.lyrics.artist + " (found)"
                          : own      ? "In use: the tab's own lyrics"
                                     : "In use: none";
        ImGui::TextUnformatted(now.c_str());
        if (usingFound) {
            ImGui::SameLine();
            if (ImGui::SmallButton(own ? "Use the tab's own" : "Take them off")) {
                view_.lyrics = FoundLyrics();
                lyricsVersion_++;
                SaveSettings();
            }
        }
    }

    // The results: a row each, the one in use marked.
    const float rowH = ImGui::GetFontSize() * 2 + 14 * k;
    const float listH = std::min(rowH * 6, std::max(rowH * 2, vp->Size.y - 300 * k));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, p.frame);
    ImGui::BeginChild("##lyres", ImVec2(width, listH), ImGuiChildFlags_None);
    ImGui::PopStyleColor();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float fade = ImGui::GetStyle().Alpha;
    auto say = [&](const char* text) {
        ImGui::SetCursorPos(ImVec2(12 * k, 12 * k));
        ImGui::TextDisabled("%s", text);
    };
    switch (lyricsState_) {
    case LyricsSearching: say("Searching\xE2\x80\xA6"); break;
    case LyricsNone: say("Nothing found. Try the song's name as it was released."); break;
    case LyricsFailed: say("Couldn't reach the lyrics search. Are you online?"); break;
    case LyricsBusy: say("The lyrics search is busy. Try again in a minute."); break;
    default: break;
    }
    if (lyricsState_ == LyricsFound) {
        for (size_t i = 0; i < lyricsResults_.size(); i++) {
            const FoundLyrics& f = lyricsResults_[i];
            ImGui::PushID(int(i));
            ImVec2 a = ImGui::GetCursorScreenPos();
            const float rw = ImGui::GetContentRegionAvail().x;
            const bool chosen = usingFound && (view_.lyrics.id == f.id || (view_.lyrics.plain == f.plain && view_.lyrics.synced == f.synced));
            ImGui::BeginDisabled(!haveTrack || f.instrumental);
            const bool clicked = ImGui::InvisibleButton("##row", ImVec2(rw, rowH));
            ImGui::EndDisabled();
            const bool hover = ImGui::IsItemHovered();
            if (chosen) dl->AddRectFilled(a, ImVec2(a.x + rw, a.y + rowH), U32(p.accent, 0.18f * fade));
            else if (hover) dl->AddRectFilled(a, ImVec2(a.x + rw, a.y + rowH), U32(p.hover, 0.8f * fade));
            const float tx = a.x + 12 * k, ty = a.y + 6 * k;
            std::string head = f.title + "  \xC2\xB7  " + f.artist;
            dl->AddText(bold_, ImGui::GetFontSize(), ImVec2(tx, ty), U32(chosen ? p.accent : p.text, fade), head.c_str());
            std::string sub;
            if (!f.album.empty()) sub = f.album;
            if (f.duration > 0) {
                char d[16];
                std::snprintf(d, sizeof d, "%d:%02d", int(f.duration) / 60, int(f.duration) % 60);
                sub += (sub.empty() ? "" : "  \xC2\xB7  ") + std::string(d);
            }
            sub += (sub.empty() ? "" : "  \xC2\xB7  ") + std::string(f.instrumental ? "instrumental" : !f.synced.empty() ? "timed lines" : "words only");
            if (chosen) sub += "  \xC2\xB7  in use";
            dl->AddText(ImVec2(tx, ty + ImGui::GetFontSize() + 2 * k), U32(p.muted, fade), sub.c_str());
            // The first few lines, to tell versions apart.
            if (hover && !f.Empty()) {
                const auto lines = LyricLines(f);
                std::string first;
                for (size_t l = 0; l < lines.size() && l < 6; l++) first += lines[l] + "\n";
                if (lines.size() > 6) first += "\xE2\x80\xA6";
                ImGui::SetTooltip("%s", first.c_str());
            }
            if (clicked && haveTrack && !f.instrumental) {
                useLyrics(f, lyricsTrack_);
                SaveSettings();
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::TextDisabled("Lyrics from lrclib.net");

    ImGui::Dummy(ImVec2(0, 4 * k));
    const bool close = ImGui::Button("Close", ImVec2(100 * k, 0)) || (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput);
    ImGui::PopStyleVar();
    if (close) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    ImGui::PopStyleVar();
}

}  // namespace fw
