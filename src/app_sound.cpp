// The soundfont the songs are played with: Sonivox, small and built in, or
// GeneralUser GS or FluidR3, downloaded from Shredline's site the first
// time and kept in the config folder. Sonivox plays until the one chosen
// is ready.
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>

#include "app_internal.h"

namespace fw {

namespace {

struct SoundFontChoice {
    const char* key;
    const char* name;
    const char* file;  // on the site, under /sf/, and in the config folder; empty if built in
    long long size;    // bytes, to tell a whole download
    const char* about;
};

const SoundFontChoice kSoundFonts[] = {
    {"generaluser", "GeneralUser GS", "GeneralUser-GS.sf2", 32319396,
     "Clear, even instruments and a good drum kit. A 31 MB download, once."},
    {"fluidr3", "FluidR3", "FluidR3_GM.sf2", 148398306, "Larger and warmer, with longer samples. A 142 MB download, once, and more memory."},
    {"sonivox", "Sonivox", "", 0, "Small and built in: nothing to download, but thinner."},
};

const SoundFontChoice* choiceOf(const std::string& key) {
    for (const auto& c : kSoundFonts)
        if (key == c.key) return &c;
    return &kSoundFonts[0];
}

}  // namespace

// A soundfont being fetched and loaded, by whichever thread gets there.
struct SoundFontLoad {
    std::mutex mu;
    std::string key;
    enum Stage { Fetching, ToLoad, Loading, Ready, Failed } stage = Fetching;
    double progress = 0;
    tsf* synth = nullptr;
    bool dropped = false;  // another was chosen: what this loads is closed
    std::string error;

    // done takes a loaded synth (or none, failing), unless it's dropped.
    void done(tsf* t, const std::string& why) {
        std::lock_guard<std::mutex> lock(mu);
        if (dropped) {
            Player::CloseSoundFont(t);
            return;
        }
        synth = t;
        stage = t ? Ready : Failed;
        error = t ? std::string() : why;
    }
};

std::string App::soundFontPath(const std::string& key) const {
    const SoundFontChoice* c = choiceOf(key);
    return u8(fs::u8path(plat_->ConfigDir()) / "soundfonts" / c->file);
}

void App::soundFontApply() {
    const std::string key = state_.soundfont;
    if (sfLoad_) {
        std::lock_guard<std::mutex> lock(sfLoad_->mu);
        if (sfLoad_->key == key) return;  // on its way already
        sfLoad_->dropped = true;
        Player::CloseSoundFont(sfLoad_->synth);
        sfLoad_->synth = nullptr;
    }
    sfLoad_.reset();
    sfFailed_.clear();
    if (key == sfUsing_ || !plat_->Audio()) return;
    const SoundFontChoice* c = choiceOf(key);
    if (!*c->file) {
        // The built-in one, straight away.
        const auto& sf = plat_->SoundFont();
        if (tsf* t = Player::LoadSoundFont(sf.data(), sf.size())) {
            player_.UseSynth(t);
            sfUsing_ = key;
        }
        return;
    }
    auto load = std::make_shared<SoundFontLoad>();
    load->key = key;
    sfLoad_ = load;
    const std::string path = soundFontPath(key);
    const bool threads = plat_->Threads();
    // Load the file: on another thread where there are threads, or next
    // frame here.
    auto loadFile = [load, path, threads] {
        if (!threads) {
            std::lock_guard<std::mutex> lock(load->mu);
            load->stage = SoundFontLoad::ToLoad;
            return;
        }
        {
            std::lock_guard<std::mutex> lock(load->mu);
            load->stage = SoundFontLoad::Loading;
        }
        load->done(Player::LoadSoundFont(path), "it isn't a soundfont that can be read");
    };
    std::error_code ec;
    if (fs::file_size(fs::u8path(path), ec) == std::uintmax_t(c->size) && !ec) {
        if (threads) std::thread(loadFile).detach();
        else loadFile();
        return;
    }
    fs::create_directories(fs::u8path(path).parent_path(), ec);
    plat_->FetchFile(
        plat_->Services() + "/sf/" + c->file, path,
        [load](double p) {
            std::lock_guard<std::mutex> lock(load->mu);
            load->progress = std::clamp(p, 0.0, 1.0);
        },
        [load, loadFile](bool ok) {
            if (!ok) return load->done(nullptr, "it couldn't be downloaded. Are you online?");
            loadFile();
        });
}

void App::soundFontPoll() {
    if (!sfLoad_) return;
    auto load = sfLoad_;
    SoundFontLoad::Stage stage;
    {
        std::lock_guard<std::mutex> lock(load->mu);
        stage = load->stage;
    }
    if (stage == SoundFontLoad::ToLoad) {
        // In a browser: here, after a frame or two saying so.
        if (sfLoadFrames_++ < 2) return;
        sfLoadFrames_ = 0;
        load->done(Player::LoadSoundFont(soundFontPath(load->key)), "it isn't a soundfont that can be read");
        SaveSettings();  // in a browser, keeps the download
        return;
    }
    if (stage == SoundFontLoad::Ready) {
        tsf* t;
        {
            std::lock_guard<std::mutex> lock(load->mu);
            t = load->synth;
            load->synth = nullptr;
        }
        player_.UseSynth(t);
        sfUsing_ = load->key;
        sfLoad_.reset();
        return;
    }
    if (stage == SoundFontLoad::Failed) {
        std::string why;
        {
            std::lock_guard<std::mutex> lock(load->mu);
            why = load->error;
        }
        sfFailed_ = load->key;
        sfError_ = why;
        // A bad file is fetched again next time.
        std::error_code ec;
        if (why.find("read") != std::string::npos) fs::remove(fs::u8path(soundFontPath(load->key)), ec);
        message(std::string(choiceOf(load->key)->name) + ": " + why + " Playing with " + choiceOf(sfUsing_)->name + " meanwhile.", true);
        sfLoad_.reset();
    }
}

bool App::soundFontBusy() const { return sfLoad_ != nullptr; }

void App::soundFontSection(float width) {
    const Palette& p = PaletteOf(state_.theme);
    const float k = scale_;
    // FluidR3 takes a lot of memory once loaded: not offered on a phone
    // or tablet with little of it.
    const int memory = plat_->MemoryMB();
    const bool small = memory > 0 && memory < 4096;
    bool first = true;
    for (int i = 0; i < int(std::size(kSoundFonts)); i++) {
        const SoundFontChoice& c = kSoundFonts[i];
        if (small && std::string(c.key) == "fluidr3" && state_.soundfont != c.key) continue;
        if (!first) ImGui::SameLine(0, 0);
        first = false;
        if (pill((std::string(c.name) + "##sf").c_str(), state_.soundfont == c.key)) {
            state_.soundfont = c.key;
            soundFontApply();
            SaveSettings();
        }
    }
    const SoundFontChoice* chosen = choiceOf(state_.soundfont);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
    ImGui::TextUnformatted(chosen->about);
    if (plat_->TouchFirst() && state_.soundfont == "fluidr3") ImGui::TextUnformatted("On a phone or tablet it can take 400 MB of memory or more.");
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
    // How it's going.
    std::string status;
    double progress = -1;
    if (sfLoad_) {
        std::lock_guard<std::mutex> lock(sfLoad_->mu);
        if (sfLoad_->stage == SoundFontLoad::Fetching) {
            char buf[96];
            std::snprintf(buf, sizeof buf, "Downloading %s\xE2\x80\xA6 %d%%", chosen->name, int(std::lround(sfLoad_->progress * 100)));
            status = buf;
            progress = sfLoad_->progress;
        } else {
            status = std::string("Loading ") + chosen->name + "\xE2\x80\xA6";
        }
        status += std::string(" Playing with ") + choiceOf(sfUsing_)->name + " meanwhile.";
    } else if (sfFailed_ == state_.soundfont) {
        status = std::string("Couldn't use ") + chosen->name + ": " + sfError_;
    } else if (sfUsing_ == state_.soundfont) {
        status = std::string("In use.");
    }
    if (!status.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::TextUnformatted(status.c_str());
        ImGui::PopTextWrapPos();
    }
    if (progress >= 0) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 a = ImGui::GetCursorScreenPos();
        const float h = 4 * k;
        dl->AddRectFilled(a, ImVec2(a.x + width, a.y + h), U32(p.frame), h / 2);
        dl->AddRectFilled(a, ImVec2(a.x + float(width * progress), a.y + h), U32(p.accent), h / 2);
        ImGui::Dummy(ImVec2(width, h));
    }
    if (!sfLoad_ && sfFailed_ == state_.soundfont) {
        if (ImGui::SmallButton("Try again")) {
            sfFailed_.clear();
            soundFontApply();
        }
    }
}

}  // namespace fw
