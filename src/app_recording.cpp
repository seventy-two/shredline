// Playing along with a recording of the song from a file: adding one,
// warping the tab's timing to it, and the window for syncing the two by
// tapping out the bars and nudging.
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>

#include "app_internal.h"
#include "imgui_internal.h"

namespace fw {

namespace {

// Time as m:ss.cc (minutes and seconds, to a hundredth); negative is
// before the recording starts.
std::string clockOf(double sec) {
    char buf[32];
    const bool neg = sec < 0;
    sec = std::fabs(sec);
    int m = int(sec / 60);
    std::snprintf(buf, sizeof buf, "%s%d:%05.2f", neg ? "-" : "", m, sec - 60 * m);
    return buf;
}

}  // namespace

bool App::decodeRecording(const std::string& path, std::string& err) {
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in) {
        err = "it isn't there any more";
        return false;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto pcm = std::make_shared<std::vector<int16_t>>();
    if (!DecodeAudio(bytes, Player::kRate, *pcm, err)) return false;
    recPcm_ = std::move(pcm);
    return true;
}

void App::loadLocalRecording() {
    recPcm_.reset();
    tapper_.Cancel();
    if (score_.recording || view_.recording.empty()) return;
    std::string err;
    if (!decodeRecording(view_.recording, err))
        message("Couldn't play the recording " + u8(fs::u8path(view_.recording).filename()) + ": " + err, true);
}

void App::attachRecording(const std::string& path) {
    if (!loaded_) {
        message("Open a tab first, then add its recording");
        return;
    }
    if (score_.recording) {
        message("This song has its own recording already", true);
        return;
    }
    std::string err;
    player_.Pause();
    if (!decodeRecording(path, err)) {
        message("Couldn't read " + u8(fs::u8path(path).filename()) + ": " + err, true);
        return;
    }
    const bool first = view_.recording.empty();
    // Another file's sync wouldn't fit this one; the same file's does.
    if (fs::u8path(path).filename() != fs::u8path(view_.recording).filename()) view_.sync.clear();
    view_.recording = path;
    if (first) {
        // As with a Rocksmith song: the recording alone to start with,
        // the tracks there to unmute.
        view_.mix[-1] = Mix();
        for (size_t t = 0; t < score_.tracks.size(); t++) view_.mix[int(t)].mute = true;
    }
    loadSequence(true);
    applyMix();
    SaveSettings();
    syncRequested_ = true;
}

void App::removeRecording() {
    tapper_.Cancel();
    player_.Pause();
    recPcm_.reset();
    view_.recording.clear();
    view_.sync.clear();
    view_.mix.erase(-1);
    for (size_t t = 0; t < score_.tracks.size(); t++) view_.mix[int(t)].mute = false;
    player_.SetRecording(nullptr, Player::kRate, 0);
    loadSequence(true);
    applyMix();
    SaveSettings();
}

void App::syncSequence() {
    if (!recPcm_) {
        songStarts_.clear();
        recTimes_.clear();
        songPlays_.clear();
        return;
    }
    // The song's plays by the tab's own tempo: this sequence's, unless it's
    // a loop's of its own.
    const std::vector<Play>* plays = &seq_.plays;
    Sequence song;
    if (!selOrder_.empty()) {
        song = BuildSequence(score_);
        plays = &song.plays;
    }
    songStarts_.clear();
    songPlays_.clear();
    std::map<std::pair<int, int>, int> index;
    for (const auto& p : *plays) {
        index[{p.bar, p.occurrence}] = int(songStarts_.size());
        songStarts_.push_back(p.sec);
        songPlays_.push_back({p.bar, p.occurrence});
    }
    if (!plays->empty()) songStarts_.push_back(plays->back().endSec);
    recTimes_ = RecTimes(songStarts_, view_.sync);
    std::vector<int> map;
    for (const auto& p : seq_.plays) {
        auto it = index.find({p.bar, p.occurrence});
        map.push_back(it == index.end() ? -1 : it->second);
    }
    WarpSequence(seq_, map, recTimes_);
    player_.SetRecording(recPcm_, Player::kRate, recTimes_.empty() ? 0 : recTimes_[0]);
}

void App::applySync() {
    // Where the recording is now stays where it is.
    const double rec = player_.Position() + (recTimes_.empty() ? 0 : recTimes_[0]);
    loadSequence(true);
    if (!recTimes_.empty()) player_.Seek(std::clamp(rec - recTimes_[0], 0.0, seq_.length));
    SaveSettings();
}

void App::startTapping(int bar) {
    if (!recPcm_ || seq_.plays.empty()) return;
    // Tapping goes by the song's own order, not a loop's.
    if (!selOrder_.empty() || loop_) {
        loop_ = false;
        vs_.hasSelection = false;
        loadSequence(true);
    }
    int play = -1;
    for (size_t i = 0; i < songPlays_.size(); i++)
        if (songPlays_[i].first == bar - 1) {
            play = int(i);
            break;
        }
    if (play < 0) return;
    tapper_.Start(play, songStarts_, recTimes_);
    tapNote_.clear();
    // Start a couple of bars ahead (four seconds at least), so the beat's
    // in your ears before the first tap; before the tab's start that's
    // the recording alone.
    const double at = seq_.plays[size_t(play)].sec;
    double lead = 0;
    for (int i = play - 1; i >= 0 && i >= play - 2; i--) lead += seq_.plays[size_t(i)].endSec - seq_.plays[size_t(i)].sec;
    if (play < 2) lead = std::max(lead, (seq_.plays[0].endSec - seq_.plays[0].sec) * (2 - play));
    lead = std::max(lead, 4.0);
    player_.Pause();
    if (at - lead >= 0) {
        player_.Seek(at - lead);
        player_.Play();
    } else {
        player_.Seek(0);
        player_.PlayWithLeadIn(std::min(lead - at, (recTimes_.empty() ? 0 : recTimes_[0]) + at));
    }
}

void App::tap() {
    if (!tapper_.Active()) return;
    // The moment heard, in the recording: what's been played, less the
    // sound's way to the ears.
    const double heard = player_.RecordingTime() - (player_.Latency() + state_.audioDelay / 1000.0) * speed_;
    const int expected = tapper_.Next();
    const int got = tapper_.Tap(heard);
    tapFlash_ = now_;
    if (got < 0) tapNote_ = tapper_.Count() == 0 ? "" : "That one was too soon after the last, so it's left out";
    else if (got > expected) tapNote_ = got - expected == 1 ? "Skipped a bar you missed" : "Skipped " + std::to_string(got - expected) + " bars you missed";
    else tapNote_.clear();
}

void App::finishTapping() {
    if (!tapper_.Active()) return;
    auto taps = tapper_.Finish();
    if (taps.empty()) return;
    view_.sync = Merge(view_.sync, taps);
    applySync();
}

void App::addRecordingClicked() {
    std::string path;
    if (plat_->PickAudio(path) && !path.empty()) attachRecording(path);
}

void App::syncWindow() {
    const char* kName = "Sync with the recording";
    if (syncRequested_) {
        ImGui::OpenPopup(kName);
        syncRequested_ = false;
        tapBar_ = 1;
        // From the bar playing, if it's past the start.
        if (!seq_.plays.empty()) {
            int p = seq_.PlayAt(player_.Position());
            if (p > 0) tapBar_ = seq_.plays[size_t(p)].bar + 1;
        }
    }
    const float k = scale_;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    popupFade(kName);
    const float in = eased_[ImHashStr(kName)];
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x / 2, vp->Pos.y + vp->Size.y / 2 - 10 * (1 - in) * k), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(vp->Size.x - 16 * k, vp->Size.y - 16 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24 * k, 20 * k));
    if (!ImGui::BeginPopupModal(kName, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::PopStyleVar();
        popupClosed(kName);
        if (tapper_.Active()) finishTapping();
        return;
    }
    ImGui::PopStyleVar();
    popupBegun(kName);
    const Palette& p = PaletteOf(state_.theme);
    const float width = std::min(500 * k, vp->Size.x - 16 * k - 48 * k);
    auto note = [&](const std::string& text) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    };
    auto heading = [&](const char* text) {
        ImGui::Dummy(ImVec2(0, 4 * k));
        ImGui::PushFont(bold_);
        ImGui::TextUnformatted(text);
        ImGui::PopFont();
    };
    ImGui::PushFont(title_);
    ImGui::TextUnformatted(kName);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(width, 2 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6 * k, 7 * k));
    bool close = false;

    if (!recPcm_) {
        note(score_.recording ? "This song plays with its own recording." : "There's no recording for this tab.");
        if (ImGui::Button("Close")) close = true;
    } else {
        const double length = double(recPcm_->size() / 2) / Player::kRate;
        ImGui::TextUnformatted((u8(fs::u8path(view_.recording).filename()) + "   " + clockOf(length).substr(0, clockOf(length).size() - 3)).c_str());
        const double start = recTimes_.empty() ? 0 : recTimes_[0];
        if (view_.sync.empty())
            note("Not synced yet: the tab's bar 1 is taken to start with the recording.");
        else {
            int lo = view_.sync.front().play, hi = view_.sync.back().play;
            auto barOf = [&](int play) { return play >= 0 && play < int(songPlays_.size()) ? songPlays_[size_t(play)].first + 1 : 0; };
            note("Synced at " + std::to_string(view_.sync.size()) + (view_.sync.size() == 1 ? " bar" : " bars") +
                 (view_.sync.size() > 1 ? ", from bar " + std::to_string(barOf(lo)) + " to bar " + std::to_string(barOf(hi)) : ", bar " + std::to_string(barOf(lo))) +
                 ". The tab starts " + clockOf(start) + " into the recording.");
        }

        heading("Tap along");
        const bool tapping = tapper_.Active();
        if (!tapping) {
            note(std::string(touch_ ? "Tap the Tap button" : "Tap T, or the Tap button,") +
                 " on the first beat of each bar as the recording plays. A few bars at the start "
                 "will do for a steady band; tap on through where it speeds up or slows down. Tapping bars again replaces them.");
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Start at bar");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110 * k);
            ImGui::InputInt("##tapbar", &tapBar_);
            tapBar_ = std::clamp(tapBar_, 1, std::max(1, score_.Bars()));
            ImGui::SameLine();
            if (ImGui::Button("Start tapping")) startTapping(tapBar_);
        } else {
            const int next = tapper_.Next();
            const int bar = next < int(songPlays_.size()) ? songPlays_[size_t(next)].first + 1 : score_.Bars();
            std::string now = player_.LeadingIn() || (tapper_.Count() == 0 && player_.Playing()) ? "Get ready: tap bar " + std::to_string(bar) + "'s first beat"
                                                                                                   : "Next: bar " + std::to_string(bar);
            now += "   ·   " + std::to_string(tapper_.Count()) + " tapped";
            ImGui::TextUnformatted(now.c_str());
            // The Tap button flashes with each tap.
            const float flash = float(std::clamp(1.0 - (now_ - tapFlash_) / 0.25, 0.0, 1.0));
            ImGui::PushStyleColor(ImGuiCol_Button, Mixed(p.frame, p.accent, 0.35f + 0.65f * flash));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Mixed(p.frame, p.accent, 0.5f + 0.5f * flash));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, p.accent);
            if (ImGui::Button(touch_ ? "Tap##tap" : "Tap (T)##tap", ImVec2(width, 56 * k))) tap();
            ImGui::PopStyleColor(3);
            if (!tapNote_.empty()) note(tapNote_);
            if (ImGui::Button(touch_ ? "Done##tapdone" : "Done (Esc or Space)##tapdone")) {
                player_.Pause();
                finishTapping();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                tapper_.Cancel();
                player_.Pause();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_T, false)) tap();
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
                player_.Pause();
                finishTapping();
            }
            // Playing stopped (the song's end, or Space): the taps so far are kept.
            if (!player_.Playing()) finishTapping();
        }

        heading("Check it");
        note("Play with the metronome to hear the tab's beats against the recording; nudge if the clicks are early or late.");
        if (ImGui::Button(player_.Playing() ? "Pause" : "Play", ImVec2(90 * k, 0)) && !tapping) togglePlay();
        ImGui::SameLine();
        bool click = state_.metronome;
        if (ImGui::Checkbox("Metronome", &click)) {
            state_.metronome = click;
            player_.SetClick(click);
            SaveSettings();
        }
        ImGui::BeginDisabled(tapping);
        auto nudge = [&](double d) {
            if (view_.sync.empty()) view_.sync.push_back({0, start + d});
            else
                for (auto& pt : view_.sync) pt.rec += d;
            applySync();
        };
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Nudge the tab");
        ImGui::SameLine();
        if (ImGui::Button("10 ms earlier")) nudge(-0.01);
        ImGui::SameLine();
        if (ImGui::Button("10 ms later")) nudge(0.01);
        ImGui::SameLine();
        if (ImGui::Button("50 ms later")) nudge(0.05);
        ImGui::EndDisabled();
        if (!tapping && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Space, false)) togglePlay();

        ImGui::Dummy(ImVec2(0, 6 * k));
        ImGui::BeginDisabled(tapping);
        if (plat_->CanPickAudio()) {
            if (ImGui::Button("Change recording")) addRecordingClicked();
            ImGui::SameLine();
        }
        if (ImGui::Button("Remove recording")) {
            removeRecording();
            close = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(view_.sync.empty());
        if (ImGui::Button("Clear sync")) {
            view_.sync.clear();
            applySync();
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorStartPos().x + width - ImGui::CalcTextSize("Close").x - 2 * ImGui::GetStyle().FramePadding.x);
        if (ImGui::Button("Close")) close = true;
        if (!tapping && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) close = true;
    }
    ImGui::PopStyleVar();
    if (close) {
        if (tapper_.Active()) finishTapping();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    ImGui::PopStyleVar();  // popupFade's
}

}  // namespace fw
