#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <atomic>
#include <vector>

/** One recorded sound. Immutable once published, so any thread may read it. */
struct Sample : public juce::ReferenceCountedObject
{
    using Ptr = juce::ReferenceCountedObjectPtr<Sample>;

    juce::AudioBuffer<float> audio;   // always stereo
    double sampleRate = 44100.0;
    juce::MemoryBlock encoded;        // FLAC copy, made once so that saving a project is cheap
    float encodedGain = 1.0f;         // multiply the decoded FLAC by this to get the original level
};

/** Which part of a Sample plays, and how loud. Positions are in samples from its beginning; ends are exclusive. */
struct Edit
{
    static constexpr int minLength = 64, minLoopLength = 32;
    static constexpr float maxGainDb = 36.0f;   // either way

    int start = 0, end = 0, loopStart = 0, loopEnd = 0;
    int crossfade = 0;      // as requested; see getCrossfade()
    bool loop = false;
    float gainDb = 0.0f;

    static Edit forLength (int numSamples, double sampleRate);

    /** Returns a copy with start and end moved in past any silence or background noise. */
    Edit withSilenceTrimmed (const Sample&) const;

    /** Returns a copy with start <= loopStart < loopEnd <= end, all inside the sample. */
    Edit constrained (int numSamples) const;

    /** The crossfade blends in the audio leading up to loopStart, so it can't be longer than that. */
    int getCrossfade() const { return juce::jmin (crossfade, loopStart, loopEnd - loopStart); }

    float getGain() const    { return juce::Decibels::decibelsToGain (gainDb); }

    // Exact comparison is what's wanted: has anything been changed?
    JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wfloat-equal")
    bool operator== (const Edit&) const = default;
    JUCE_END_IGNORE_WARNINGS_GCC_LIKE
};

/** A recording on a key, and how to play it. */
struct Take
{
    Sample::Ptr sample;
    Edit edit;
};

/** Hold an empty key to record it; hold a filled key to play it. With Settings::addTakes on, holding
    a filled key records another take instead. A key with several takes plays them in turn (round robin).

    Threads:
      audio    process(). Never allocates, frees or blocks.
      worker   turns finished recordings into Samples, and frees unused ones.
      others   clear / save / load / getSample.

    A recording travels: Recorder (audio) -> worker -> model -> audioKeys (audio).
*/
class SamplerEngine : private juce::Thread
{
public:
    static constexpr int    numKeys          = 128;
    static constexpr int    maxTakes         = 8;      // per key
    static constexpr int    numRecorders     = 4;      // how many empty keys can record at once
    static constexpr int    numVoices        = 32;
    static constexpr double maxRecordSeconds = 30.0;
    static constexpr double minRecordSeconds = 0.05;   // ignore accidental taps
    static constexpr float  referenceLevel   = 0.2f;   // about -14 dB
    static constexpr float  silenceThreshold = 0.0003f; // about -70 dB

    enum class KeyState { empty, recording, loaded };
    enum class Notice   { none, tooShort, silent, full };

    struct Settings
    {
        float outputGain     = 1.0f;
        float releaseSeconds = 0.05f;
        bool  oneShot        = false;
        bool  monitorInput   = false;
        bool  allowRecording = true;
        bool  addTakes       = false;
    };

    SamplerEngine();
    ~SamplerEngine() override;

    /** Call while audio is stopped. */
    void prepare (double newSampleRate);

    /** Audio thread. Input is read from, and output written to, the first two channels of buffer. */
    void process (juce::AudioBuffer<float>& buffer, int numInputChannels,
                  const juce::MidiBuffer& midi, const Settings&);

    // Any thread except audio:
    void clear (int note);
    void clearAll();
    void removeTake (int note, const Sample::Ptr&);
    void setEdit (int note, const Sample::Ptr&, const Edit&);   // heard at once, even in notes already playing
    Take getTake (int note, int take) const;

    /** Sets the gain of every take on a key, or on all keys if note is -1, so that they sound equally
        loud: as loud as they can all be with peaks no higher than normalizedPeakDb. */
    struct NormalizeResult { int numTakes = 0, numOutOfRange = 0; };   // out of range: needed more than maxGainDb
    NormalizeResult normalize (int note);
    static constexpr float normalizedPeakDb = -1.0f;

    Sample::Ptr getSample (int note, int take = 0) const        { return getTake (note, take).sample; }
    /** Plays one key's takes on every key, changing the speed to change the pitch. The root key plays
        at the original speed. If the root is empty (or -1), the next key pressed becomes the root. */
    void setPitchAllKeys (bool shouldPitch, int root)   { rootNote = root; pitchAllKeys = shouldPitch; unsaved = true; }
    bool isPitchingAllKeys() const          { return pitchAllKeys.load(); }
    int getRootNote() const                 { return rootNote.load(); }

    void cueTake (int note, int take);                          // makes this the next take to play
    int getNumTakes (int note) const        { return takeCounts[(size_t) note].load(); }
    int getCurrentTake (int note) const     { return currentTakes[(size_t) note].load(); }  // last played or recorded
    KeyState getKeyState (int note) const;
    double getRecordedSeconds (int note) const;
    /** Sounds a sine at this note's pitch until called again with -1. Never records or plays a key. */
    void setReferenceNote (int note)        { referenceNote = note; }
    int getReferenceNote() const            { return referenceNote.load(); }

    int getLastPlayedNote() const           { return lastNote.load(); }
    float takeInputPeak()                   { return inputPeak.exchange (0.0f); }
    Notice takeNotice()                     { return notice.exchange (Notice::none); }
    void save (juce::OutputStream&) const;
    bool load (juce::InputStream&);         // on failure, returns false and changes nothing

    /** A sample set is every key's takes in one file. */
    bool saveSet (const juce::File&);
    bool loadSet (const juce::File&);
    bool hasUnsavedChanges() const          { return unsaved.load(); }   // since the last saveSet / loadSet

    /** Normally done by the worker; public so tests can run it on demand. */
    void commitFinishedRecordings();

private:
    enum class RecorderState { idle, recording, finished };

    struct Recorder
    {
        std::atomic<RecorderState> state { RecorderState::idle };
        std::atomic<int> note { -1 }, length { 0 };
        int generation = 0;
        juce::AudioBuffer<float> audio;
    };

    struct Voice
    {
        Sample::Ptr sample;
        Edit edit;
        int note = -1, sourceKey = -1;       // the key pressed, and the key whose take it plays
        bool held = true, hasLooped = false;
        double position = 0.0, increment = 1.0;
        float gain = 1.0f, velocity = 1.0f, envelope = 1.0f, fadeStep = 0.0f;  // fadeStep > 0 means fading out
        juce::uint32 age = 0;
    };

    struct Takes
    {
        std::array<Take, maxTakes> list;
        int count = 0;

        bool add (const Take&);
        void remove (const Sample::Ptr&);
        Take* find (const Sample::Ptr&);
        bool hasSameSamples (const Takes&) const;
    };

    using Keys = std::array<Takes, numKeys>;

    void run() override;

    bool syncKeys();
    void handleMidi (const juce::MidiMessage&, const Settings&);
    void noteOn (int note, float velocity, const Settings&);
    void noteOff (int note, const Settings&);
    void fadeOut (Voice&, float seconds);
    void renderVoice (Voice&, float* left, float* right, int count, juce::LinearSmoothedValue<float> gain);
    void record (const juce::AudioBuffer<float>&, int numInputChannels, int start, int count);
    void render (juce::AudioBuffer<float>&, int start, int count);
    void renderReference (float* left, float* right, int count, juce::LinearSmoothedValue<float> gain);

    bool isRecorderBusy (int note) const;
    void changeKey (int note, const std::function<void (Takes&)>&);
    bool addTake (int note, const Sample::Ptr&);
    void publishAll (const Keys&);
    void freeUnusedSamples();

    static void encode (Sample&);
    static Sample::Ptr decode (const juce::MemoryBlock&, double sampleRate, float gain);

    double sampleRate = 0.0;
    std::array<Recorder, numRecorders> recorders;
    std::array<Voice, numVoices> voices;
    juce::uint32 voiceCounter = 0;
    juce::LinearSmoothedValue<float> outputGain { 1.0f }, monitorGain { 0.0f }, referenceGain { 0.0f };
    double referencePhase = 0.0, referenceIncrement = 0.0;

    // The key map everyone but the audio thread uses. modelLock is only ever held to
    // swap pointers, and the audio thread only try-locks it.
    mutable juce::SpinLock modelLock;
    Keys model;
    std::atomic<bool> modelChanged { false };
    std::array<std::atomic<int>, numKeys> takeCounts {}, currentTakes {};
    std::array<std::atomic<int>, numKeys> cuedTakes {};   // take number counting from 1, or 0 for none
    std::atomic<bool> unsaved { false };

    Keys audioKeys;                              // the audio thread's own copy of model
    std::array<int, numKeys> nextTake {};        // round robin position, audio thread only

    // Owns a reference to every live Sample, so the audio thread never drops the last one.
    juce::CriticalSection poolLock;
    std::vector<Sample::Ptr> pool;

    juce::CriticalSection commitLock;            // worker vs prepare() and publishAll()
    std::atomic<int> generation { 0 };           // bumped by load/clearAll to drop recordings in progress
    std::atomic<int> lastNote { -1 }, referenceNote { -1 }, rootNote { -1 };
    std::atomic<bool> pitchAllKeys { false };
    std::atomic<float> inputPeak { 0.0f };
    std::atomic<Notice> notice { Notice::none };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SamplerEngine)
};
