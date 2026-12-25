#include "SamplerEngine.h"
#include <limits>
#include <numeric>

namespace
{
    // Saved data starts with "HLS" and a version digit:
    // 1: recordings only, 2: adds edits, 3: adds one sample on all keys, 4: adds gain
    constexpr int   stateMagic     = 0x534c48;
    constexpr int   stateVersion   = 4;
    constexpr float edgeFadeSecs   = 0.003f;     // removes clicks at the ends of a recording, and at trim points
    constexpr float quickFadeSecs  = 0.005f;     // retriggers and cleared keys

    /** 4-point Hermite interpolation, for playing at a rate other than the recorded one. */
    float readInterpolated (const float* data, int length, double position)
    {
        const auto i = (int) position;
        const auto t = (float) (position - i);

        if (t == 0.0f)
            return data[i];

        const auto at = [&] (int n) { return n >= 0 && n < length ? data[n] : 0.0f; };
        const float a = at (i - 1), b = at (i), c = at (i + 1), d = at (i + 2);
        const float c1 = 0.5f * (c - a);
        const float c2 = a - 2.5f * b + 2.0f * c - 0.5f * d;
        const float c3 = 0.5f * (d - a) + 1.5f * (b - c);
        return ((c3 * t + c2) * t + c1) * t + b;
    }
}

//==============================================================================
Edit Edit::forLength (int numSamples, double sampleRate)
{
    // Start the loop part-way in, which skips the attack and leaves room for a crossfade.
    Edit e;
    e.end = e.loopEnd = numSamples;
    e.loopStart = numSamples / 4;
    e.crossfade = (int) (0.02 * sampleRate);
    return e.constrained (numSamples);
}

Edit Edit::withSilenceTrimmed (const Sample& sample) const
{
    const auto& audio = sample.audio;
    const int length = audio.getNumSamples();
    const int window = juce::jmax (1, (int) (0.005 * sample.sampleRate));
    const int numWindows = (length + window - 1) / window;

    std::vector<float> levels ((size_t) numWindows);
    for (int i = 0; i < numWindows; ++i)
    {
        const int from = i * window, count = juce::jmin (window, length - from);
        levels[(size_t) i] = juce::jmax (audio.getRMSLevel (0, from, count), audio.getRMSLevel (1, from, count));
    }

    // Background noise: the quietest 50 ms. The ends are left out, as they have been faded.
    constexpr int noiseWindows = 10;
    if (numWindows < noiseWindows + 2)
        return *this;

    const auto quietestBefore = [&] (int limit)
    {
        float quietest = std::numeric_limits<float>::max();
        for (int i = 1; i + noiseWindows < limit; ++i)
            quietest = juce::jmin (quietest, std::accumulate (levels.begin() + i, levels.begin() + i + noiseWindows, 0.0f) / noiseWindows);
        return quietest;
    };

    const float noise = quietestBefore (numWindows);

    // Clearly above the noise, but never so high that it cuts into the sound itself. The end gets a
    // lower threshold, to keep natural decays.
    const auto loudest = *std::max_element (levels.begin(), levels.end());
    const auto startLevel = juce::jlimit (loudest * 0.01f,  loudest * 0.1f,  noise * 3.0f);
    auto endLevel         = juce::jlimit (loudest * 0.003f, loudest * 0.03f, noise * 1.5f);

    // Only count sound that lasts, so the click of pressing or releasing a key is trimmed too.
    const auto lasts = [&] (int first, float level)
    {
        int loud = 0;
        for (int i = juce::jmax (0, first); i < juce::jmin (numWindows, first + 6); ++i)
            loud += levels[(size_t) i] > level ? 1 : 0;
        return loud >= 3;
    };

    int first = 0, last = numWindows - 1;
    while (first < numWindows && ! (levels[(size_t) first] > startLevel && lasts (first, startLevel)))
        ++first;

    // What was heard before the sound can only be background noise, so a tail that quiet can go too.
    if (first > noiseWindows + 1)
        endLevel = juce::jmax (endLevel, juce::jmin (loudest * 0.3f, quietestBefore (first) * 1.5f));

    while (last > first && ! lasts (last - 5, endLevel))
        --last;

    if (first >= last)
        return *this;

    // Find the exact onset, then leave room for the short fade-in so it doesn't soften the attack.
    int onset = first * window;
    while (onset < (first + 1) * window && std::abs (audio.getSample (0, onset)) < startLevel
                                        && std::abs (audio.getSample (1, onset)) < startLevel)
        ++onset;

    Edit e (*this);
    e.start = juce::jmax (0, onset - (int) (edgeFadeSecs * sample.sampleRate) - 1);
    e.end = juce::jmin (length, (last + 1) * window);

    if (! loop)
    {
        e.loopStart = e.start + (e.end - e.start) / 4;
        e.loopEnd = e.end;
    }

    return e.constrained (length);
}

Edit Edit::constrained (int numSamples) const
{
    Edit e (*this);
    e.start     = juce::jlimit (0, juce::jmax (0, numSamples - minLength), start);
    e.end       = juce::jlimit (juce::jmin (numSamples, e.start + minLength), numSamples, end);
    e.loopEnd   = juce::jlimit (juce::jmin (e.end, e.start + minLoopLength), e.end, loopEnd);
    e.loopStart = juce::jlimit (e.start, juce::jmax (e.start, e.loopEnd - minLoopLength), loopStart);
    e.crossfade = juce::jlimit (0, numSamples, crossfade);
    e.gainDb    = std::isfinite (gainDb) ? juce::jlimit (-maxGainDb, maxGainDb, gainDb) : 0.0f;
    return e;
}

bool SamplerEngine::Takes::add (const Take& t)
{
    if (count == maxTakes)
        return false;

    list[(size_t) count++] = t;
    return true;
}

void SamplerEngine::Takes::remove (const Sample::Ptr& s)
{
    if (auto* found = find (s))
    {
        std::move (found + 1, list.data() + count, found);
        list[(size_t) --count] = {};
    }
}

Take* SamplerEngine::Takes::find (const Sample::Ptr& s)
{
    for (int i = 0; i < count; ++i)
        if (list[(size_t) i].sample == s)
            return &list[(size_t) i];

    return nullptr;
}

bool SamplerEngine::Takes::hasSameSamples (const Takes& other) const
{
    return count == other.count
        && std::equal (list.begin(), list.begin() + count, other.list.begin(),
                       [] (const Take& x, const Take& y) { return x.sample == y.sample; });
}

//==============================================================================
SamplerEngine::SamplerEngine() : juce::Thread ("Hold Sampler worker")
{
    startThread();
}

SamplerEngine::~SamplerEngine()
{
    stopThread (10000);

    // JUCE polls for the thread's exit rather than joining it, so take its locks once to be
    // certain that everything it wrote is visible before the members are destroyed.
    const juce::ScopedLock commit (commitLock);
    const juce::ScopedLock sl (poolLock);
    pool.clear();
}

void SamplerEngine::run()
{
    while (! threadShouldExit())
    {
        commitFinishedRecordings();
        freeUnusedSamples();
        wait (10);
    }
}

void SamplerEngine::prepare (double newSampleRate)
{
    // Keep anything still being recorded; its key-up may never arrive.
    for (auto& r : recorders)
        if (r.state == RecorderState::recording)
            r.state = RecorderState::finished;

    commitFinishedRecordings();

    const juce::ScopedLock sl (commitLock);

    if (! juce::approximatelyEqual (newSampleRate, sampleRate))
    {
        sampleRate = newSampleRate;

        for (auto& r : recorders)
            r.audio.setSize (2, (int) (sampleRate * maxRecordSeconds));
    }

    for (auto& v : voices)
        v = {};

    nextTake.fill (0);     // so that every bounce plays the takes in the same order

    outputGain.reset (sampleRate, 0.02);
    monitorGain.reset (sampleRate, 0.02);
    referenceGain.reset (sampleRate, 0.02);
    referenceGain.setCurrentAndTargetValue (0.0f);
}

//==============================================================================
// Audio thread

void SamplerEngine::process (juce::AudioBuffer<float>& buffer, int numInputChannels,
                             const juce::MidiBuffer& midi, const Settings& settings)
{
    syncKeys();
    outputGain.setTargetValue (settings.outputGain);
    monitorGain.setTargetValue (settings.monitorInput && numInputChannels > 0 ? 1.0f : 0.0f);

    // Split the block at each MIDI event so recording and playback are sample-accurate.
    int position = 0;
    const int numSamples = buffer.getNumSamples();

    const auto runUntil = [&] (int end)
    {
        if (end > position)
        {
            record (buffer, numInputChannels, position, end - position);
            render (buffer, position, end - position);
            position = end;
        }
    };

    for (const auto metadata : midi)
    {
        runUntil (juce::jlimit (0, numSamples, metadata.samplePosition));
        handleMidi (metadata.getMessage(), settings);
    }

    runUntil (numSamples);
}

bool SamplerEngine::syncKeys()
{
    if (! modelChanged.load())
        return true;

    const juce::SpinLock::ScopedTryLockType lock (modelLock);

    if (! lock.isLocked())
        return false;

    modelChanged = false;

    for (size_t i = 0; i < model.size(); ++i)
    {
        if (! audioKeys[i].hasSameSamples (model[i]))
            nextTake[i] = 0;

        audioKeys[i] = model[i];
    }

    // Update the edits of playing notes, and stop those whose take has been cleared or replaced.
    for (auto& v : voices)
    {
        if (v.sample == nullptr)
            continue;

        if (const auto* take = audioKeys[(size_t) v.sourceKey].find (v.sample))
            v.edit = take->edit;
        else
            fadeOut (v, quickFadeSecs);
    }

    return true;
}

void SamplerEngine::handleMidi (const juce::MidiMessage& m, const Settings& settings)
{
    if (m.isNoteOn())
    {
        noteOn (m.getNoteNumber(), m.getFloatVelocity(), settings);
    }
    else if (m.isNoteOff())
    {
        noteOff (m.getNoteNumber(), settings);
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff())
    {
        for (auto& r : recorders)
            if (r.state == RecorderState::recording)
                r.state = RecorderState::finished;

        for (auto& v : voices)
            if (v.sample != nullptr)
                fadeOut (v, quickFadeSecs);
    }
}

void SamplerEngine::noteOn (int note, float velocity, const Settings& settings)
{
    lastNote = note;

    // Order matters: once a recorder is seen as idle its sample is already in the model, so
    // syncing afterwards guarantees we never treat a key that was just filled as empty.
    for (auto& r : recorders)
        if (const auto state = r.state.load(); state != RecorderState::idle && r.note == note)
            if (state == RecorderState::recording || ! settings.addTakes)
                return;

    const bool pitched = pitchAllKeys;
    int root = pitched ? rootNote.load() : note;
    const bool rootIsBusy = root >= 0 && root != note && isRecorderBusy (root);

    if (! syncKeys())
        return;

    if (root < 0 || (root != note && audioKeys[(size_t) root].count == 0))
    {
        // Nothing to play yet. Wait if it's being recorded now, otherwise let this key be the root.
        if (rootIsBusy || (audioKeys[(size_t) note].count == 0 && ! settings.allowRecording))
            return;

        root = note;
        rootNote = note;
    }

    const auto& takes = audioKeys[(size_t) root];
    const bool shouldRecord = settings.allowRecording && root == note && (takes.count == 0 || settings.addTakes);

    if (! shouldRecord && takes.count > 0)
    {
        auto& next = nextTake[(size_t) root];
        const int cued = cuedTakes[(size_t) root].exchange (0);
        const int take = cued > 0 ? juce::jmin (cued, takes.count) - 1 : next;
        next = (take + 1) % takes.count;
        currentTakes[(size_t) root] = take;
        const auto& [sample, edit] = takes.list[(size_t) take];
        Voice* target = nullptr;

        for (auto& v : voices)
        {
            if (v.sample != nullptr && v.note == note)
                fadeOut (v, quickFadeSecs);

            if (target == nullptr
                || (target->sample != nullptr && (v.sample == nullptr || v.age < target->age)))
                target = &v;
        }

        *target = {};
        target->sample = sample;
        target->edit = edit;
        target->position = edit.start;
        target->gain = edit.getGain();
        target->note = note;
        target->sourceKey = root;
        target->velocity = velocity;
        target->increment = sample->sampleRate / sampleRate * std::exp2 ((note - root) / 12.0);
        target->age = ++voiceCounter;
    }
    else if (shouldRecord && takes.count == maxTakes)
    {
        notice = Notice::full;
    }
    else if (shouldRecord)
    {
        for (auto& r : recorders)
        {
            if (r.state == RecorderState::idle)
            {
                r.note = note;
                r.length = 0;
                r.generation = generation;
                r.state = RecorderState::recording;
                break;
            }
        }
    }
}

bool SamplerEngine::isRecorderBusy (int note) const
{
    return std::any_of (recorders.begin(), recorders.end(),
                        [&] (auto& r) { return r.state != RecorderState::idle && r.note == note; });
}

void SamplerEngine::noteOff (int note, const Settings& settings)
{
    for (auto& r : recorders)
        if (r.state == RecorderState::recording && r.note == note)
            r.state = RecorderState::finished;

    for (auto& v : voices)
    {
        if (v.sample != nullptr && v.note == note)
        {
            v.held = false;

            // A looping note has to stop on release even in one-shot mode, or it never would.
            if (! settings.oneShot || v.edit.loop)
                fadeOut (v, settings.releaseSeconds);
        }
    }
}

void SamplerEngine::fadeOut (Voice& v, float seconds)
{
    const auto step = 1.0f / juce::jmax (1.0f, seconds * (float) sampleRate);
    v.fadeStep = juce::jmax (v.fadeStep, step);
}

void SamplerEngine::record (const juce::AudioBuffer<float>& buffer, int numInputChannels, int start, int count)
{
    if (numInputChannels <= 0)
        return;

    float peak = 0.0f;
    for (int ch = 0; ch < juce::jmin (2, numInputChannels); ++ch)
        peak = juce::jmax (peak, buffer.getMagnitude (ch, start, count));

    if (peak > inputPeak.load())
        inputPeak = peak;

    for (auto& r : recorders)
    {
        if (r.state != RecorderState::recording)
            continue;

        const int length = r.length;
        const int toCopy = juce::jmin (count, r.audio.getNumSamples() - length);

        for (int ch = 0; ch < 2; ++ch)
            r.audio.copyFrom (ch, length, buffer, juce::jmin (ch, numInputChannels - 1), start, toCopy);

        r.length = length + toCopy;

        if (toCopy < count)
            r.state = RecorderState::finished;
    }
}

void SamplerEngine::render (juce::AudioBuffer<float>& buffer, int start, int count)
{
    auto* left  = buffer.getWritePointer (0, start);
    auto* right = buffer.getWritePointer (1, start);

    // The buffer still holds the input here. The processor has already copied mono input to both sides.
    for (int i = 0; i < count; ++i)
    {
        const auto gain = monitorGain.getNextValue();
        left[i]  *= gain;
        right[i] *= gain;
    }

    // Same gain ramp for every voice.
    const auto gainAtStart = outputGain;

    for (auto& v : voices)
        if (v.sample != nullptr)
            renderVoice (v, left, right, count, gainAtStart);

    renderReference (left, right, count, gainAtStart);
    outputGain.skip (count);
}

void SamplerEngine::renderVoice (Voice& v, float* left, float* right, int count, juce::LinearSmoothedValue<float> gain)
{
    const auto& audio = v.sample->audio;
    const auto& edit = v.edit;
    const int length = audio.getNumSamples();
    const auto* sourceL = audio.getReadPointer (0);
    const auto* sourceR = audio.getReadPointer (1);

    // A released one-shot note plays on to its end, even if looping is switched on meanwhile.
    const bool looping = edit.loop && (v.held || v.fadeStep > 0.0f);
    const int loopLength = edit.loopEnd - edit.loopStart;
    const int crossfade = edit.getCrossfade();
    const auto edgeFade = edgeFadeSecs * (float) v.sample->sampleRate;
    const auto targetGain = edit.getGain();
    const auto gainSmoothing = juce::jmin (1.0f, 200.0f / (float) sampleRate);   // about 5 ms

    for (int i = 0; i < count; ++i)
    {
        if (looping && v.position >= edit.loopEnd)
        {
            v.position = edit.loopStart + std::fmod (v.position - edit.loopStart, (double) loopLength);
            v.hasLooped = true;
        }

        if (v.position >= edit.end || v.envelope <= 0.0f)
        {
            v = {};
            return;
        }

        auto l = readInterpolated (sourceL, length, v.position);
        auto r = readInterpolated (sourceR, length, v.position);

        // Towards the loop's end, fade into the audio leading up to its start (at equal power).
        if (const auto into = (float) (v.position - (edit.loopEnd - crossfade)); looping && crossfade > 0 && into > 0.0f)
        {
            const auto angle = juce::MathConstants<float>::halfPi * into / (float) crossfade;
            const auto fadeIn = std::sin (angle), fadeOut = std::cos (angle);
            l = l * fadeOut + fadeIn * readInterpolated (sourceL, length, v.position - loopLength);
            r = r * fadeOut + fadeIn * readInterpolated (sourceR, length, v.position - loopLength);
        }

        v.gain += (targetGain - v.gain) * gainSmoothing;
        auto level = gain.getNextValue() * v.gain * v.velocity * v.envelope;

        // The recording's own ends are already faded.
        if (edit.start > 0 && ! v.hasLooped)
            level *= juce::jlimit (0.0f, 1.0f, (float) (v.position - edit.start) / edgeFade);

        if (edit.end < length && ! looping)
            level *= juce::jmin (1.0f, (float) (edit.end - v.position) / edgeFade);

        left[i]  += level * l;
        right[i] += level * r;
        v.position += v.increment;
        v.envelope -= v.fadeStep;
    }
}

void SamplerEngine::renderReference (float* left, float* right, int count, juce::LinearSmoothedValue<float> gain)
{
    const int note = referenceNote;

    // Once released, keep the last pitch while the tone fades out.
    if (note >= 0)
        referenceIncrement = juce::MathConstants<double>::twoPi
                               * juce::MidiMessage::getMidiNoteInHertz (note) / sampleRate;

    referenceGain.setTargetValue (note >= 0 ? referenceLevel : 0.0f);

    if (! referenceGain.isSmoothing() && note < 0)
    {
        referencePhase = 0.0;
        return;
    }

    for (int i = 0; i < count; ++i)
    {
        const auto s = (float) std::sin (referencePhase) * referenceGain.getNextValue() * gain.getNextValue();
        left[i]  += s;
        right[i] += s;
        referencePhase += referenceIncrement;
    }

    referencePhase = std::fmod (referencePhase, juce::MathConstants<double>::twoPi);
}

//==============================================================================
// Worker

void SamplerEngine::commitFinishedRecordings()
{
    const juce::ScopedLock sl (commitLock);

    for (auto& r : recorders)
    {
        if (r.state != RecorderState::finished)
            continue;

        const int length = r.length;

        if (r.generation == generation)
        {
            if (length < (int) (minRecordSeconds * sampleRate))
            {
                notice = Notice::tooShort;
            }
            else if (r.audio.getMagnitude (0, length) < silenceThreshold)
            {
                notice = Notice::silent;   // leave the key empty rather than filling it with nothing
            }
            else
            {
                Sample::Ptr s = new Sample();
                s->sampleRate = sampleRate;
                s->audio.setSize (2, length);

                for (int ch = 0; ch < 2; ++ch)
                    s->audio.copyFrom (ch, 0, r.audio, ch, 0, length);

                const int fade = juce::jmin (length / 2, (int) (edgeFadeSecs * sampleRate));
                s->audio.applyGainRamp (0, fade, 0.0f, 1.0f);
                s->audio.applyGainRamp (length - fade, fade, 1.0f, 0.0f);

                encode (*s);

                if (! addTake (r.note, s))
                    notice = Notice::full;
            }
        }

        r.state = RecorderState::idle;     // must come after addTake(): see noteOn()
    }
}

bool SamplerEngine::addTake (int note, const Sample::Ptr& sample)
{
    {
        const juce::ScopedLock sl (poolLock);
        pool.push_back (sample);
    }

    const auto edit = Edit::forLength (sample->audio.getNumSamples(), sample->sampleRate).withSilenceTrimmed (*sample);
    bool added = false;
    changeKey (note, [&] (Takes& takes)
    {
        added = takes.add ({ sample, edit });
        currentTakes[(size_t) note] = takes.count - 1;
    });
    return added;
}

void SamplerEngine::changeKey (int note, const std::function<void (Takes&)>& change)
{
    const juce::SpinLock::ScopedLockType lock (modelLock);
    auto& takes = model[(size_t) note];
    change (takes);
    takeCounts[(size_t) note] = takes.count;
    unsaved = true;
    modelChanged = true;
}

void SamplerEngine::publishAll (const Keys& keys)
{
    // Wait for any commit in progress, so it can't add an old recording after the switch.
    const juce::ScopedLock commit (commitLock);

    {
        const juce::ScopedLock sl (poolLock);
        for (auto& takes : keys)
            for (int i = 0; i < takes.count; ++i)
                pool.push_back (takes.list[(size_t) i].sample);
    }

    const juce::SpinLock::ScopedLockType lock (modelLock);
    ++generation;
    model = keys;

    for (size_t i = 0; i < keys.size(); ++i)
    {
        takeCounts[i] = keys[i].count;
        currentTakes[i] = 0;
    }

    unsaved = true;
    modelChanged = true;
}

void SamplerEngine::freeUnusedSamples()
{
    // A count of one means only the pool holds it, and nobody can find it to take another reference.
    const juce::ScopedLock sl (poolLock);
    std::erase_if (pool, [] (const Sample::Ptr& s) { return s->getReferenceCount() == 1; });
}

//==============================================================================
// Other threads

void SamplerEngine::clear (int note)   { changeKey (note, [] (Takes& t) { t = {}; }); }
void SamplerEngine::clearAll()         { publishAll ({}); }

void SamplerEngine::removeTake (int note, const Sample::Ptr& sample)
{
    changeKey (note, [&] (Takes& takes)
    {
        takes.remove (sample);
        currentTakes[(size_t) note] = juce::jlimit (0, juce::jmax (0, takes.count - 1),
                                                    currentTakes[(size_t) note].load());
    });
}

void SamplerEngine::setEdit (int note, const Sample::Ptr& sample, const Edit& edit)
{
    changeKey (note, [&] (Takes& takes)
    {
        if (auto* take = takes.find (sample))
            take->edit = edit.constrained (sample->audio.getNumSamples());
    });
}

/** Loudness in dB of the part of a take that plays, before its gain: the loudest 100 ms, weighted like
    hearing (the K-weighting of ITU-R BS.1770). Shorter sounds count as quieter, as they do to the ear. */
static float measureLoudness (const Take& take)
{
    const auto& [sample, edit] = take;
    const int length = edit.end - edit.start;
    const int blockSize = juce::jmax (1, (int) (0.025 * sample->sampleRate));
    std::vector<double> blockEnergy ((size_t) (length / blockSize + 1));

    for (int ch = 0; ch < 2; ++ch)
    {
        juce::IIRFilter shelf, highPass;
        shelf.setCoefficients (juce::IIRCoefficients::makeHighShelf (sample->sampleRate, 1682.0, 0.707, juce::Decibels::decibelsToGain (4.0f)));
        highPass.setCoefficients (juce::IIRCoefficients::makeHighPass (sample->sampleRate, 38.0, 0.5));
        const auto* data = sample->audio.getReadPointer (ch, edit.start);

        for (int i = 0; i < length; ++i)
        {
            const double x = highPass.processSingleSampleRaw (shelf.processSingleSampleRaw (data[i]));
            blockEnergy[(size_t) (i / blockSize)] += x * x;
        }
    }

    double loudest = 0.0;
    for (size_t i = 0; i < blockEnergy.size(); ++i)
        loudest = juce::jmax (loudest, std::accumulate (blockEnergy.begin() + (int) i,
                                                        blockEnergy.begin() + (int) juce::jmin (i + 4, blockEnergy.size()), 0.0));

    return (float) (10.0 * std::log10 (loudest / (4.0 * blockSize) + 1.0e-12));
}

SamplerEngine::NormalizeResult SamplerEngine::normalize (int note)
{
    struct Item { int note; Take take; float loudness; };
    std::vector<Item> items;
    float target = std::numeric_limits<float>::max();

    for (int n = note < 0 ? 0 : note; n < (note < 0 ? numKeys : note + 1); ++n)
    {
        for (int i = 0; i < getNumTakes (n); ++i)
        {
            const auto take = getTake (n, i);

            if (take.sample == nullptr)
                continue;

            const auto peak = take.sample->audio.getMagnitude (take.edit.start, take.edit.end - take.edit.start);

            if (peak < silenceThreshold)
                continue;

            // The take with the least room to be turned up sets the level for them all.
            const auto room = juce::jmin (Edit::maxGainDb, normalizedPeakDb - juce::Decibels::gainToDecibels (peak));
            items.push_back ({ n, take, measureLoudness (take) });
            target = juce::jmin (target, items.back().loudness + room);
        }
    }

    NormalizeResult result;

    for (auto& [n, take, loudness] : items)
    {
        const auto wanted = target - loudness;
        take.edit.gainDb = juce::jlimit (-Edit::maxGainDb, Edit::maxGainDb, wanted);
        setEdit (n, take.sample, take.edit);
        ++result.numTakes;
        result.numOutOfRange += std::abs (take.edit.gainDb - wanted) > 0.5f ? 1 : 0;
    }

    return result;
}

void SamplerEngine::cueTake (int note, int take)
{
    currentTakes[(size_t) note] = take;
    cuedTakes[(size_t) note] = take + 1;
}

Take SamplerEngine::getTake (int note, int take) const
{
    const juce::SpinLock::ScopedLockType lock (modelLock);
    const auto& takes = model[(size_t) note];
    return take >= 0 && take < takes.count ? takes.list[(size_t) take] : Take();
}

SamplerEngine::KeyState SamplerEngine::getKeyState (int note) const
{
    for (auto& r : recorders)
        if (r.state == RecorderState::recording && r.note == note)
            return KeyState::recording;

    return getNumTakes (note) > 0 ? KeyState::loaded : KeyState::empty;
}

double SamplerEngine::getRecordedSeconds (int note) const
{
    for (auto& r : recorders)
        if (r.state == RecorderState::recording && r.note == note)
            return r.length / sampleRate;

    return 0.0;
}

//==============================================================================
// Saving

void SamplerEngine::encode (Sample& s)
{
    // FLAC can't hold values beyond +/-1, so scale hot recordings down and remember by how much.
    const auto length = s.audio.getNumSamples();
    s.encodedGain = juce::jmax (1.0f, s.audio.getMagnitude (0, length) * 1.0001f);

    juce::AudioBuffer<float> scaled;
    scaled.makeCopyOf (s.audio);
    scaled.applyGain (1.0f / s.encodedGain);

    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (s.encoded, false);

    // The real sample rate is stored separately, so unusual rates are no problem for FLAC.
    auto writer = juce::FlacAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                                       .withSampleRate (44100.0)
                                                                       .withNumChannels (2)
                                                                       .withBitsPerSample (24));
    if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (scaled, 0, length))
        jassertfalse;
}

Sample::Ptr SamplerEngine::decode (const juce::MemoryBlock& data, double rate, float gain)
{
    std::unique_ptr<juce::AudioFormatReader> reader (
        juce::FlacAudioFormat().createReaderFor (new juce::MemoryInputStream (data, false), true));

    if (reader == nullptr || reader->numChannels != 2 || reader->lengthInSamples <= 0
        || (double) reader->lengthInSamples > rate * (maxRecordSeconds + 1.0))
        return nullptr;

    Sample::Ptr s = new Sample();
    s->sampleRate = rate;
    s->encoded = data;
    s->encodedGain = gain;
    s->audio.setSize (2, (int) reader->lengthInSamples);

    if (! reader->read (&s->audio, 0, s->audio.getNumSamples(), 0, true, true))
        return nullptr;

    s->audio.applyGain (gain);
    return s;
}

void SamplerEngine::save (juce::OutputStream& out) const
{
    Keys keys;
    {
        const juce::SpinLock::ScopedLockType lock (modelLock);
        keys = model;
    }

    out.writeInt (stateMagic | (('0' + stateVersion) << 24));
    out.writeBool (pitchAllKeys);
    out.writeInt (rootNote);
    out.writeInt (std::accumulate (keys.begin(), keys.end(), 0, [] (int n, auto& takes) { return n + takes.count; }));

    // One entry per take. Takes on the same key are stored in playing order.
    for (int note = 0; note < numKeys; ++note)
    {
        const auto& takes = keys[(size_t) note];

        for (int take = 0; take < takes.count; ++take)
        {
            const auto& [s, edit] = takes.list[(size_t) take];
            out.writeInt (note);
            out.writeDouble (s->sampleRate);
            out.writeFloat (s->encodedGain);

            for (int value : { edit.start, edit.end, edit.loopStart, edit.loopEnd, edit.crossfade })
                out.writeInt (value);

            out.writeBool (edit.loop);
            out.writeFloat (edit.gainDb);
            out.writeInt ((int) s->encoded.getSize());
            out.write (s->encoded.getData(), s->encoded.getSize());
        }
    }
}

bool SamplerEngine::load (juce::InputStream& in)
{
    const int magic = in.readInt();
    const int version = (magic >> 24) - '0';

    if ((magic & 0xffffff) != stateMagic || version < 1 || version > stateVersion)
        return false;

    bool newPitchAllKeys = false;
    int newRoot = -1;

    if (version >= 3)
    {
        newPitchAllKeys = in.readBool();
        newRoot = in.readInt();

        if (newRoot < -1 || newRoot >= numKeys)
            return false;
    }

    Keys keys;
    const int count = in.readInt();

    if (count < 0 || count > numKeys * maxTakes)
        return false;

    for (int i = 0; i < count; ++i)
    {
        const int note = in.readInt();
        const double rate = in.readDouble();
        const float gain = in.readFloat();

        Edit edit;

        if (version >= 2)
        {
            for (int* value : { &edit.start, &edit.end, &edit.loopStart, &edit.loopEnd, &edit.crossfade })
                *value = in.readInt();

            edit.loop = in.readBool();
        }

        if (version >= 4)
            edit.gainDb = in.readFloat();

        const int size = in.readInt();

        if (note < 0 || note >= numKeys || ! (rate >= 8000.0 && rate <= 768000.0)
            || ! std::isfinite (gain) || size <= 0 || size > in.getNumBytesRemaining())
            return false;

        juce::MemoryBlock data;
        in.readIntoMemoryBlock (data, size);
        const auto sample = decode (data, rate, gain);

        if (sample == nullptr)
            return false;

        const int length = sample->audio.getNumSamples();

        if (! keys[(size_t) note].add ({ sample, version == 1 ? Edit::forLength (length, rate)
                                                             : edit.constrained (length) }))
            return false;
    }

    publishAll (keys);
    setPitchAllKeys (newPitchAllKeys, newRoot);
    return true;
}

bool SamplerEngine::saveSet (const juce::File& file)
{
    // Write to a temporary file first, so a failed save can't damage an existing set.
    juce::TemporaryFile temp (file);
    unsaved = false;    // before saving, so that a take recorded meanwhile still counts as unsaved

    {
        juce::FileOutputStream out (temp.getFile());

        if (out.openedOk())
        {
            save (out);
            out.flush();
        }

        if (out.failedToOpen() || out.getStatus().failed())
        {
            unsaved = true;
            return false;
        }
    }

    if (temp.overwriteTargetFileWithTemporary())
        return true;

    unsaved = true;
    return false;
}

bool SamplerEngine::loadSet (const juce::File& file)
{
    juce::FileInputStream in (file);

    if (! in.openedOk() || ! load (in))
        return false;

    unsaved = false;
    return true;
}
