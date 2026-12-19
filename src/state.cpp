#include "state.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <type_traits>

#include "nlohmann/json.hpp"

namespace fw {

using nlohmann::json;
namespace fs = std::filesystem;

void State::Touch(const std::string& path) {
    recent.erase(std::remove(recent.begin(), recent.end(), path), recent.end());
    recent.insert(recent.begin(), path);
    if (recent.size() > 20) recent.resize(20);
    files[path].used = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    // Keep the newest 300 files' settings.
    if (files.size() > 300) {
        std::vector<std::pair<long long, std::string>> byUse;
        for (const auto& [k, v] : files) byUse.push_back({v.used, k});
        std::sort(byUse.begin(), byUse.end());
        for (size_t i = 0; i + 300 < byUse.size(); i++) files.erase(byUse[i].second);
    }
}

namespace {

// tidyDir is a folder's path without a separator on its end (but "/" and
// "C:\\" as they are), so the same folder isn't listed twice.
std::string tidyDir(std::string d) {
    while (d.size() > 1 && (d.back() == '/' || d.back() == '\\') && d[d.size() - 2] != ':') d.pop_back();
    return d;
}

// sameDir compares two tidied paths: letter case apart on Windows, where
// it doesn't count.
bool sameDir(const std::string& a, const std::string& b) {
#ifdef _WIN32
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
               auto fold = [](unsigned char c) { return c == '/' ? '\\' : char(std::tolower(c)); };
               return fold(x) == fold(y);
           });
#else
    return a == b;
#endif
}

}  // namespace

std::vector<std::string> State::Library(const std::vector<std::string>& usual) const { return libraryChosen ? libraryDirs : usual; }

bool State::AddLibraryDir(const std::string& dir, const std::vector<std::string>& usual) {
    const std::string d = tidyDir(dir);
    if (d.empty()) return false;
    std::vector<std::string> dirs = Library(usual);
    for (const auto& have : dirs)
        if (sameDir(tidyDir(have), d)) return false;
    dirs.push_back(d);
    libraryDirs = dirs;
    libraryChosen = true;
    return true;
}

bool State::RemoveLibraryDir(const std::string& dir, const std::vector<std::string>& usual) {
    const std::string d = tidyDir(dir);
    std::vector<std::string> dirs = Library(usual);
    auto it = std::find_if(dirs.begin(), dirs.end(), [&](const std::string& have) { return sameDir(tidyDir(have), d); });
    if (it == dirs.end()) return false;
    dirs.erase(it);
    libraryDirs = dirs;
    libraryChosen = true;
    return true;
}

namespace {

// val is j's key as a T, or def if it's missing or isn't a T: settings
// edited by hand, or written by another version, never stop the app.
template <class T>
T val(const json& j, const char* key, T def) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if constexpr (std::is_same_v<T, bool>) {
        if (!it->is_boolean()) return def;
    } else if constexpr (std::is_arithmetic_v<T>) {
        if (!it->is_number()) return def;
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (!it->is_string()) return def;
    }
    try {
        return it->get<T>();
    } catch (const std::exception&) {
        return def;
    }
}

State readState(const json& j);

}  // namespace

State LoadState(const std::string& path) {
    State s;
    std::ifstream in(fs::u8path(path));
    if (!in) return s;
    json j = json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return s;
    try {
        return readState(j);
    } catch (const std::exception&) {
        return s;  // something val can't guard against: start afresh rather than not at all
    }
}

namespace {

// readState reads settings written by any version: a key that's missing,
// or holds the wrong kind of value, keeps its default.
State readState(const json& j) {
    State s;
    s.version = val(j, "version", 0);  // 0: written before settings had a version
    s.theme = ThemeFromName(val(j, "theme", std::string("dark")).c_str());
    s.zoom = std::clamp(val(j, "zoom", 1.0f), kZoomMin, kZoomMax);
    s.zoomSet = j.is_object() && j.contains("zoom");
    s.metronome = val(j, "metronome", false);
    s.countIn = val(j, "countIn", false);
    s.mixerOpen = val(j, "mixerOpen", false);
    s.highwayStyle = HighwayStyle(std::clamp(val(j, "highwayStyle", val(j, "fretboard", false) ? 1 : 0), 0, kHighwayStyles - 1));
    s.highwayAhead = std::clamp(val(j, "highwayAhead", 2.0f), kAheadMin, kAheadMax);
    s.scrollSpeed = std::clamp(val(j, "scrollSpeed", 1.0f), kScrollSpeedMin, kScrollSpeedMax);
    s.highwayDepth = std::clamp(val(j, "highwayDepth", 4.0f), kDepthMin, kDepthMax);
    {
        // Once one setting for all three styles: it's where each starts.
        const bool all = val(j, "highwayFlip", false);
        const auto& flips = j.find("highwayFlips");
        for (int i = 0; i < kHighwayStyles; i++)
            s.highwayFlip[i] = flips != j.end() && flips->is_array() && size_t(i) < flips->size() && (*flips)[size_t(i)].is_boolean()
                                   ? (*flips)[size_t(i)].get<bool>()
                                   : all;
    }
    s.highwayNotes = val(j, "highwayNotes", false);
    s.drumsLeftHanded = val(j, "drumsLeftHanded", false);
    s.drumsSplitKick = val(j, "drumsSplitKick", false);
    s.drumsWidth = std::clamp(val(j, "drumsWidth", 1.0f), kDrumsWidthMin, kDrumsWidthMax);
    if (j.contains("colours") && j["colours"].is_object())
        for (const auto& [key, v] : j["colours"].items())
            if (v.is_string()) s.colours[key] = v.get<std::string>();
    s.pianoInverse = val(j, "pianoInverse", false);
    s.masterVolume = std::clamp(val(j, "masterVolume", 0.9f), 0.0f, 1.0f);
    s.soundfont = val(j, "soundfont", std::string("generaluser"));
    if (s.soundfont != "generaluser" && s.soundfont != "fluidr3" && s.soundfont != "sonivox") s.soundfont = "generaluser";
    s.audioDelay = std::clamp(val(j, "audioDelay", 0), kDelayMin, kDelayMax);
    if (j.contains("libraryDirs") && j["libraryDirs"].is_array()) {
        s.libraryChosen = true;
        for (const auto& d : j["libraryDirs"])
            if (d.is_string() && !d.get<std::string>().empty()) s.libraryDirs.push_back(d.get<std::string>());
    }
    if (j.contains("recent") && j["recent"].is_array())
        for (const auto& r : j["recent"])
            if (r.is_string()) s.recent.push_back(r.get<std::string>());
    s.songOpen = val(j, "songOpen", false);
    if (j.contains("window") && j["window"].is_object()) {
        const auto& w = j["window"];
        s.windowX = val(w, "x", -1);
        s.windowY = val(w, "y", -1);
        s.windowW = std::max(640, val(w, "w", 1400));
        s.windowH = std::max(420, val(w, "h", 900));
        s.maximised = val(w, "maximised", false);
    }
    if (j.contains("files") && j["files"].is_object()) {
        for (const auto& [path, f] : j["files"].items()) {
            if (!f.is_object()) continue;
            FileState fs_;
            if (f.contains("tracks") && f["tracks"].is_array())
                for (const auto& t : f["tracks"]) {
                    if (!t.is_object()) continue;
                    ViewTrack v;
                    v.track = val(t, "t", 0);
                    v.standard = val(t, "std", true);
                    v.tab = val(t, "tab", true);
                    fs_.tracks.push_back(v);
                }
            fs_.horizontal = val(f, "horizontal", false);
            fs_.highway = val(f, "highway", false);
            fs_.highwayPair = std::clamp(val(f, "highwayPair", 0), 0, 2);
            fs_.highwayTrack = std::max(-1, val(f, "highwayTrack", -1));
            if (f.contains("mix") && f["mix"].is_object())
                for (const auto& [k, m] : f["mix"].items()) {
                    if (!m.is_object()) continue;
                    Mix mix;
                    mix.volume = val(m, "v", 1.0f);
                    mix.pan = val(m, "p", -1.0f);
                    mix.mute = val(m, "m", false);
                    mix.solo = val(m, "s", false);
                    fs_.mix[std::atoi(k.c_str())] = mix;
                }
            fs_.speed = std::clamp(val(f, "speed", 1.0), kSpeedMin, kSpeedMax);
            fs_.hasLoop = val(f, "hasLoop", false);
            fs_.loopFrom = val(f, "loopFrom", 0);
            fs_.loopTo = val(f, "loopTo", 0);
            fs_.looping = val(f, "looping", false);
            if (f.contains("loops") && f["loops"].is_array())
                for (const auto& l : f["loops"]) {
                    if (!l.is_object() || int(fs_.loops.size()) >= kMaxLoops) continue;
                    SavedLoop loop;
                    loop.name = ClipLoopName(val(l, "name", std::string()));
                    loop.from = val(l, "from", 0);
                    loop.to = val(l, "to", 0);
                    if (loop.from >= 0 && loop.to > loop.from) fs_.loops.push_back(loop);
                }
            // Before loops were kept by name a file had the one: kept if it was looping (a selection left with looping off was only a selection).
            if (s.version < 2 && fs_.loops.empty() && fs_.hasLoop && fs_.looping && fs_.loopFrom >= 0 && fs_.loopTo > fs_.loopFrom)
                fs_.loops.push_back({std::string(), fs_.loopFrom, fs_.loopTo});
            fs_.rest = std::clamp(val(f, "rest", 0), 0, kRestMax);
            fs_.restBars = val(f, "restBars", false);
            fs_.transpose = std::clamp(val(f, "transpose", 0), -kTransposeMax, kTransposeMax);
            fs_.ramp = val(f, "ramp", false);
            fs_.rampStart = std::clamp(val(f, "rampStart", 0.6), kSpeedMin, kSpeedMax);
            fs_.rampStep = std::clamp(val(f, "rampStep", 0.05), kRampStepMin, kRampStepMax);
            fs_.rampTarget = std::clamp(val(f, "rampTarget", 1.0), kSpeedMin, kSpeedMax);
            fs_.scroll = val(f, "scroll", 0.0f);
            fs_.savedAs = val(f, "savedAs", std::string());
            fs_.used = val(f, "used", 0LL);
            fs_.lyricsLooked = val(f, "lyricsLooked", false);
            if (f.contains("lyrics") && f["lyrics"].is_object()) {
                const json& l = f["lyrics"];
                fs_.lyrics.id = val(l, "id", 0LL);
                fs_.lyrics.artist = val(l, "artist", std::string());
                fs_.lyrics.title = val(l, "title", std::string());
                fs_.lyrics.plain = val(l, "plain", std::string());
                fs_.lyrics.synced = val(l, "synced", std::string());
                fs_.lyrics.track = val(l, "track", -1);
            }
            fs_.recording = val(f, "recording", std::string());
            if (f.contains("sync") && f["sync"].is_array())
                for (const auto& pt : f["sync"])
                    if (pt.is_array() && pt.size() == 2 && pt[0].is_number_integer() && pt[1].is_number())
                        fs_.sync.push_back({pt[0].get<int>(), pt[1].get<double>()});
            s.files[path] = fs_;
        }
    }
    return s;
}

}  // namespace

void SaveState(const State& s, const std::string& path) {
    json j;
    j["version"] = kStateVersion;
    j["theme"] = ThemeName(s.theme);
    j["zoom"] = s.zoom;
    j["metronome"] = s.metronome;
    j["countIn"] = s.countIn;
    j["mixerOpen"] = s.mixerOpen;
    j["highwayStyle"] = int(s.highwayStyle);
    j["highwayAhead"] = s.highwayAhead;
    j["scrollSpeed"] = s.scrollSpeed;
    j["highwayDepth"] = s.highwayDepth;
    j["highwayFlips"] = std::vector<bool>(s.highwayFlip, s.highwayFlip + kHighwayStyles);
    j["highwayNotes"] = s.highwayNotes;
    j["drumsLeftHanded"] = s.drumsLeftHanded;
    j["drumsSplitKick"] = s.drumsSplitKick;
    j["drumsWidth"] = s.drumsWidth;
    j["colours"] = s.colours;
    j["pianoInverse"] = s.pianoInverse;
    j["masterVolume"] = s.masterVolume;
    j["soundfont"] = s.soundfont;
    j["audioDelay"] = s.audioDelay;
    if (s.libraryChosen) j["libraryDirs"] = s.libraryDirs;
    j["recent"] = s.recent;
    j["songOpen"] = s.songOpen;
    j["window"] = {{"x", s.windowX}, {"y", s.windowY}, {"w", s.windowW}, {"h", s.windowH}, {"maximised", s.maximised}};
    json files = json::object();
    for (const auto& [p, f] : s.files) {
        json jf;
        json tracks = json::array();
        for (const auto& v : f.tracks) tracks.push_back({{"t", v.track}, {"std", v.standard}, {"tab", v.tab}});
        jf["tracks"] = tracks;
        jf["horizontal"] = f.horizontal;
        jf["highway"] = f.highway;
        jf["highwayPair"] = f.highwayPair;
        jf["highwayTrack"] = f.highwayTrack;
        json mix = json::object();
        for (const auto& [t, m] : f.mix) mix[std::to_string(t)] = {{"v", m.volume}, {"p", m.pan}, {"m", m.mute}, {"s", m.solo}};
        jf["mix"] = mix;
        jf["speed"] = f.speed;
        jf["hasLoop"] = f.hasLoop;
        jf["loopFrom"] = f.loopFrom;
        jf["loopTo"] = f.loopTo;
        jf["looping"] = f.looping;
        if (!f.loops.empty()) {
            json loops = json::array();
            for (const auto& l : f.loops) loops.push_back({{"name", l.name}, {"from", l.from}, {"to", l.to}});
            jf["loops"] = loops;
        }
        if (f.rest > 0) jf["rest"] = f.rest;
        if (f.restBars) jf["restBars"] = true;
        jf["transpose"] = f.transpose;
        jf["ramp"] = f.ramp;
        jf["rampStart"] = f.rampStart;
        jf["rampStep"] = f.rampStep;
        jf["rampTarget"] = f.rampTarget;
        jf["scroll"] = f.scroll;
        if (!f.savedAs.empty()) jf["savedAs"] = f.savedAs;
        jf["used"] = f.used;
        if (f.lyricsLooked) jf["lyricsLooked"] = true;
        if (!f.lyrics.Empty())
            jf["lyrics"] = {{"id", f.lyrics.id}, {"artist", f.lyrics.artist}, {"title", f.lyrics.title},
                            {"plain", f.lyrics.plain}, {"synced", f.lyrics.synced}, {"track", f.lyrics.track}};
        if (!f.recording.empty()) {
            jf["recording"] = f.recording;
            json sp = json::array();
            for (const auto& pt : f.sync) sp.push_back({pt.play, pt.rec});
            jf["sync"] = sp;
        }
        files[p] = jf;
    }
    j["files"] = files;
    std::error_code ec;
    fs::create_directories(fs::u8path(path).parent_path(), ec);
    // Written beside and moved into place, so a crash can't leave half a file.
    std::string tmp = path + ".tmp";
    {
        std::ofstream out(fs::u8path(tmp), std::ios::binary);
        out << j.dump(1);
        if (!out) return;
    }
    fs::rename(fs::u8path(tmp), fs::u8path(path), ec);
}

}  // namespace fw
