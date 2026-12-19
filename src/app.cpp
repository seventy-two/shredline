// The app itself: starting up, fonts, opening and saving files, which
// tracks and bars are shown, and the frame that lays out the window. Its
// parts are drawn by app_*.cpp.
#include "app.h"

#include <algorithm>
#include <cmath>
#include <fstream>

#include "app_internal.h"
#include "gp.h"
#include "gpwrite.h"
#include "wem.h"

// The Bravura music font, from bravura_data.cpp.
extern const unsigned char kBravura[];
extern const size_t kBravuraSize;

namespace fw {

namespace {

// Score fonts are baked large and drawn smaller, so zooming stays sharp.
constexpr float kScoreFontBake = 26, kMusicBake = 170;

bool readFile(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool writeFile(const std::string& path, const std::vector<uint8_t>& data) {
    std::string tmp = path + ".shredline-tmp";
    {
        std::ofstream out(fs::u8path(tmp), std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        out.close();  // so a write that fails as it's flushed counts too
        std::error_code ec;
        if (!out) {
            fs::remove(fs::u8path(tmp), ec);
            return false;
        }
    }
    std::error_code ec;
    fs::rename(fs::u8path(tmp), fs::u8path(path), ec);
    if (ec) fs::remove(fs::u8path(tmp), ec);
    return !ec;
}

}  // namespace

const char* instrumentName(int program) {
    static const char* names[] = {
        "Acoustic Grand Piano", "Bright Piano", "Electric Grand", "Honky-tonk", "Electric Piano 1", "Electric Piano 2",
        "Harpsichord", "Clavinet", "Celesta", "Glockenspiel", "Music Box", "Vibraphone", "Marimba", "Xylophone",
        "Tubular Bells", "Dulcimer", "Drawbar Organ", "Percussive Organ", "Rock Organ", "Church Organ", "Reed Organ",
        "Accordion", "Harmonica", "Tango Accordion", "Nylon Guitar", "Steel Guitar", "Jazz Guitar", "Clean Guitar",
        "Muted Guitar", "Overdriven Guitar", "Distortion Guitar", "Guitar Harmonics", "Acoustic Bass", "Fingered Bass",
        "Picked Bass", "Fretless Bass", "Slap Bass 1", "Slap Bass 2", "Synth Bass 1", "Synth Bass 2", "Violin", "Viola",
        "Cello", "Contrabass", "Tremolo Strings", "Pizzicato Strings", "Harp", "Timpani", "Strings", "Slow Strings",
        "Synth Strings 1", "Synth Strings 2", "Choir Aahs", "Voice Oohs", "Synth Voice", "Orchestra Hit", "Trumpet",
        "Trombone", "Tuba", "Muted Trumpet", "French Horn", "Brass Section", "Synth Brass 1", "Synth Brass 2",
        "Soprano Sax", "Alto Sax", "Tenor Sax", "Baritone Sax", "Oboe", "English Horn", "Bassoon", "Clarinet", "Piccolo",
        "Flute", "Recorder", "Pan Flute", "Blown Bottle", "Shakuhachi", "Whistle", "Ocarina", "Square Lead", "Saw Lead",
        "Calliope Lead", "Chiff Lead", "Charang", "Voice Lead", "Fifths Lead", "Bass Lead", "New Age Pad", "Warm Pad",
        "Polysynth", "Choir Pad", "Bowed Pad", "Metallic Pad", "Halo Pad", "Sweep Pad", "Rain", "Soundtrack", "Crystal",
        "Atmosphere", "Brightness", "Goblins", "Echoes", "Sci-fi", "Sitar", "Banjo", "Shamisen", "Koto", "Kalimba",
        "Bagpipe", "Fiddle", "Shanai", "Tinkle Bell", "Agogo", "Steel Drums", "Woodblock", "Taiko Drum", "Melodic Tom",
        "Synth Drum", "Reverse Cymbal", "Fret Noise", "Breath Noise", "Seashore", "Bird Tweet", "Telephone",
        "Helicopter", "Applause", "Gunshot"};
    return program >= 0 && program < 128 ? names[program] : "";
}

App::App(Platform* p) : plat_(p) {
    {
        // Settings from when this was Fretwork come along once.
        std::error_code ec;
        fs::path now = fs::u8path(plat_->ConfigDir()), old = fs::u8path(plat_->OldConfigDir());
        if (!old.empty() && !fs::exists(now, ec) && fs::exists(old / "state.json", ec)) {
            fs::create_directories(now, ec);
            fs::copy(old, now, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
        }
    }
    statePath_ = u8(fs::u8path(plat_->ConfigDir()) / "state.json");
    state_ = LoadState(statePath_);
    std::string err;
    const auto& sf = plat_->SoundFont();
    if (plat_->Audio()) {
        audio_ = player_.Open(sf.data(), sf.size(), err);
        if (!audio_) message("No sound: " + err, true);
    } else {
        player_.OpenOffline(sf.data(), sf.size());
    }
    player_.SetClick(state_.metronome);
    player_.SetCountIn(state_.countIn);
    player_.SetMasterVolume(state_.masterVolume);
    soundFontApply();
    Rescan();
    setTitle();
}

void App::Rescan() {
    auto dirs = libraryDirs();
#ifdef __EMSCRIPTEN__
    // No threads in the browser: scanned on the frame after (a few files).
    scan_ = std::async(std::launch::deferred, [dirs] { return ScanTabs(dirs); });
#else
    scan_ = std::async(std::launch::async, [dirs] { return ScanTabs(dirs); });
#endif
    scanned_ = false;
}

bool App::removable(const std::string& path) const {
    // Only the app's own copies, on a phone or tablet: elsewhere a tab is
    // the user's own file in their own folder, for their file manager.
    if (!plat_->TouchFirst()) return false;
    for (const auto& d : libraryDirs())
        if (!d.empty() && path.size() > d.size() && path.compare(0, d.size(), d) == 0 && (path[d.size()] == '/' || path[d.size()] == '\\')) return true;
    return false;
}

void App::removeTab(const std::string& path) {
    std::error_code ec;
    fs::remove(fs::u8path(path), ec);
    if (ec) {
        message("Couldn't remove it", true);
        return;
    }
    state_.recent.erase(std::remove(state_.recent.begin(), state_.recent.end(), path), state_.recent.end());
    files_.erase(std::remove_if(files_.begin(), files_.end(), [&](const TabFile& f) { return f.path == path; }), files_.end());
    message("Removed " + u8(fs::u8path(path).stem()));
}

void App::ReopenLast() {
    if (loaded_ || !state_.songOpen || state_.recent.empty()) return;
    std::error_code ec;
    if (fs::exists(fs::u8path(state_.recent[0]), ec)) Open(state_.recent[0]);
}

void App::EnteredBackground() {
    if (player_.Playing()) player_.Pause();
    if (player_.TestClick()) setDelayTest(false);
    player_.SetIdle(true);
    // (No frame runs off screen to see it's stopped: told now.)
    if (awake_) {
        awake_ = false;
        plat_->PlayingChanged(false);
    }
    storeFileState();
    SaveSettings();
}

App::~App() {
    storeFileState();
    SaveSettings();
}

void App::SaveSettings() {
    state_.songOpen = loaded_ && !state_.recent.empty() && state_.recent[0] == path_;
    storeFileState();
    SaveState(state_, statePath_);
}

void App::SetScale(float s) {
    if (s <= 0) s = 1;
    if (std::fabs(s - scale_) > 0.001f) {
        scale_ = s;
        fontsDirty_ = true;
        layoutDirty_ = true;
    }
}

void App::ReloadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 1;
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x0100, 0x024F, 0x0370, 0x03FF, 0x0400, 0x04FF, 0x2000, 0x206F,
                                     0x2190, 0x21FF, 0x2200, 0x22FF, 0x2669, 0x266F, 0};
    std::string regular = plat_->FontFile(false), bold = plat_->FontFile(true);
    auto load = [&](const std::string& file, float size) -> ImFont* {
        ImFont* f = nullptr;
        if (!file.empty() && fs::exists(fs::u8path(file))) f = io.Fonts->AddFontFromFileTTF(file.c_str(), size, &cfg, ranges);
        if (!f) {
            ImFontConfig d;
            d.SizePixels = size;
            f = io.Fonts->AddFontDefault(&d);
        }
        // Symbols the main font may lack (Segoe UI has no ♩) come from
        // the system's symbol font, merged in.
        std::string sym = plat_->SymbolFontFile();
        if (!sym.empty() && fs::exists(fs::u8path(sym))) {
            static const ImWchar symRanges[] = {0x2190, 0x21FF, 0x2669, 0x266F, 0};
            ImFontConfig mcfg = cfg;
            mcfg.MergeMode = true;
            io.Fonts->AddFontFromFileTTF(sym.c_str(), size, &mcfg, symRanges);
        }
        return f;
    };
    ui_ = load(regular, std::round(15 * scale_));
    bold_ = load(bold.empty() ? regular : bold, std::round(15 * scale_));
    title_ = load(bold.empty() ? regular : bold, std::round(24 * scale_));
    scoreFont_ = load(regular, kScoreFontBake * std::max(1.0f, scale_));
    scoreBold_ = load(bold.empty() ? regular : bold, kScoreFontBake * std::max(1.0f, scale_));
    {
        // Only what a note can say (digits, x, brackets), so a big size
        // costs little atlas.
        static const ImWchar digits[] = {0x0020, 0x007E, 0};
        ImFontConfig hc;
        hc.OversampleH = 1;
        hc.OversampleV = 1;
        std::string f = bold.empty() ? regular : bold;
        float size = std::round(72 * std::max(1.0f, scale_));
        const auto& face = plat_->HighwayFont();
        highwaySmall_ = nullptr;
        if (!face.empty()) {
            hc.FontDataOwnedByAtlas = false;
            highwayFont_ = io.Fonts->AddFontFromMemoryTTF(const_cast<uint8_t*>(face.data()), int(face.size()), size, &hc, digits);
            // The same face small, for gems far off and the fret numbers,
            // so the numbers don't change typeface as they come near.
            highwaySmall_ = io.Fonts->AddFontFromMemoryTTF(const_cast<uint8_t*>(face.data()), int(face.size()),
                                                           kScoreFontBake * std::max(1.0f, scale_), &hc, digits);
        } else
            highwayFont_ = !f.empty() && fs::exists(fs::u8path(f)) ? io.Fonts->AddFontFromFileTTF(f.c_str(), size, &hc, digits) : nullptr;
    }
    ImFontConfig mc;
    mc.FontDataOwnedByAtlas = false;
    mc.OversampleH = 1;
    mc.OversampleV = 1;
    static const ImWchar musicRanges[] = {0xE030, 0xE0FF, 0xE1D0, 0xE1EF, 0xE220, 0xE26F, 0xE4A0, 0xE4FF,
                                          0xE520, 0xE54F, 0xE566, 0xE567, 0xE610, 0xE62F, 0};
    music_ = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(kBravura), int(kBravuraSize), kMusicBake, &mc,
                                            musicRanges);
    io.Fonts->Build();
    io.FontDefault = ui_;
    fontsDirty_ = false;
    appliedScale_ = 0;  // restyle at the new scale
}

bool App::InCaption(float x, float y) const {
    return y < captionH_ && x < captionButtonsX_ && !ImGui::IsAnyItemHovered();
}

bool App::Animating() const {
    return player_.Playing() || dragging_ || moving_ || (now_ - toastAt_ < 4.5) || (scan_.valid() && !scanned_) || lyricsState_ == LyricsSearching || soundFontBusy();
}

void App::message(const std::string& text, bool error) {
    toast_ = text;
    toastError_ = error;
    toastAt_ = now_;
}

void App::setTitle() {
    std::string t = "Shredline";
    if (loaded_) {
        std::string name = score_.title.empty() ? u8(fs::u8path(path_).stem()) : score_.title;
        if (!score_.artist.empty()) name = score_.artist + " \xE2\x80\x93 " + name;
        t = (modified() ? "\xE2\x80\xA2 " : "") + name + " \xE2\x80\x94 Shredline";
    }
    plat_->SetTitle(t);
}

// --- opening and saving ---

void App::loadRecording() {
    player_.SetRecording(nullptr, Player::kRate, 0);
    if (!score_.recording || score_.recording->wem.empty()) return;
    WemAudio a;
    std::string err;
    if (!DecodeWem(score_.recording->wem, plat_->WemCodebooks(), a, err) || a.channels < 1 || a.pcm.empty()) {
        message("Couldn't play this song's recording: " + (err.empty() ? std::string("no audio") : err), true);
        return;
    }
    std::vector<int16_t> stereo;
    if (a.channels == 2) stereo = std::move(a.pcm);
    else {
        // Mono doubled, or the first two of more.
        stereo.resize(a.Frames() * 2);
        for (size_t f = 0; f < a.Frames(); f++) {
            stereo[2 * f] = a.pcm[f * size_t(a.channels)];
            stereo[2 * f + 1] = a.pcm[f * size_t(a.channels) + (a.channels > 1 ? 1 : 0)];
        }
    }
    auto pcm = std::make_shared<const std::vector<int16_t>>(Resample(stereo, a.rate, Player::kRate));
    player_.SetRecording(pcm, Player::kRate, score_.recording->offset);
}

bool App::Open(const std::string& path, const StartAt& at) {
    if (loaded_ && modified()) {
        after_ = After::Open;
        afterPath_ = path;
        savePromptRequested_ = true;
        return false;
    }
    std::vector<uint8_t> bytes;
    if (!readFile(path, bytes)) {
        message("Couldn't read " + u8(fs::u8path(path).filename()), true);
        return false;
    }
    Score s;
    try {
        s = LoadScore(bytes);
    } catch (const std::exception& e) {
        message(u8(fs::u8path(path).filename()) + ": " + e.what(), true);
        return false;
    }
    if (s.tracks.empty() || s.masterBars.empty()) {
        message(u8(fs::u8path(path).filename()) + " has no music in it", true);
        return false;
    }
    storeFileState();
    player_.Pause();
    score_ = std::move(s);
    bytes_ = std::move(bytes);
    loadRecording();
    path_ = path;
    loaded_ = true;
    hist_.Clear();
    savedVersion_ = hist_.Version();
    caret_ = Caret();
    editMode_ = false;
    vs_ = ViewState();
    vs_.badBars = BadBars(score_);
    state_.Touch(path_);
    restoreFileState(at);
    loadLocalRecording();
    loadSequence(false);
    // Opened at a bar: playing starts there too.
    if (at.bar > 1 && at.bar <= score_.Bars()) seekTick(score_.masterBars[size_t(at.bar - 1)].start);
    lyricsOnOpen();
    layoutDirty_ = true;
    setTitle();
    SaveSettings();
    // Edits to a .gp3–5 or .gpx were saved as a .gp beside it: say so, as
    // this is the unedited original.
    if (!view_.savedAs.empty()) {
        std::error_code ec;
        if (fs::exists(fs::u8path(view_.savedAs), ec))
            message("This is the original; your edits are in " + u8(fs::u8path(view_.savedAs).filename()));
    }
    return true;
}

void App::Drop(const std::vector<std::string>& paths) {
    for (const auto& p : paths)
        if (IsAudioFile(p)) {
            attachRecording(p);
            return;
        }
    for (const auto& p : paths)
        if (IsTabFile(p)) {
            Open(p);
            return;
        }
    if (!paths.empty()) message("Shredline can't open that: it reads tabs, MIDI and Rocksmith files, and recordings to play along with", true);
}

void App::defaultTracks(int track) {
    view_.tracks.clear();
    const Track& t = score_.tracks[size_t(track)];
    ViewTrack v;
    v.track = track;
    v.standard = t.Percussion() || t.Main().tuning.empty() || (t.Main().showStandard && !t.Main().showTab);
    v.tab = !v.standard || t.Main().showTab;
    if (t.Main().showStandard && t.Main().showTab) v.standard = v.tab = true;
    view_.tracks.push_back(v);
}

void App::restoreFileState(const StartAt& at) {
    auto it = state_.files.find(path_);
    view_ = it != state_.files.end() ? it->second : FileState();
    // A song with its recording starts with the recording alone (the
    // first time it has one): the tracks are there to solo or unmute.
    if (player_.HasRecording() && !view_.mix.count(-1)) {
        view_.mix[-1] = Mix();
        for (size_t t = 0; t < score_.tracks.size(); t++) view_.mix[int(t)].mute = true;
    }
    // Drop tracks the file no longer has.
    view_.tracks.erase(std::remove_if(view_.tracks.begin(), view_.tracks.end(),
                                      [&](const ViewTrack& v) { return v.track < 0 || v.track >= int(score_.tracks.size()); }),
                       view_.tracks.end());
    if (at.track > 0 && at.track <= int(score_.tracks.size())) defaultTracks(at.track - 1);
    if (view_.tracks.empty()) defaultTracks(0);
    if (at.highway >= 0 && at.highway < kHighwayStyles) {
        view_.highway = true;
        state_.highwayStyle = HighwayStyle(at.highway);
        if (at.track > 0) view_.highwayTrack = at.track - 1;
    }
    speed_ = view_.speed;
    player_.SetSpeed(speed_);
    transpose_ = view_.transpose;
    player_.SetTranspose(transpose_);
    rampOn_ = view_.ramp;
    rampStart_ = view_.rampStart;
    rampStep_ = view_.rampStep;
    rampTarget_ = view_.rampTarget;
    FitLoops(score_, view_.loops);
    player_.SetRest(view_.rest, view_.restBars);
    loop_ = view_.looping;
    vs_.hasSelection = view_.hasLoop && view_.loopTo > view_.loopFrom;
    vs_.selFrom = view_.loopFrom;
    vs_.selTo = view_.loopTo;
    int total = score_.masterBars.back().start + score_.masterBars.back().Duration();
    if (vs_.selTo > total) vs_.hasSelection = false;
    wantScrollY_ = view_.scroll;
    caret_.track = view_.tracks[0].track;
    if (at.loopFrom > 0 && at.loopTo >= at.loopFrom && at.loopTo <= score_.Bars()) {
        const auto& a = score_.masterBars[size_t(at.loopFrom - 1)];
        const auto& b = score_.masterBars[size_t(at.loopTo - 1)];
        setSelection(a.start, b.start + b.Duration());
        loop_ = true;
    }
    if (at.bar > 0 && at.bar <= score_.Bars()) {
        caret_.bar = at.bar - 1;
        wantScrollY_ = -1;
        followSystem_ = -2;  // scroll to it once laid out
    }
}

void App::storeFileState() {
    if (!loaded_) return;
    view_.speed = speed_;
    view_.looping = loop_;
    view_.transpose = transpose_;
    view_.ramp = rampOn_;
    view_.rampStart = rampStart_;
    view_.rampStep = rampStep_;
    view_.rampTarget = rampTarget_;
    view_.hasLoop = vs_.hasSelection;
    view_.loopFrom = vs_.selFrom;
    view_.loopTo = vs_.selTo;
    view_.scroll = scoreScrollY_;
    view_.used = state_.files[path_].used;
    state_.files[path_] = view_;
}

std::string App::savePath() const {
    fs::path p = fs::u8path(path_);
    if (lowerExt(path_) == ".gp") return path_;
    fs::path out = p;
    out.replace_extension(".gp");
    std::error_code ec;
    if (fs::exists(out, ec)) out = p.parent_path() / fs::u8path(u8(p.stem()) + " (edited).gp");
    return u8(out);
}

bool App::save() {
    if (!loaded_) return false;
    std::string out = savePath();
    std::vector<uint8_t> data = WriteGp(score_, &bytes_);
    if (data.empty()) {
        message("Couldn't write the file", true);
        return false;
    }
    std::error_code ec;
    // Nothing is written over without a copy of how it was first: the
    // original .gp, or an edited copy saved in an earlier session.
    if (fs::exists(fs::u8path(out), ec)) {
        std::string bak = out + ".bak";
        if (!fs::exists(fs::u8path(bak), ec) && !fs::copy_file(fs::u8path(out), fs::u8path(bak), ec)) {
            message("Couldn't back up " + u8(fs::u8path(out).filename()) + ", so it wasn't saved", true);
            return false;
        }
    }
    if (!writeFile(out, data)) {
        message("Couldn't save " + u8(fs::u8path(out).filename()), true);
        return false;
    }
    bool moved = out != path_;
    if (moved) {
        // From now on this is the file: carry the view over to it, and
        // remember on the original where its edits went.
        storeFileState();
        state_.files[path_].savedAs = out;
        state_.files[out] = state_.files[path_];
        state_.files[out].savedAs.clear();
        view_.savedAs.clear();
        path_ = out;
        state_.Touch(path_);
    }
    bytes_ = data;
    savedVersion_ = hist_.Version();
    plat_->Saved(out, data);
    message("Saved " + u8(fs::u8path(out).filename()));
    setTitle();
    return true;
}

void App::RequestClose() {
    if (loaded_ && modified()) {
        after_ = After::Quit;
        savePromptRequested_ = true;
        return;
    }
    SaveSettings();
    plat_->Quit();
}

// --- selection and view ---

void App::setSelection(int from, int to) {
    if (to <= from) {
        clearSelection();
        return;
    }
    vs_.hasSelection = true;
    vs_.selFrom = from;
    vs_.selTo = to;
    applyRange();
}

void App::clearSelection() {
    vs_.hasSelection = false;
    applyRange();
}

void App::relayout(float width) {
    // A new zoom keeps the music at the anchor (the fingers of a pinch,
    // else the top of the view) where it was: its bar, and how far down
    // its line.
    int anchorBar = -1;
    float anchorFrac = 0;
    const float anchorY = zoomAnchorY_ >= 0 ? zoomAnchorY_ : 0;
    zoomAnchorY_ = -1;
    if (!view_.horizontal && layoutZoom_ > 0 && layoutZoom_ != state_.zoom && scoreScrollY_ > 0) {
        const float y = scoreScrollY_ + anchorY - headerHeight() * layoutZoom_ / state_.zoom;
        for (const System& sys : layout_.systems)
            if (y < sys.y + sys.height) {
                anchorBar = sys.first;
                anchorFrac = sys.height > 0 ? std::clamp((y - sys.y) / sys.height, 0.0f, 1.0f) : 0;
                break;
            }
    }
    LayoutOptions o;
    o.tracks = view_.tracks;
    o.width = width;
    o.scale = state_.zoom * scale_;
    o.horizontal = view_.horizontal;
    layout_ = LayoutScore(score_, o);
    // Bars that don't add up, in the tracks shown.
    std::vector<int> shown;
    for (const auto& vt : view_.tracks) shown.push_back(vt.track);
    vs_.badBars = BadBars(score_, &shown);
    layoutWidth_ = width;
    layoutZoom_ = state_.zoom;
    layoutDirty_ = false;
    if (const int si = anchorBar >= 0 ? layout_.SystemOf(anchorBar) : -1; si >= 0) {
        const System& sys = layout_.systems[size_t(si)];
        wantScrollY_ = std::max(0.0f, headerHeight() + sys.y + anchorFrac * sys.height - anchorY);
    }
}

float App::headerHeight() const {
    if (view_.horizontal) return 10 * scale_;
    float k = state_.zoom * scale_;
    float h = 22 * k;
    h += 34 * k;  // title
    if (!score_.subtitle.empty()) h += 20 * k;
    if (!score_.artist.empty() || !score_.album.empty()) h += 22 * k;
    if (loaded_ && !creditsText().empty()) h += 26 * k;
    return h + 10 * k;
}

void App::ensureVisible(int bar, bool center) {
    int si = layout_.SystemOf(bar);
    if (si < 0) return;
    const System& sys = layout_.systems[size_t(si)];
    float top = headerHeight() + sys.y, bottom = top + sys.height;
    if (view_.horizontal) {
        const BarBox* b = layout_.Box(bar);
        if (!b) return;
        if (b->x < scoreScrollX_ || b->x + b->w > scoreScrollX_ + scoreViewW_ || center)
            wantScrollX_ = std::max(0.0f, b->x - scoreViewW_ * 0.2f);
        return;
    }
    if (top < scoreScrollY_ || bottom > scoreScrollY_ + scoreViewH_ || center)
        wantScrollY_ = std::max(0.0f, top - std::min(scoreViewH_ * 0.15f, 60 * scale_));
}

ViewTrack App::defaultView(int t) const {
    const Track& tr = score_.tracks[size_t(t)];
    ViewTrack v;
    v.track = t;
    v.standard = tr.Percussion() || tr.Main().tuning.empty() || tr.Main().showStandard;
    v.tab = !tr.Percussion() && !tr.Main().tuning.empty() && tr.Main().showTab;
    if (!v.standard && !v.tab) v.tab = true;
    // Keep the notation chosen for the tracks shown now.
    for (const auto& o : view_.tracks) {
        const Track& ot = score_.tracks[size_t(o.track)];
        if (ot.Percussion() || ot.Main().tuning.empty() || tr.Percussion() || tr.Main().tuning.empty()) continue;
        v.standard = o.standard;
        v.tab = o.tab;
        break;
    }
    return v;
}

void App::showOnly(int t) {
    if (t < 0 || t >= int(score_.tracks.size())) return;
    ViewTrack v = defaultView(t);
    for (const auto& o : view_.tracks)
        if (o.track == t) v = o;
    if (view_.tracks.size() > 1) multiBefore_ = view_.tracks;
    view_.tracks = {v};
    caret_.track = t;
    caret_.staff = 0;
    ClampCaret(score_, caret_);
    layoutDirty_ = true;
    const Track& tr = score_.tracks[size_t(t)];
    message(tr.name.empty() ? "Track " + std::to_string(t + 1) : tr.name);
}

void App::toggleMultitrack() {
    if (view_.tracks.size() > 1) {
        showOnly(caret_.track);
        return;
    }
    std::vector<ViewTrack> all = multiBefore_;
    if (all.size() < 2) {
        all.clear();
        for (int t = 0; t < int(score_.tracks.size()); t++) all.push_back(defaultView(t));
    }
    view_.tracks = all;
    layoutDirty_ = true;
}

void App::setNotation(int mode) {
    for (auto& v : view_.tracks) {
        const Track& tr = score_.tracks[size_t(v.track)];
        if (tr.Percussion() || tr.Main().tuning.empty()) continue;
        v.tab = mode != 2;
        v.standard = mode != 0;
    }
    layoutDirty_ = true;
}

// --- editing ---

bool App::edit(const std::function<bool()>& op) {
    hist_.Before(score_, caret_);
    bool ok = op();
    hist_.Commit(ok, caret_);
    if (ok) afterEdit();
    return ok;
}

void App::afterEdit() {
    vs_.badBars = BadBars(score_);
    layoutDirty_ = true;
    loadSequence(true);
    setTitle();
}

// --- the frame ---

void App::Frame() {
    now_ = ImGui::GetTime();
    moving_ = false;  // set again by whatever is still easing this frame
    if (appliedTheme_ != state_.theme || appliedScale_ != scale_ || appliedTouch_ != touch_) {
        ApplyStyle(state_.theme, scale_, touch_);
        appliedTheme_ = state_.theme;
        appliedScale_ = scale_;
        appliedTouch_ = touch_;
    }
    if (scan_.valid() && !scanned_ && scan_.wait_for(std::chrono::seconds(0)) != std::future_status::timeout) {
        files_ = scan_.get();
        scanned_ = true;
    }
    {
        ImGuiIO& io = ImGui::GetIO();
        touch_ = io.MouseSource == ImGuiMouseSource_TouchScreen || plat_->TouchFirst();
        const ImVec2 ds = io.DisplaySize;
        compact_ = ds.x < 760 * scale_ || ds.y < 520 * scale_;
        // The first time on a phone the score starts small enough for a
        // line's bars to fit across it.
        if (!state_.zoomSet && ds.x > 0) {
            if (compact_ && std::min(ds.x, ds.y) < 520 * scale_) state_.zoom = 0.7f;
            state_.zoomSet = true;
        }
    }
    if (plat_->TouchFirst()) {
        // On a phone: the sound output stops a few seconds after the last
        // sound (for the battery), and the screen stays on only while playing.
        if (player_.Playing() || player_.TestClick()) lastSound_ = now_;
        else if (now_ - lastSound_ > 5) player_.SetIdle(true);
        if (awake_ != player_.Playing()) {
            awake_ = player_.Playing();
            plat_->PlayingChanged(awake_);
        }
    }
    if (!ImGui::GetIO().MouseDown[0]) heldTip_ = 0;
    speedRamp();
    lyricsPoll();
    soundFontPoll();
    keys();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    // Clear of a phone's camera cutout and rounded corners: the band above
    // takes the toolbar's top colour, the rest the window's.
    const ImVec4 safe = plat_->SafeArea();
    if (safe.y > 0)
        ImGui::GetBackgroundDrawList()->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + safe.y),
                                                      U32(PaletteOf(state_.theme).raised));
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + safe.x, vp->Pos.y + safe.y));
    ImGui::SetNextWindowSize(ImVec2(vp->Size.x - safe.x - safe.z, vp->Size.y - safe.y - safe.w));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::Begin("Shredline", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    // Full screen has no title bar: nothing to drag, and its buttons gone.
    if (plat_->FullScreen()) captionH_ = 0;
    else titleBar();
    toolbar();
    // (A phone on its side hasn't the height for the song's map.)
    if (loaded_ && score_.Bars() > 1 && ImGui::GetIO().DisplaySize.y >= 520 * scale_) overview();
    float bodyH = ImGui::GetContentRegionAvail().y - kStatusH * scale_;
    float mixerW = state_.mixerOpen && loaded_ ? kMixerW * scale_ : 0;
    float avail = ImGui::GetContentRegionAvail().x;
    // In a narrow window the mixer goes over the score rather than
    // squeezing it to a bar a line.
    bool overlay = mixerW > 0 && avail - mixerW < 640 * scale_;
    ImVec2 bodyAt = ImGui::GetCursorScreenPos();
    ImVec2 scoreSize(avail - (overlay ? 0 : mixerW), bodyH);
    if (loaded_ && view_.highway) highwayView(scoreSize);
    else if (loaded_) scoreView(scoreSize);
    else emptyState(scoreSize);
    if (mixerW > 0) {
        if (overlay) {
            mixerW = std::min(mixerW, avail);
            ImGui::SetCursorScreenPos(ImVec2(bodyAt.x + avail - mixerW, bodyAt.y));
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(bodyAt.x + avail - mixerW - 1, bodyAt.y), ImVec2(bodyAt.x + avail, bodyAt.y + bodyH),
                                                      U32(PaletteOf(state_.theme).border));
        } else {
            ImGui::SameLine(0, 0);
        }
        mixer(ImVec2(mixerW, bodyH));
    }
    // (Right under the body: the spacing after it would push the status
    // bar off the bottom.)
    ImGui::SetCursorScreenPos(ImVec2(bodyAt.x, bodyAt.y + bodyH));
    statusBar();
    ImGui::End();

    if (openRequested_) {
        // Tabs copied in from outside since (a phone's folder): looked for
        // again, the list so far kept meanwhile.
        if (plat_->TouchFirst() && scanned_) Rescan();
        ImGui::OpenPopup("Open a tab");
        openRequested_ = false;
        query_.clear();
        openSel_ = 0;
    }
    openDialog();
    if (savePromptRequested_) {
        ImGui::OpenPopup("Save changes?");
        savePromptRequested_ = false;
    }
    savePrompt();
    goToBar();
    if (helpRequested_) {
        ImGui::OpenPopup("Keyboard");
        helpRequested_ = false;
        helpOpenedFrame_ = ImGui::GetFrameCount();
    }
    helpSheet();
    if (settingsRequested_) {
        ImGui::OpenPopup("Settings");
        settingsRequested_ = false;
    }
    settingsWindow();
    lyricsWindow();
    syncWindow();
    toast();
    touchPan();
}

}  // namespace fw
