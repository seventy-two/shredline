#include "player.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

#define TSF_IMPLEMENTATION
#include "tsf/tsf.h"
// miniaudio's implementation is compiled in miniaudio.c.
#include "miniaudio/miniaudio.h"

namespace fw {

struct Player::Device {
    ma_device device{};
    bool open = false, started = false;
};

Player::Player() : dev_(std::make_unique<Device>()) {}

Player::~Player() {
    if (dev_->open) ma_device_uninit(&dev_->device);
    if (synth_) tsf_close(synth_);
}

bool Player::OpenOffline(const void* sf2, size_t size) {
    synth_ = tsf_load_memory(sf2, int(size));
    if (!synth_) return false;
    tsf_set_output(synth_, TSF_STEREO_INTERLEAVED, kRate, -6.0f);
    tsf_set_max_voices(synth_, 384);
    return true;
}

tsf* Player::LoadSoundFont(const std::string& path) {
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in) return nullptr;
    tsf_stream st;
    st.data = &in;
    st.read = [](void* d, void* ptr, unsigned int size) -> int {
        auto& f = *static_cast<std::ifstream*>(d);
        f.read(static_cast<char*>(ptr), std::streamsize(size));
        return int(f.gcount());
    };
    st.skip = [](void* d, unsigned int count) -> int {
        auto& f = *static_cast<std::ifstream*>(d);
        f.seekg(std::streamoff(count), std::ios::cur);
        return f.good() ? 1 : 0;
    };
    tsf* t = tsf_load(&st);
    if (!t) return nullptr;
    tsf_set_output(t, TSF_STEREO_INTERLEAVED, kRate, -6.0f);
    tsf_set_max_voices(t, 384);
    return t;
}

tsf* Player::LoadSoundFont(const void* sf2, size_t size) {
    tsf* t = tsf_load_memory(sf2, int(size));
    if (!t) return nullptr;
    tsf_set_output(t, TSF_STEREO_INTERLEAVED, kRate, -6.0f);
    tsf_set_max_voices(t, 384);
    return t;
}

void Player::CloseSoundFont(tsf* synth) {
    if (synth) tsf_close(synth);
}

void Player::UseSynth(tsf* synth) {
    if (!synth) return;
    tsf* old = nullptr;
    {
        std::lock_guard<std::mutex> lock(mu_);
        old = synth_;
        synth_ = synth;
        setupChannels();
        tsf_channel_set_presetnumber(synth_, kClickChannel, 0, 1);
        tsf_channel_set_volume(synth_, kClickChannel, master_);
        // Volume and pan automation up to here, as a seek does.
        for (size_t i = 0; i < next_ && i < seq_.events.size(); i++) {
            const Event& e = seq_.events[i];
            if (e.type == Event::Program || e.type == Event::Volume || e.type == Event::Pan || e.type == Event::Expression) apply(e);
        }
    }
    if (old) tsf_close(old);
}

bool Player::Open(const void* sf2, size_t size, std::string& err) {
    if (!OpenOffline(sf2, size)) {
        err = "couldn't read the soundfont";
        return false;
    }
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    cfg.sampleRate = kRate;
    cfg.performanceProfile = ma_performance_profile_low_latency;
    cfg.pUserData = this;
    cfg.dataCallback = [](ma_device* d, void* out, const void*, ma_uint32 frames) {
        static_cast<Player*>(d->pUserData)->Render(static_cast<float*>(out), frames);
    };
    if (ma_device_init(nullptr, &cfg, &dev_->device) != MA_SUCCESS) {
        err = "couldn't open the sound output";
        return false;
    }
    dev_->open = true;
    if (ma_device_start(&dev_->device) != MA_SUCCESS) {
        err = "couldn't start the sound output";
        return false;
    }
    dev_->started = true;
    return true;
}

void Player::SetIdle(bool idle) {
    // (Never under mu_: starting waits on the audio thread, which takes it.)
    if (!dev_->open || dev_->started == !idle) return;
    if (idle) {
        ma_device_stop(&dev_->device);
        dev_->started = false;
    } else {
        dev_->started = ma_device_start(&dev_->device) == MA_SUCCESS;
    }
}

double Player::Latency() const {
    if (!dev_->open) return 0;
    const auto& pb = dev_->device.playback;
    if (pb.internalSampleRate == 0) return 0;
    // Position moves to the end of each buffer as it's rendered; that end is
    // heard after the whole queue of buffers ahead of it plays.
    return double(pb.internalPeriodSizeInFrames) * double(std::max(1u, pb.internalPeriods)) / double(pb.internalSampleRate);
}

const Mix* Player::mixOf(int channel) const {
    for (const auto& c : seq_.channels)
        if (c.channel == channel && c.track >= 0 && c.track < int(mix_.size())) return &mix_[size_t(c.track)];
    return nullptr;
}

void Player::applyMix(int channel) {
    if (!synth_ || channel == kClickChannel) return;
    const Mix* m = mixOf(channel);
    size_t slot = size_t(channel);
    float vol = slot < autoVolume_.size() ? autoVolume_[slot] : 1;
    if (slot < expression_.size()) vol *= expression_[slot];
    float pan = slot < autoPan_.size() ? autoPan_[slot] : 0.5f;
    if (m) {
        vol *= m->volume;
        if (m->pan >= 0) pan = m->pan;
    }
    tsf_channel_set_volume(synth_, channel, std::clamp(vol * master_, 0.0f, 1.5f));
    tsf_channel_set_pan(synth_, channel, std::clamp(pan, 0.0f, 1.0f));
}

void Player::setupChannels() {
    autoVolume_.assign(kClickChannel + 1, 1.0f);
    expression_.assign(kClickChannel + 1, 1.0f);
    autoPan_.assign(kClickChannel + 1, 0.5f);
    for (const auto& c : seq_.channels) {
        if (c.channel == kClickChannel) {
            tsf_channel_set_presetnumber(synth_, c.channel, 0, 1);
            tsf_channel_set_volume(synth_, c.channel, master_);
            continue;
        }
        if (c.drums) tsf_channel_set_presetnumber(synth_, c.channel, c.program, 1);
        else if (!tsf_channel_set_bank_preset(synth_, c.channel, c.bank, c.program))
            tsf_channel_set_presetnumber(synth_, c.channel, c.program, 0);
        tsf_channel_set_filtercap(synth_, c.channel, c.kind == kMutedNotes ? kMutedFilter : 0);
        autoVolume_[size_t(c.channel)] = c.volume;
        autoPan_[size_t(c.channel)] = c.pan;
        tsf_channel_set_pitchrange(synth_, c.channel, float(kWheelRange));
        tsf_channel_set_pitchwheel(synth_, c.channel, 8192);
        tsf_channel_set_tuning(synth_, c.channel, c.drums ? 0.0f : float(transpose_));
        applyMix(c.channel);
    }
}

void Player::silence() {
    if (!synth_) return;
    for (const auto& c : seq_.channels) {
        tsf_channel_note_off_all(synth_, c.channel);
        tsf_channel_set_pitchwheel(synth_, c.channel, 8192);
    }
}

void Player::Load(Sequence seq) {
    std::lock_guard<std::mutex> lock(mu_);
    playing_ = false;
    silence();
    seq_ = std::move(seq);
    int tracks = 0;
    for (const auto& c : seq_.channels) tracks = std::max(tracks, c.track + 1);
    mix_.resize(size_t(tracks));
    from_ = to_ = 0;
    loops_ = 0;
    countIn_ = 0;
    rest_ = 0;
    if (synth_) setupChannels();
    seekLocked(0);
}

void Player::Reload(Sequence seq, double sec) {
    std::lock_guard<std::mutex> lock(mu_);
    silence();
    seq_ = std::move(seq);
    int tracks = 0;
    for (const auto& c : seq_.channels) tracks = std::max(tracks, c.track + 1);
    mix_.resize(size_t(tracks));
    if (synth_) setupChannels();
    seekLocked(sec);
}

void Player::seekLocked(double sec) {
    silence();
    leadIn_ = 0;
    backing_.Reset();
    sec = std::clamp(sec, 0.0, seq_.length);
    auto byTime = [](const Event& e, double t) { return e.time < t; };
    next_ = size_t(std::lower_bound(seq_.events.begin(), seq_.events.end(), sec, byTime) - seq_.events.begin());
    nextClick_ = size_t(std::lower_bound(seq_.clicks.begin(), seq_.clicks.end(), sec, byTime) - seq_.clicks.begin());
    // Instrument and mixer changes before here still hold.
    if (synth_) {
        setupChannels();
        for (size_t i = 0; i < next_; i++) {
            const Event& e = seq_.events[i];
            if (e.type == Event::Program || e.type == Event::Volume || e.type == Event::Pan || e.type == Event::Expression) apply(e);
        }
    }
    pos_ = sec;
}

void Player::SetRecording(std::shared_ptr<const std::vector<int16_t>> pcm, int rate, double offset) {
    std::lock_guard<std::mutex> lock(mu_);
    backing_.Set(std::move(pcm), rate);
    recOffset_ = offset;
    hasRecording_ = !backing_.Empty();
}

void Player::SetRecordingMix(const Mix& m) {
    std::lock_guard<std::mutex> lock(mu_);
    recMix_ = m;
}

void Player::Seek(double sec) {
    std::lock_guard<std::mutex> lock(mu_);
    seekLocked(sec);
    countIn_ = 0;
    rest_ = 0;
}

void Player::Play() {
    SetIdle(false);
    std::lock_guard<std::mutex> lock(mu_);
    if (playing_ || seq_.length <= 0) return;
    double end = to_ > from_ ? to_ : seq_.length;
    if (pos_ >= end - 1e-6 || pos_ < from_ - 1e-6) seekLocked(from_);
    loops_ = 0;
    rest_ = 0;
    if (countInOn_) {
        // A bar's beats at the tempo where playing starts.
        seq_.BarBeats(pos_, countBeats_, countBeat_);
        countDone_ = 0;
        countIn_ = countBeats_ * countBeat_;
    }
    playing_ = true;
}

void Player::PlayWithLeadIn(double sec) {
    Play();
    std::lock_guard<std::mutex> lock(mu_);
    if (!playing_ || backing_.Empty() || sec <= 0) return;
    countIn_ = 0;
    leadIn_ = sec;
    backing_.Reset();
}

void Player::Pause() {
    std::lock_guard<std::mutex> lock(mu_);
    playing_ = false;
    countIn_ = 0;
    leadIn_ = 0;
    rest_ = 0;
    silence();
}

void Player::SetRange(double from, double to, bool loop) {
    std::lock_guard<std::mutex> lock(mu_);
    // A rest before the old range's start isn't one before the new one's.
    if (std::max(0.0, from) != from_) rest_ = 0;
    from_ = std::max(0.0, from);
    to_ = to;
    loop_ = loop;
}

void Player::SetSpeed(double s) {
    std::lock_guard<std::mutex> lock(mu_);
    speed_ = std::clamp(s, 0.1, 2.0);
}

void Player::SetClick(bool on) {
    std::lock_guard<std::mutex> lock(mu_);
    click_ = on;
    if (!on && synth_) tsf_channel_note_off_all(synth_, kClickChannel);
}

void Player::SetCountIn(bool on) {
    std::lock_guard<std::mutex> lock(mu_);
    countInOn_ = on;
}

void Player::SetRest(int count, bool bars) {
    std::lock_guard<std::mutex> lock(mu_);
    restCount_ = std::max(0, count);
    restBars_ = bars;
}

void Player::SetTestClick(bool on) {
    if (on) SetIdle(false);
    std::lock_guard<std::mutex> lock(mu_);
    testOn_ = on;
    testClock_ = 0;
    testNext_ = 0;
    if (!synth_) return;
    if (on) {
        // The click's channel may not be set up yet: no song need be loaded.
        tsf_channel_set_presetnumber(synth_, kClickChannel, 0, 1);
        tsf_channel_set_volume(synth_, kClickChannel, master_);
    } else if (!playing_) {
        tsf_channel_note_off_all(synth_, kClickChannel);
    }
}

void Player::SetTranspose(int semitones) {
    std::lock_guard<std::mutex> lock(mu_);
    transpose_ = semitones;
    if (!synth_) return;
    for (const auto& c : seq_.channels)
        if (!c.drums && c.channel != kClickChannel) tsf_channel_set_tuning(synth_, c.channel, float(semitones));
}

void Player::SetMix(int track, const Mix& m) {
    std::lock_guard<std::mutex> lock(mu_);
    if (track < 0) return;
    if (size_t(track) >= mix_.size()) mix_.resize(size_t(track) + 1);
    mix_[size_t(track)] = m;
    if (!synth_) return;
    for (const auto& c : seq_.channels) {
        if (c.channel == kClickChannel) continue;
        applyMix(c.channel);
        if (!audible(c.channel)) tsf_channel_note_off_all(synth_, c.channel);
    }
}

void Player::SetMasterVolume(float v) {
    std::lock_guard<std::mutex> lock(mu_);
    master_ = std::clamp(v, 0.0f, 1.5f);
    if (!synth_) return;
    for (const auto& c : seq_.channels) applyMix(c.channel);
    tsf_channel_set_volume(synth_, kClickChannel, master_);
}

bool Player::audible(int channel) const {
    if (channel == kClickChannel) return click_;
    bool anySolo = false;
    for (const auto& m : mix_) anySolo |= m.solo;
    const Mix* m = mixOf(channel);
    if (!m) return !anySolo;
    if (m->mute) return false;
    return !anySolo || m->solo;
}

void Player::apply(const Event& e) {
    switch (e.type) {
    case Event::Off: tsf_channel_note_off(synth_, e.channel, e.key); break;
    case Event::Wheel: tsf_channel_set_pitchwheel(synth_, e.channel, e.wheel); break;
    case Event::Program: {
        bool drums = false;
        for (const auto& c : seq_.channels)
            if (c.channel == e.channel) drums = c.drums;
        if (!drums) tsf_channel_set_presetnumber(synth_, e.channel, e.key, 0);
        tsf_channel_set_pitchrange(synth_, e.channel, float(kWheelRange));
        tsf_channel_set_tuning(synth_, e.channel, drums ? 0.0f : float(transpose_));
        applyMix(e.channel);
        break;
    }
    case Event::Volume:
        if (size_t(e.channel) < autoVolume_.size()) autoVolume_[size_t(e.channel)] = e.velocity;
        applyMix(e.channel);
        break;
    case Event::Pan:
        if (size_t(e.channel) < autoPan_.size()) autoPan_[size_t(e.channel)] = e.velocity;
        applyMix(e.channel);
        break;
    case Event::Expression:
        if (size_t(e.channel) < expression_.size()) expression_[size_t(e.channel)] = e.velocity;
        applyMix(e.channel);
        break;
    case Event::On:
        if (audible(e.channel)) tsf_channel_note_on(synth_, e.channel, e.key, e.velocity);
        break;
    }
}

void Player::Render(float* out, unsigned frames) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!synth_) {
        std::memset(out, 0, sizeof(float) * 2 * frames);
        return;
    }
    const unsigned kBlock = 64;
    while (frames > 0) {
        unsigned n = std::min(frames, kBlock);
        double recAt = 0;  // where the recording plays from in this block, if it does
        bool recOn = false;
        if (playing_) {
            double step = double(n) / kRate * speed_;
            if (leadIn_ > 0) {
                // The recording alone, up to where playing is.
                recAt = pos_ - leadIn_;
                recOn = true;
                leadIn_ = leadIn_ - step;
                if (leadIn_ <= 0) leadIn_ = 0;
            } else if (countIn_ > 0) {
                // Count-in clicks: always heard, the metronome or not.
                double elapsed = countBeats_ * countBeat_ - countIn_;
                while (countDone_ < countBeats_ && countDone_ * countBeat_ <= elapsed + step) {
                    tsf_channel_note_on(synth_, kClickChannel, countDone_ == 0 ? 76 : 77, countDone_ == 0 ? 1.0f : 0.75f);
                    countDone_++;
                }
                countIn_ = countIn_ - step;
                if (countIn_ <= 0) {
                    countIn_ = 0;
                    tsf_channel_note_off_all(synth_, kClickChannel);
                }
            } else if (rest_ > 0) {
                // A rest between a loop's rounds: counted like a count-in if
                // that or the metronome is on, each bar's first beat marked.
                double elapsed = restBeats_ * restBeat_ - rest_;
                while (restDone_ < restBeats_ && restDone_ * restBeat_ <= elapsed + step) {
                    bool first = restDone_ % std::max(1, restBar_) == 0;
                    if (click_ || countInOn_) tsf_channel_note_on(synth_, kClickChannel, first ? 76 : 77, first ? 1.0f : 0.75f);
                    restDone_++;
                }
                rest_ = rest_ - step;
                if (rest_ <= 0) {
                    rest_ = 0;
                    tsf_channel_note_off_all(synth_, kClickChannel);
                }
            } else {
                double pos = pos_;
                double end = to_ > from_ ? std::min(to_, seq_.length) : seq_.length;
                // A range set ahead of or behind the playhead starts it at
                // the range.
                if (to_ > from_ && (pos > end + 1e-6 || pos < from_ - 1e-6)) {
                    seekLocked(from_);
                    pos = from_;
                }
                recAt = pos;
                recOn = true;
                double stop = std::min(pos + step, end);
                while (next_ < seq_.events.size() && seq_.events[next_].time < stop) apply(seq_.events[next_++]);
                while (nextClick_ < seq_.clicks.size() && seq_.clicks[nextClick_].time < stop) {
                    const Event& e = seq_.clicks[nextClick_++];
                    if (e.type == Event::Off) tsf_channel_note_off(synth_, e.channel, e.key);
                    else if (click_) tsf_channel_note_on(synth_, e.channel, e.key, e.velocity);
                }
                pos = stop;
                if (pos >= end - 1e-9) {
                    loops_++;
                    if (loop_ && to_ > from_) {
                        seekLocked(from_);
                        pos = from_;
                        if (restCount_ > 0) {
                            // Round again after a rest, at the tempo it starts at.
                            seq_.BarBeats(from_, restBar_, restBeat_);
                            restBeats_ = restCount_ * (restBars_ ? restBar_ : 1);
                            restDone_ = 0;
                            rest_ = restBeats_ * restBeat_;
                        }
                    } else {
                        playing_ = false;
                        silence();
                    }
                }
                pos_ = pos;
            }
        } else if (testOn_) {
            // The delay test: a click at every beat of its own clock.
            const double t = testClock_, step = double(n) / kRate;
            while (testNext_ < t + step) {
                tsf_channel_note_on(synth_, kClickChannel, 76, 1.0f);
                testNext_ += kTestBeat;
            }
            testClock_ = t + step;
        }
        tsf_render_float(synth_, out, int(n), 0);
        if (recOn) recPos_ = recAt + recOffset_ + double(n) / kRate * speed_;
        if (recOn && !backing_.Empty()) {
            bool solo = false;
            for (const auto& m : mix_) solo |= m.solo;
            if (!recMix_.mute && (recMix_.solo || !solo)) backing_.Render(out, n, recAt + recOffset_, speed_, recMix_.volume * master_);
        }
        // A soft knee above 0.8, so dense passages round off instead of clipping.
        for (unsigned k = 0; k < 2 * n; k++) {
            float x = out[k], a = std::fabs(x);
            if (a > 0.8f) out[k] = std::copysign(0.8f + 0.2f * std::tanh((a - 0.8f) / 0.2f), x);
        }
        out += 2 * n;
        frames -= n;
    }
}

}  // namespace fw
