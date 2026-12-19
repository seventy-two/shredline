// Shredline's window: the toolbar, the score, the mixer and the dialogs.
// Platform-neutral; main_win.cpp and linux/main_linux.cpp give it a
// window and a Platform. The App class is the one class; its code is in
// app.cpp (starting up, files, the frame) and an app_*.cpp for each part
// of the window (chrome, score, highway, mixer, dialogs, settings, keys, widgets)
// and for playing.
#pragma once

#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "delay.h"
#include "drums.h"
#include "edit.h"
#include "imgui.h"
#include "highway.h"
#include "piano.h"
#include "sing.h"
#include "layout.h"
#include "library.h"
#include "player.h"
#include "scoreview.h"
#include "sequence.h"
#include "state.h"
#include "theme.h"

namespace fw {

enum class ColourSet;  // colours.h

struct ViewDraw;  // highwayview.h

// Where to start, from the command line.
struct StartAt {
    int bar = 0;                    // 1-based; 0 for none
    int loopFrom = 0, loopTo = 0;   // 1-based bars, inclusive; 0 for none
    int track = 0;                  // 1-based track to show alone; 0 for the usual
    int highway = -1;               // a HighwayStyle to open on the highway in; -1 for the usual
};

// What the app needs from the system.
class Platform {
public:
    virtual ~Platform() = default;
    virtual std::string ConfigDir() = 0;
    // OldConfigDir is where settings were kept when the app was called
    // Fretwork: copied to ConfigDir on a first run as Shredline. None if empty.
    virtual std::string OldConfigDir() { return {}; }
    virtual std::vector<std::string> LibraryDirs() = 0;
    virtual std::string FontFile(bool bold) = 0;
    // SymbolFontFile fills in characters FontFile lacks (♩, arrows); none
    // if FontFile has them.
    virtual std::string SymbolFontFile() { return {}; }
    // HighwayFont is the face for the highway's fret numbers (Chakra Petch
    // Bold, fetched by the build); empty means the bold UI font.
    virtual const std::vector<uint8_t>& HighwayFont() {
        static const std::vector<uint8_t> none;
        return none;
    }
    // WemCodebooks is the codebook library that Wwise Vorbis audio (the
    // recording in a Rocksmith song) is decoded with: see wem.h. Fetched by
    // the build; empty if it's missing, and then that audio can't be played.
    virtual const std::vector<uint8_t>& WemCodebooks() {
        static const std::vector<uint8_t> none;
        return none;
    }
    // SoundFont is the General MIDI soundfont's bytes; they must last.
    virtual const std::vector<uint8_t>& SoundFont() = 0;
    virtual void Minimise() = 0;
    virtual void ToggleMaximise() = 0;
    virtual bool Maximised() = 0;
    virtual void Quit() = 0;
    virtual void SetTitle(const std::string& title) = 0;
    // PickFile shows the system's open dialog; false if cancelled or there's none.
    virtual bool PickFile(std::string& path) { return false; }
    // PickAudio shows an open dialog for an audio file (a recording to play
    // along with); CanPickAudio is whether there's one. In the browser the
    // file chosen comes through Drop instead, so it gives false.
    // PicksLater: PickFile and PickAudio show a picker that answers later
    // (through Drop), not one that waits for the answer.
    virtual bool PicksLater() { return false; }
    // TouchFirst: a touch screen is the way in (a phone or tablet app),
    // even before the first touch, and there may be no keyboard: no
    // keyboard hints, and no editing (which needs one).
    virtual bool TouchFirst() { return false; }
    virtual bool CanPickAudio() { return false; }
    virtual bool PickAudio(std::string& path) { return false; }
    // Audio is false to play nothing (tests): the app renders silently instead.
    virtual bool Audio() { return true; }
    // WindowButtons is false where the window isn't the app's to minimise,
    // maximise or close (a browser tab).
    virtual bool WindowButtons() { return true; }
    // Saved is told of each file saved, with its bytes (the browser offers
    // it as a download).
    virtual void Saved(const std::string& path, const std::vector<uint8_t>& data) {}
    // Download says what the app can be downloaded for here, as "Windows"
    // or "Linux", with its version after a space if known: the browser
    // version offers the desktop app this way. Empty: nothing to offer.
    virtual std::string Download() { return {}; }
    virtual void StartDownload() {}
    // Fetch gets a URL in the background and gives done the HTTP status
    // (0 if it couldn't be reached) and the body; done may be called on
    // any thread. Where nothing can be fetched it's called at once with 0.
    virtual void Fetch(const std::string& url, std::function<void(int status, std::string body)> done) { done(0, {}); }
    // FetchFile downloads a URL to a file (a UTF-8 path) in the
    // background, through path + ".part": progress gets how far, 0–1, as
    // it goes, and done whether it worked; either may be called on any
    // thread.
    virtual void FetchFile(const std::string& url, const std::string& path, std::function<void(double)> progress, std::function<void(bool)> done) {
        done(false);
    }
    // Threads is whether work can be done on another thread: not in a
    // browser.
    virtual bool Threads() { return true; }
    // Services is where Shredline's own web services are (the lyrics
    // search): the site, or empty for the page's own (in a browser).
    virtual std::string Services() { return "https://shredline.0x48.io"; }
    // Demo is a song to try, offered on the start screen (the browser
    // version's); empty for none.
    virtual std::string Demo() { return {}; }
    // DemoStart is where the demo opens the first time.
    virtual StartAt DemoStart() { return {}; }
    // Full screen: the window over the whole of its monitor with nothing
    // round it (in a browser, the page over the whole screen). The app
    // hides its title bar then.
    virtual void SetFullScreen(bool on) {}
    virtual bool FullScreen() { return false; }
    // Folders is false where there are no folders to search (a browser):
    // Settings leaves the library out.
    virtual bool Folders() { return true; }
    // PickFolder shows the system's folder picker, for a library folder.
    // The one picked is given to App::AddLibraryFolder, then or later
    // (the picker needn't hold the app up).
    virtual void PickFolder() {}
    // KeyboardHeight is how much of the bottom of the window the
    // on-screen keyboard covers, in pixels (0 if none).
    virtual float KeyboardHeight() { return 0; }
    // SafeArea is how far in from each edge (left, top, right, bottom, in
    // pixels) the window is clear of a camera cutout and rounded corners.
    virtual ImVec4 SafeArea() { return ImVec4(0, 0, 0, 0); }
    // ToBack leaves the app, as Back does at its top on a phone.
    virtual void ToBack() {}
    // MemoryMB is how much memory the device has, or 0 if not known.
    virtual int MemoryMB() { return 0; }
    // PlayingChanged: the song started or stopped playing. A phone keeps
    // its screen on and takes the sound from other apps meanwhile.
    virtual void PlayingChanged(bool playing) {}
};

class App {
public:
    explicit App(Platform* p);
    ~App();

    void Frame();
    bool FontsDirty() const { return fontsDirty_; }
    // ShowNotation sets tab (0), both (1) or notation (2), for test scripts.
    void ShowNotation(int mode) { setNotation(mode); }
    // PlayReport says where playing is, for test scripts: the position,
    // what's left of a rest between a loop's rounds, the times round, the
    // speed and the selection.
    std::string PlayReport() const;
    void ReloadFonts();
    void SetScale(float s);
    float Scale() const { return scale_; }
    // Pinch is two fingers on the screen: ratio is how far apart they are
    // against the last call, about a point in window pixels; active false
    // when they've lifted.
    void Pinch(float ratio, ImVec2 at, bool active);
    // InCaption says whether a point (client pixels) drags the window.
    bool InCaption(float x, float y) const;
    // Animating is true while something moves (playing, a hover fading
    // in, a toast), so the main loop keeps drawing; once everything has
    // settled it's false and the loop can wait for input.
    bool Animating() const;

    bool Open(const std::string& path, const StartAt& at = {});
    void Drop(const std::vector<std::string>& paths);
    // Rescan looks through the library folders again.
    void Rescan();
    // AddLibraryFolder adds a folder to those the open dialog searches
    // (the platform's PickFolder calls it) and looks through them again.
    void AddLibraryFolder(const std::string& path);
    // Say shows a message at the foot of the window for a few seconds:
    // for the platform to report something it couldn't do.
    void Say(const std::string& text, bool error = false) { message(text, error); }
    // ShownPosition is where the views last drew the song, in seconds:
    // the player's position less the sound's delay. For test scripts.
    double ShownPosition() const { return shownPos_; }
    // RequestClose asks to quit, offering to save first.
    void RequestClose();
    // Advance plays silently for dt seconds when there's no audio output.
    void Advance(double dt);

    const ImVec4& Background() const { return PaletteOf(state_.theme).bg; }
    State& Settings() { return state_; }
    void SaveSettings();
    // BackPressed is a phone's Back button: it closes what's open (as Esc,
    // which the platform sends as well), then the mixer, then leaves.
    void BackPressed() { backPending_ = true; }
    // KeyboardHidden: the on-screen keyboard was put away (with Back), so
    // the text box it was for lets go too, to bring it back with a tap.
    void KeyboardHidden() { keyboardHidden_ = true; }
    // EnteredBackground: the app's gone off screen; playing stops.
    void EnteredBackground();
    // ReopenLast opens the song that was open when the app last stopped
    // (a phone closes apps in the background), if one was.
    void ReopenLast();
    // Pause stops playing (another app took the sound: a call).
    void Pause() {
        if (player_.Playing()) player_.Pause();
    }

private:
    bool backPending_ = false, keyboardHidden_ = false;
    double lastSound_ = 0;
    bool awake_ = false;
    // --- the window's parts ---
    void titleBar();
    // drawMark draws Shredline's mark (an S cut like a bolt) in a square
    // `size` across, centred on a point.
    void drawMark(ImDrawList* dl, ImVec2 centre, float size, float alpha = 1);
    void toolbar();
    // overview is the strip under the toolbar: the whole song bar by bar,
    // its sections named, what's on screen and what's playing marked; a
    // click or drag there jumps to that bar.
    void overview();
    // goToBar is the Ctrl+G box: a bar number, Enter jumps there.
    void goToBar();
    double smoothPosition();
    void scoreView(ImVec2 size);
    // highwayView draws the highway (H) in place of the score, for the
    // first track shown that it can show: one of the three views below,
    // in a child window of its own.
    void highwayView(ImVec2 size);
    // stringsView is the highway for a stringed track: lanes, a
    // fretboard or a scrolling staff.
    void stringsView(ImVec2 size, int track);
    // pianoView is the highway for a keyboard part: notes falling onto a
    // keyboard, in the highway's child window.
    void pianoView(ImVec2 size, int track);
    void singView(ImVec2 size, int track);
    // drumView is the highway for a drum track: notes falling onto a kit
    // with the pieces the track plays, in the highway's child window.
    void drumView(ImVec2 size, int track);
    // highwayTracks are the tracks the highway can show: stringed ones,
    // keyboards and drums.
    std::vector<int> highwayTracks() const;
    // highwayTrack is the one it shows: the one picked on it, else the
    // first of those shown in the score; -1 if none.
    int highwayTrack() const;
    void highwayTrackPicker(ImVec2 at, float right, int track);
    // What the three views share (app_highway.cpp): what each is drawn
    // from, the bars it shows (for the overview strip), its Notes and
    // View buttons with View's list, and how each ends (the wheel, the
    // shadow, the track picker).
    void highwayBasics(ViewDraw& d, double pos);
    void highwayShown(double pos, double ahead);
    // HighwayButtons names a view's Notes and View buttons and View's
    // list (each view has its own, so one's list isn't another's) and
    // gives their tooltips; styles is for the three styles beside them.
    struct HighwayButtons {
        const char *notes, *notesTip, *view, *viewTip, *list;
        bool styles = false;
        // A button of the view's own before Notes, if any; extraClicked
        // says it was clicked.
        const char *extra = nullptr, *extraTip = nullptr;
        bool* extraClicked = nullptr;
    };
    bool highwayButtons(ImVec2 at, ImVec2 size, const HighwayButtons& ids);
    void highwayListEnd();
    bool viewSlider(const char* title, const char* id, float* v, float lo, float hi);
    void aheadSlider(const char* id);
    void highwayEnd(ImVec2 at, ImVec2 size, int track, bool scroll = false);
    void setHighway(bool on);
    void scoreHeader(ImDrawList* dl, ImVec2 origin, float width);
    float headerHeight() const;
    void mixer(ImVec2 size);
    void statusBar();
    void openDialog();
    void tracksPopup();
    // loopsPopup is the list off the loop button (and the overview
    // strip's right click): the loops kept with the song, to pick, name
    // and drop, and the rest between a loop's rounds.
    void loopsPopup();
    ViewTrack defaultView(int t) const;
    // creditsText is the music, words and tab credits on one line.
    std::string creditsText() const;
    void showOnly(int t);
    void toggleMultitrack();
    void setNotation(int mode);  // 0 tab, 1 both, 2 notation
    void speedPopup();
    void savePrompt();
    void helpSheet();
    void toast();
    // Touch: a finger dragging scrolls whatever it's on (touchPan, after
    // everything's drawn); compact is a phone-sized window.
    void touchPan();
    void moreMenu();
    // removable: a tab the app keeps its own copy of (one opened on a
    // phone), which it can remove; removeTab removes it.
    bool removable(const std::string& path) const;
    void removeTab(const std::string& path);
    std::string fileMenuPath_;
    bool fileMenuWanted_ = false;
    void zoomControl(const char* id);
    float zoomControlWidth() const;
    float zoomControlHeight() const;
    bool touch_ = false, compact_ = false;
    float stripPressX_ = 0;  // where a press on the overview strip went down
    ImGuiID heldTip_ = 0;  // the item a finger's held on, showing its tip
    // rowH is a list's row: a finger's height on a touch screen.
    float rowH() const { return (touch_ ? 44 : 30) * scale_; }
    void* panWindow_ = nullptr;
    ImVec2 panStart_;
    bool panning_ = false, panBlocked_ = false, pinching_ = false;
    ImVec2 panVel_, flingV_;  // a drag's speed, and a fling's, in pixels a second
    double panMovedAt_ = 0;
    ImGuiID flingWindow_ = 0;  // the window a fling is scrolling, if any
    double pressAt_ = 0;
    bool touchDown_ = false, touchSelect_ = false;  // a finger on the score; a long press selecting
    int touchAnchor_ = 0, touchEnd_ = 0;
    // --- settings (app_settings.cpp) ---
    // settingsWindow is the Settings dialog (Ctrl+,): the sound delay and
    // its test, the theme, full screen, and the library's folders.
    void settingsWindow();
    void delayTest(float width);
    void setDelayTest(bool on);
    void libraryFolders(float width);
    // libraryDirs is the folders searched: those chosen, else the platform's.
    std::vector<std::string> libraryDirs() const;
    void setFullScreen(bool on);
    // heardPosition is the place in the song that's heard now, given where
    // the player has got to: earlier by the output's latency and the
    // sound delay set in Settings.
    double heardPosition(double pos);
    void emptyState(ImVec2 size);

    // --- input ---
    void keys();
    void editKeys();
    bool edit(const std::function<bool()>& op);
    void afterEdit();
    void scoreMouse(ImVec2 origin, bool hovered);
    ImVec2 caretPoint() const;

    // --- playback ---
    void loadSequence(bool keepPlace);
    void togglePlay();
    void stop();
    void applyRange();
    bool selectionSpan(double& a, double& b) const;
    double selectionStart() const;
    std::vector<BarPlay> wantedOrder() const;
    void applyMix();
    double secOfTick(int tick) const;
    int barOfTick(int tick) const;
    void seekTick(int tick);
    void speedRamp();
    // Loops (app_play.cpp). loopBars makes bars first to last the loop,
    // switched on, and goes to its start; pickLoop does so for one of
    // the kept loops; keepLoop adds the selection to them (returning its
    // place) and loopName is what one goes by.
    void loopBars(int first, int last);
    void pickLoop(int i);
    int keepLoop();
    std::string loopName(const SavedLoop& l) const;
    // restSec is the rest between the loop's rounds, in song seconds.
    double restSec() const;
    // cursorSec is where the cursor is for a view's time: the same, but
    // waiting at the loop's start through a rest before it.
    double cursorSec(double pos) const;

    // --- the view ---
    void relayout(float width);
    void ensureVisible(int bar, bool center);
    void setSelection(int from, int to);
    void clearSelection();
    void defaultTracks(int track);
    void storeFileState();
    // loadRecording decodes the song's recording, if it has one, for the player.
    void loadRecording();
    void restoreFileState(const StartAt& at);
    void setTitle();
    bool save();
    std::string savePath() const;
    void message(const std::string& text, bool error = false);
    bool modified() const { return hist_.Version() != savedVersion_; }

    // --- widgets ---
    enum class Icon { Open, Save, Play, Pause, Stop, Start, Loop, Metronome, CountIn, Mixer, Page, Line, Theme, Edit, Undo, Redo, Help, Minimise, Maximise, Restore, Close, Search, Tick, Warn, Download, Settings, FullScreen, More };
    bool iconButton(const char* id, Icon icon, bool active = false, const char* tip = nullptr, bool enabled = true);
    void drawIcon(ImDrawList* dl, Icon icon, ImVec2 c, float s, ImU32 col);
    bool pill(const char* label, bool active, const char* tip = nullptr);
    void tooltip(const char* text);
    void separator();
    // ease moves the value kept under id a part of the way to target each
    // frame (rate: about how many times a second it closes the gap) and
    // returns it; the app keeps drawing until it gets there.
    float ease(ImGuiID id, float target, float rate = 16);
    // popupFade begins a popup's fade-in: call it before the popup's
    // Begin, then popupBegun with its name (shadow, sheen, a step of the
    // fade) if it's open, with a PopStyleVar after its End, or
    // popupClosed if it isn't. A tooltip calls popupBegun alone.
    void popupFade(const char* name);
    void popupBegun(const char* name = nullptr);
    void popupClosed(const char* name);
    // floatFrame is the ground under a control that floats over the
    // highway: a soft shadow round it, the highway showing faintly
    // through, a line of light along its top.
    void floatFrame(ImDrawList* dl, ImVec2 a, ImVec2 b);
    // chromeShadow is the shadow the bars above throw on a panel: drawn
    // last in the panel, along its top (and down its right side when the
    // mixer stands beside it).
    void chromeShadow(ImDrawList* dl, ImVec2 topLeft, ImVec2 size, bool right = false);
    // keycaps draws a key or keys ("Ctrl+L, F9") as small caps at a point
    // (the caps' top left) and returns their width; with measure, it only
    // measures.
    float keycaps(ImDrawList* dl, ImVec2 at, const char* keys, bool measure = false);
    // check is a tick box with its label.
    bool check(const char* label, bool* v);
    // downloadText turns Platform::Download's answer into " 1.2.0 for Windows".
    static std::string downloadText(const std::string& what);
    void colourPick(const std::string& key, ImVec4 now, const char* name);
    void colourGrid(const std::vector<std::pair<std::string, std::pair<ImVec4, std::string>>>& items, int perRow, ColourSet set);
    // slider is the mixer's: a slim track filled up to a grab.
    // With `from`, it's filled out from that value (a pan's centre, no
    // transposing) rather than up from its low end, and has a notch there.
    bool slider(const char* id, float* v, float lo, float hi, float width, ImU32 fill, float from = NAN);
    // stepButton is a small square key with a minus or a plus on it; held
    // down, it repeats.
    bool stepButton(const char* id, bool plus, bool enabled, const char* tip);

    Platform* plat_;
    State state_;
    std::string statePath_;
    float scale_ = 1;
    bool fontsDirty_ = true;
    ImFont* ui_ = nullptr;
    ImFont* bold_ = nullptr;
    ImFont* title_ = nullptr;
    ImFont* scoreFont_ = nullptr;
    ImFont* scoreBold_ = nullptr;
    ImFont* highwayFont_ = nullptr;  // bold, large, digits and signs only: the highway's near notes
    ImFont* highwaySmall_ = nullptr;  // the same face, small
    ImFont* music_ = nullptr;
    Theme appliedTheme_ = Theme::Dark;
    bool appliedTouch_ = false;
    float appliedScale_ = 0;

    // The score.
    bool loaded_ = false;
    std::string path_;
    std::vector<uint8_t> bytes_;
    Score score_;
    Sequence seq_;
    int seqStamp_ = 0;  // counts sequence rebuilds, for the highway
    Highway hw_;
    PianoRoll piano_;
    int pianoTrack_ = -2, pianoStamp_ = -1;
    SingChart sing_;
    int singTrack_ = -2, singStamp_ = -1, singLyrics_ = -1;
    // Lyrics found online (app_lyrics.cpp): the search in flight, what it
    // found, and the Find lyrics window's fields.
    enum LyricsState { LyricsIdle, LyricsSearching, LyricsFound, LyricsNone, LyricsFailed, LyricsBusy };
    std::shared_ptr<struct LyricsReply> lyricsReply_;
    std::vector<FoundLyrics> lyricsResults_;
    LyricsState lyricsState_ = LyricsIdle;
    bool lyricsAuto_ = false;      // the search on opening, which takes the best by itself
    bool lyricsRequested_ = false;  // the Find lyrics window, to open
    std::string lyricsFile_, lyricsArtist_, lyricsTitle_;
    int lyricsTrack_ = -1;
    int lyricsVersion_ = 0;  // counts changes to the lyrics in use
    // The soundfont (app_sound.cpp): the one playing, and the one chosen
    // on its way.
    std::string sfUsing_ = "sonivox";
    std::shared_ptr<struct SoundFontLoad> sfLoad_;
    std::string sfFailed_, sfError_;  // the one that couldn't be had, and why
    int sfLoadFrames_ = 0;
    std::string soundFontPath(const std::string& key) const;
    void soundFontApply();
    void soundFontPoll();
    bool soundFontBusy() const;
    void soundFontSection(float width);
    void lyricsNames(std::string& artist, std::string& title) const;
    int lyricsTrackFor(bool needLyrics) const;
    void lyricsOnOpen();
    void lyricsSearch(bool automatic);
    void lyricsPoll();
    void useLyrics(const FoundLyrics& f, int track);
    void lyricsWindow();
    // Playing along with a recording from a file (app_recording.cpp): its
    // audio, the song's plays by the tab's tempo and their times in it,
    // and tapping out the bars to sync them.
    std::shared_ptr<const std::vector<int16_t>> recPcm_;
    std::vector<double> songStarts_, recTimes_;
    std::vector<std::pair<int, int>> songPlays_;  // the song's plays: bar, occurrence
    Tapper tapper_;
    bool syncRequested_ = false;
    int tapBar_ = 1;
    double tapFlash_ = -10;  // when the last tap was taken
    std::string tapNote_;
    bool localRecording() const { return recPcm_ != nullptr; }
    bool decodeRecording(const std::string& path, std::string& err);
    void loadLocalRecording();
    void attachRecording(const std::string& path);
    void removeRecording();
    void syncSequence();
    void applySync();
    void startTapping(int bar);
    void tap();
    void finishTapping();
    void addRecordingClicked();
    void syncWindow();
    DrumChart drums_;
    int drumTrack_ = -2, drumStamp_ = -1;
    bool drumLeft_ = false;  // which way round drums_ was built
    int hwTrack_ = -2, hwStamp_ = -1;
    float hwStyleW_ = 0;  // the highway's style buttons' width, top right
    float hwLo_ = 0, hwHi_ = 7;  // the fretboard highway's frets, easing to…
    float hwWantLo_ = 0, hwWantHi_ = 0;  // …the ones the coming notes need
    double hwAhead_ = 0;  // how far ahead the highway shows, easing as notes thicken and thin
    int hwFirstBar_ = -1, hwLastBar_ = -1;  // the bars the highway shows, for the overview strip
    std::vector<BarPlay> songOrder_, selOrder_;  // the song's play order; the bars looped on their own, if any
    FileState view_;
    std::vector<ViewTrack> multiBefore_;  // the tracks shown before going to one
    History hist_;
    int savedVersion_ = 0;

    // Playing.
    Player player_;
    bool audio_ = false;
    bool loop_ = false;
    double speed_ = 1;
    int transpose_ = 0;
    bool rampOn_ = false;
    double rampStart_ = 0.6, rampStep_ = 0.05, rampTarget_ = 1.0;
    int lastLoops_ = 0;

    // The view.
    Layout layout_;
    bool layoutDirty_ = true;
    float layoutWidth_ = 0, layoutZoom_ = 0;
    float zoomAnchorY_ = -1;  // where in the score's view a zoom is about (a pinch); -1 its top
    ViewState vs_;
    ImVec2 scoreOrigin_{0, 0};
    float scoreScrollY_ = 0, scoreViewH_ = 0, scoreScrollX_ = 0, scoreViewW_ = 0, scoreViewY_ = 0;
    float pinchZoom_ = 0;  // the zoom a pinch has got to, ahead of the score's; 0 when none
    float wantScrollY_ = -1, wantScrollX_ = -1;
    int followSystem_ = -1;
    double lastUserScroll_ = -10;
    // The cursor's position, run on smoothly between the audio thread's
    // updates (which come a buffer at a time).
    double shownPos_ = 0, shownAt_ = 0;
    int overviewBar_ = -1;  // the bar a drag along the overview last jumped to
    // A press on the overview: what it's doing, the bar or edge it holds
    // to, whether it has moved anything, and the kept loop it's moving.
    enum class StripDrag { Seek, Mark, Start, End, Done };
    StripDrag stripDrag_ = StripDrag::Seek;
    int stripAnchor_ = 0, stripLoop_ = -1;
    bool stripMoved_ = false;
    float glideY_ = -1;  // where following is gliding the view to, or −1
    bool dragging_ = false;
    int dragAnchor_ = 0;
    ImVec2 dragStart_{0, 0};

    // Editing.
    bool editMode_ = false;
    Caret caret_;
    ImVec2 caretShown_{-1, -1};  // where the caret is drawn, on its way to where it is
    int caretSystem_ = -1;
    int pendingDigit_ = -1;
    double pendingDigitAt_ = 0;
    Caret pendingCaret_;

    // Dialogs.
    bool openRequested_ = false;
    std::string query_;
    int openSel_ = 0;
    std::vector<TabFile> files_;
    std::future<std::vector<TabFile>> scan_;
    bool scanned_ = false;
    enum class After { Nothing, Quit, Open };
    After after_ = After::Nothing;
    std::string afterPath_;
    bool savePromptRequested_ = false;
    bool helpRequested_ = false;
    bool goToRequested_ = false, goToFocus_ = false;
    // The loops list: asked for, where it opens, and the loop being named.
    bool loopsRequested_ = false;
    ImVec2 loopsAt_{0, 0};
    int loopRenaming_ = -1;
    bool loopRenameFocus_ = false;
    char loopNameText_[64] = "";
    char goToText_[8] = "1";
    int helpOpenedFrame_ = -1;
    int pageKey_ = 0;  // a screen on (1) or back (−1), to the end (2) or start (−2)
    std::string toast_;
    bool toastError_ = false;
    double toastAt_ = -10;
    float captionH_ = 0, captionButtonsX_ = 0;
    double now_ = 0;
    // Things easing (hovers, popups fading in): their values by id, and
    // whether any is still on its way this frame.
    std::unordered_map<ImGuiID, float> eased_;
    bool moving_ = false;
    double emptySince_ = -1;  // when the start screen came up, for its entrance

    // Settings (app_settings.cpp).
    bool settingsRequested_ = false;
    DelayLine heard_;      // where the player has been, for heardPosition
    int heardFrame_ = -2;  // the frame heardPosition was last asked on
    double testShown_ = 0;       // the delay test's clock, run on smoothly as the position is
    std::vector<double> taps_;   // taps along to the test's click, on that clock
    double tapAt_ = -10;         // when the last one was, for its mark
};

}  // namespace fw
