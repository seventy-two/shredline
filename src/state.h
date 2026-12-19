// What Shredline remembers between runs (state.json in the config
// folder): settings, recent files, and per file the view, mixer, loop
// and speed last used with it.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "layout.h"
#include "loops.h"
#include "player.h"
#include "sing.h"
#include "sync.h"
#include "theme.h"

namespace fw {

struct FileState {
    std::vector<ViewTrack> tracks;
    bool horizontal = false;
    bool highway = false;  // the highway in place of the score
    int highwayPair = 0;   // joining a split eight-string's two tracks: 0 if they're named so, 1 yes, 2 no
    int highwayTrack = -1; // the track on the highway; -1 for the first one shown that it can show
    std::map<int, Mix> mix;  // by track
    double speed = 1;
    // The loop now: the selection, and whether it goes round.
    bool hasLoop = false;
    int loopFrom = 0, loopTo = 0;  // written ticks
    bool looping = false;
    std::vector<SavedLoop> loops;  // the loops kept by name, to pick from
    // A rest between a loop's rounds, to reset the hands: this many
    // beats, or bars if restBars; 0 for none.
    int rest = 0;
    bool restBars = false;
    int transpose = 0;  // semitones, playback only
    // Speeding up a little every loop.
    bool ramp = false;
    double rampStart = 0.6, rampStep = 0.05, rampTarget = 1.0;
    float scroll = 0;
    std::string savedAs;  // where this file's edits were saved, if not over it
    // Lyrics found online for its vocal track, sung in place of the tab's
    // own; and whether they've been looked for when it opened.
    FoundLyrics lyrics;
    bool lyricsLooked = false;
    // A recording to play along with, from a file, and where the tab's
    // bars fall in it (see sync.h).
    std::string recording;
    std::vector<SyncPoint> sync;
    long long used = 0;  // when it was last open, for trimming
};

// The ranges of the settings that have one: what their controls allow, and
// what's taken from state.json.
constexpr float kZoomMin = 0.5f, kZoomMax = 2.5f;
constexpr float kAheadMin = 0.8f, kAheadMax = 6.0f;  // highwayAhead, seconds
constexpr float kScrollSpeedMin = 0.4f, kScrollSpeedMax = 3.0f;
constexpr float kDepthMin = 1.5f, kDepthMax = 10.0f;  // highwayDepth
constexpr float kDrumsWidthMin = 0.6f, kDrumsWidthMax = 1.6f;
constexpr double kSpeedMin = 0.25, kSpeedMax = 1.5;  // a file's speed, and where its ramp starts and ends
constexpr double kRampStepMin = 0.01, kRampStepMax = 0.2;  // what the ramp adds each time round
constexpr int kTransposeMax = 12;  // semitones, up or down
constexpr int kDelayMin = -100, kDelayMax = 400;  // audioDelay, ms

// HighwayStyle is how the highway draws a stringed track; state.json
// keeps its number.
enum class HighwayStyle {
    Lanes,      // a lane per string, as in Guitar Hero
    Fretboard,  // notes at their fret and string, as in Rocksmith
    Scroll,     // a tab staff scrolling past a play line
};
constexpr int kHighwayStyles = 3;

constexpr int kRestMax = 16;  // beats or bars of rest between a loop's rounds

// kStateVersion is the settings' version, written with them, to tell a
// later version what it is reading: 1 is 1.2's; 2 has a file's loops kept
// by name (a file's one loop from before is the first of them).
constexpr int kStateVersion = 2;

struct State {
    int version = kStateVersion;  // as read: 0 for settings from before versions
    Theme theme = Theme::Dark;
    float zoom = 1;
    bool zoomSet = false;  // (not saved) zoom came from saved settings: else a phone starts smaller
    bool metronome = false, countIn = false;
    bool mixerOpen = false;
    // How the highway looks: seconds it shows ahead (lanes, fretboard),
    // how fast the scroll runs (1 = 3 s across), its perspective (far end
    // 1 / (1 + depth) the size) and which way round the strings are.
    // Their ranges are above.
    float highwayAhead = 2, scrollSpeed = 1, highwayDepth = 4;
    // Each highway style flipped or not: lanes, fretboard, scroll
    // (HighwayStyle's order), each kept on its own.
    bool highwayFlip[kHighwayStyles] = {};
    bool& Flip() { return highwayFlip[int(highwayStyle)]; }
    bool Flip() const { return highwayFlip[int(highwayStyle)]; }
    bool highwayNotes = false;  // note names on the highway in place of frets
    bool drumsLeftHanded = false;  // the drum view's kit the other way round
    bool drumsSplitKick = false;   // a double kick's notes in two halves, one a foot
    float drumsWidth = 1;          // the drum view's kit, wider or narrower than it fits
    std::map<std::string, std::string> colours;  // the highway views' colours picked in place of the defaults (colours.h), as #RRGGBB
    bool pianoInverse = false;  // the piano view's key colours swapped: dark naturals, light sharps
    HighwayStyle highwayStyle = HighwayStyle::Lanes;
    float masterVolume = 0.9f;
    // The soundfont to play with: "generaluser", "fluidr3" or "sonivox"
    // (built in); the first two are downloaded the first time.
    std::string soundfont = "generaluser";
    // How late the sound is heard, in ms, beyond what the output reports
    // (Bluetooth headphones add a few hundred): what's drawn waits for it.
    int audioDelay = 0;
    // The folders the open dialog searches, once they've been chosen in
    // Settings (libraryChosen: none at all is a choice too); until then
    // the platform's usual ones.
    bool libraryChosen = false;
    std::vector<std::string> libraryDirs;
    std::vector<std::string> recent;  // newest first
    bool songOpen = false;            // a song (the newest recent) was open when last saved
    std::map<std::string, FileState> files;
    int windowX = -1, windowY = -1, windowW = 1400, windowH = 900;
    bool maximised = false;

    void Touch(const std::string& path);  // to the top of recent
    // Library is the folders to search: the ones chosen, or usual (the
    // platform's) if none have been.
    std::vector<std::string> Library(const std::vector<std::string>& usual) const;
    // AddLibraryDir and RemoveLibraryDir change the folders chosen,
    // starting from the usual ones the first time; false if there was
    // nothing to change (the folder's there already, or isn't).
    bool AddLibraryDir(const std::string& dir, const std::vector<std::string>& usual);
    bool RemoveLibraryDir(const std::string& dir, const std::vector<std::string>& usual);
};

State LoadState(const std::string& path);
void SaveState(const State& s, const std::string& path);

}  // namespace fw
