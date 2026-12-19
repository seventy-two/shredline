// The player: a soundfont synth (TinySoundFont) fed by a Sequence on the
// audio thread (miniaudio), over the whole song or a looped range, at any
// speed, through a mixer that changes as it plays.
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "backing.h"
#include "sequence.h"

struct tsf;

namespace fw {

// How a track is mixed: on top of the file's own volume and pan.
struct Mix {
    float volume = 1;  // 0–1.5, times the file's
    float pan = -1;    // 0 left … 1 right; < 0 keeps the file's
    bool mute = false, solo = false;
};

class Player {
public:
    Player();
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    // Open loads the soundfont (an .sf2 in memory, which must outlive the
    // player) and opens the default audio output.
    bool Open(const void* sf2, size_t size, std::string& err);
    // OpenOffline loads the soundfont without a sound output, for tests
    // and tools that call Render themselves.
    bool OpenOffline(const void* sf2, size_t size);

    // LoadSoundFont reads an .sf2 file (a UTF-8 path) into a synth to
    // swap in with UseSynth; it can run on any thread. Null if the file
    // can't be read as a soundfont.
    static tsf* LoadSoundFont(const std::string& path);
    static tsf* LoadSoundFont(const void* sf2, size_t size);  // from memory: the bytes needn't last
    static void CloseSoundFont(tsf* synth);  // one not used after all
    // UseSynth plays with a synth from LoadSoundFont from now on, taking
    // it over; what's sounding stops, and playing carries on.
    void UseSynth(tsf* synth);

    // Load replaces what's played, stopping first; mixes are kept by track.
    void Load(Sequence seq);
    // Reload swaps in a rebuilt sequence (after an edit) at a place in it,
    // carrying on playing with no count-in and keeping the loop count.
    void Reload(Sequence seq, double sec);

    void Play();
    // PlayWithLeadIn plays, starting with this many seconds of the
    // recording alone from before where playing is (the song's intro
    // ahead of the tab's first bar, say); Position waits there meanwhile.
    void PlayWithLeadIn(double sec);
    void Pause();
    bool Playing() const { return playing_; }
    // SetIdle stops the sound output while there's nothing to hear (a
    // phone's battery), or starts it again; Play and the test click start
    // it themselves.
    void SetIdle(bool idle);
    // Seek moves to a time in the song (seconds at full speed).
    void Seek(double sec);

    // SetRange plays [from, to) and, if loop, round again; to ≤ from
    // means the whole song.
    void SetRange(double from, double to, bool loop);
    void SetSpeed(double s);  // 1 is the tab's tempo
    void SetClick(bool on);   // the metronome
    void SetCountIn(bool on); // a bar of clicks before playing from a stop
    // SetRest puts a rest between a loop's rounds: `count` beats, or bars
    // if `bars`, of the bar the loop starts in (Sequence::RestSec); 0 for
    // none. Its beats click if the count-in or the metronome is on.
    void SetRest(int count, bool bars);
    void SetTranspose(int semitones);
    void SetMix(int track, const Mix& m);
    // SetRecording gives a recording to play along (16-bit stereo frames at
    // rate; none to stop), offset its time at the song's 0 s; it's kept
    // through Load. SetRecordingMix sets its volume and mute (a solo
    // track silences it, as it does the other tracks).
    void SetRecording(std::shared_ptr<const std::vector<int16_t>> pcm, int rate, double offset);
    void SetRecordingMix(const Mix& m);
    bool HasRecording() const { return hasRecording_; }
    void SetMasterVolume(float v);

    // Position is where playing is, in seconds into the song at full
    // speed; during a count-in it stays where playing will start.
    double Position() const { return pos_; }
    bool CountingIn() const { return countIn_ > 0; }
    bool LeadingIn() const { return leadIn_ > 0; }
    // RecordingTime is where in the recording the audio thread has got
    // to, in its seconds (ahead of what's heard by the output's latency).
    double RecordingTime() const { return recPos_; }
    // Resting is how much is left of a rest between a loop's rounds, in
    // song seconds; 0 when not in one. Position waits at the loop's start.
    double Resting() const { return rest_; }
    // Latency is how long after the audio thread renders a moment it's
    // heard: the sound output's buffering, in seconds (0 when muted).
    double Latency() const;
    // Loops counts the times round the range since playing started.
    int Loops() const { return loops_; }

    // SetTestClick starts or stops a steady click, one every kTestBeat
    // seconds, for setting the sound delay by ear; it sounds only while
    // nothing is playing. TestClock is how long it has run, in seconds as
    // rendered: there's a click at every whole beat of it.
    void SetTestClick(bool on);
    bool TestClick() const { return testOn_; }
    double TestClock() const { return testClock_; }
    static constexpr double kTestBeat = 0.6;

    // Render fills out with interleaved stereo frames; the audio thread's
    // work, public for tests and tools.
    void Render(float* out, unsigned frames);

    static constexpr int kRate = 44100;

private:
    void setupChannels();
    void silence();
    void seekLocked(double sec);
    void applyMix(int channel);
    bool audible(int channel) const;
    const Mix* mixOf(int channel) const;
    void apply(const Event& e);

    struct Device;
    std::unique_ptr<Device> dev_;
    tsf* synth_ = nullptr;
    std::mutex mu_;
    Sequence seq_;
    size_t next_ = 0, nextClick_ = 0;
    std::atomic<double> pos_{0};
    std::atomic<int> loops_{0};
    std::atomic<bool> playing_{false};
    std::atomic<double> countIn_{0};  // seconds of count-in left
    std::atomic<double> leadIn_{0};   // seconds of the recording's lead-in left
    std::atomic<double> recPos_{0};
    double countBeat_ = 0.5;          // its beat length
    int countBeats_ = 0, countDone_ = 0;
    // The rest between a loop's rounds: what's asked for, and the one
    // being counted through (seconds left, its beats, a bar's beats).
    int restCount_ = 0;
    bool restBars_ = false;
    std::atomic<double> rest_{0};
    double restBeat_ = 0.5;
    int restBeats_ = 0, restDone_ = 0, restBar_ = 4;
    double speed_ = 1;
    double from_ = 0, to_ = 0;
    bool loop_ = false, click_ = false, countInOn_ = false;
    int transpose_ = 0;
    float master_ = 1;
    std::vector<Mix> mix_;  // by track
    Backing backing_;
    double recOffset_ = 0;
    Mix recMix_;
    std::atomic<bool> hasRecording_{false};
    std::vector<float> autoVolume_, autoPan_, expression_;  // by channel slot: the file's, as it changes
    std::atomic<bool> testOn_{false};  // the delay test's click
    std::atomic<double> testClock_{0};
    double testNext_ = 0;  // when its next click is due, on testClock_
};

}  // namespace fw
