#include "../Source/SamplerEngine.h"
#include <iostream>
#include <thread>

/** Drives the engine block by block with a test tone as its input. */
struct Rig
{
    static constexpr int blockSize = 512;
    SamplerEngine engine;
    SamplerEngine::Settings settings;
    double rate;
    double phase = 0.0;

    explicit Rig (double r = 48000.0) : rate (r) { engine.prepare (rate); }

    juce::AudioBuffer<float> block (const juce::MidiBuffer& midi = {}, float inputLevel = 0.0f)
    {
        juce::AudioBuffer<float> b (2, blockSize);
        for (int i = 0; i < blockSize; ++i)
        {
            const auto s = inputLevel * (float) std::sin (phase);
            phase += juce::MathConstants<double>::twoPi * 440.0 / rate;
            b.setSample (0, i, s);
            b.setSample (1, i, s * 0.5f);
        }
        engine.process (b, 2, midi, settings);
        return b;
    }

    static juce::MidiBuffer on  (int note, int at = 0) { return make (juce::MidiMessage::noteOn (1, note, 1.0f), at); }
    static juce::MidiBuffer off (int note, int at = 0) { return make (juce::MidiMessage::noteOff (1, note), at); }
    static juce::MidiBuffer make (const juce::MidiMessage& m, int at) { juce::MidiBuffer b; b.addEvent (m, at); return b; }

    void recordKey (int note, int blocks, float level = 0.5f)
    {
        block (on (note), level);
        for (int i = 1; i < blocks; ++i) block ({}, level);
        block (off (note), level);
        engine.commitFinishedRecordings();
        block();
    }
};

struct EngineTests : juce::UnitTest
{
    EngineTests() : juce::UnitTest ("SamplerEngine") {}
    using State = SamplerEngine::KeyState;

    static float peak (const juce::AudioBuffer<float>& b) { return b.getMagnitude (0, b.getNumSamples()); }

    void runTest() override
    {
        beginTest ("Holding an empty key records exactly while it is held");
        {
            Rig rig;
            rig.block (Rig::on (60, 100), 0.5f);
            expect (rig.engine.getKeyState (60) == State::recording);
            for (int i = 0; i < 9; ++i) rig.block ({}, 0.5f);
            rig.block (Rig::off (60, 30), 0.5f);
            rig.engine.commitFinishedRecordings();
            expect (rig.engine.getKeyState (60) == State::loaded);
            expect (rig.engine.getKeyState (61) == State::empty);
            auto s = rig.engine.getSample (60);
            expect (s != nullptr);
            expectEquals (s->audio.getNumSamples(), (512 - 100) + 9 * 512 + 30);
            expectWithinAbsoluteError (s->audio.getMagnitude (0, 0, s->audio.getNumSamples()), 0.5f, 0.01f);
            expectWithinAbsoluteError (s->audio.getMagnitude (1, 0, s->audio.getNumSamples()), 0.25f, 0.01f);
        }

        beginTest ("A filled key plays its recording and is not recorded over");
        {
            Rig rig;
            rig.recordKey (60, 20);
            auto before = rig.engine.getSample (60);
            auto out = rig.block (Rig::on (60, 64), 0.9f);
            expectEquals (out.getMagnitude (0, 64), 0.0f);
            for (int i = 64; i < 512; ++i)
                expectWithinAbsoluteError (out.getSample (0, i), before->audio.getSample (0, i - 64), 1.0e-6f);
            rig.block (Rig::off (60), 0.9f);
            rig.engine.commitFinishedRecordings();
            expect (rig.engine.getSample (60) == before);
        }

        beginTest ("Releasing stops playback, unless one-shot is on");
        {
            Rig rig;
            rig.recordKey (60, 60);
            rig.settings.releaseSeconds = 0.01f;
            rig.block (Rig::on (60));
            rig.block (Rig::off (60));
            expectEquals (peak (rig.block()), 0.0f);
            rig.settings.oneShot = true;
            rig.block (Rig::on (60));
            rig.block (Rig::off (60));
            expectGreaterThan (peak (rig.block()), 0.3f);
            for (int i = 0; i < 70; ++i) rig.block();
            expectEquals (peak (rig.block()), 0.0f);
        }

        beginTest ("Input is not passed through unless monitoring");
        {
            Rig rig;
            expectEquals (peak (rig.block ({}, 0.5f)), 0.0f);
            rig.settings.monitorInput = true;
            rig.block ({}, 0.5f); rig.block ({}, 0.5f);
            expectGreaterThan (peak (rig.block ({}, 0.5f)), 0.45f);
        }

        beginTest ("Taps and silence leave the key empty and say why");
        {
            Rig rig;
            rig.recordKey (60, 1);
            // The worker thread may have done the commit, but the notice is the same.
            expect (rig.engine.getKeyState (60) == State::empty);
            expect (rig.engine.takeNotice() == SamplerEngine::Notice::tooShort);
            rig.recordKey (60, 20, 0.0f);
            expect (rig.engine.getKeyState (60) == State::empty);
            expect (rig.engine.takeNotice() == SamplerEngine::Notice::silent);
        }

        beginTest ("Overlapping keys record separately");
        {
            Rig rig;
            rig.block (Rig::on (60), 0.5f);
            for (int i = 0; i < 9; ++i) rig.block ({}, 0.5f);
            rig.block (Rig::on (62), 0.5f);
            for (int i = 0; i < 9; ++i) rig.block ({}, 0.5f);
            rig.block (Rig::off (60), 0.5f);
            for (int i = 0; i < 9; ++i) rig.block ({}, 0.5f);
            rig.block (Rig::off (62), 0.5f);
            rig.engine.commitFinishedRecordings();
            expectEquals (rig.engine.getSample (60)->audio.getNumSamples(), 20 * 512);
            expectEquals (rig.engine.getSample (62)->audio.getNumSamples(), 20 * 512);
        }

        beginTest ("Recording stops by itself at the time limit");
        {
            Rig rig;
            rig.block (Rig::on (60), 0.5f);
            for (int i = 0; i < (int) (31.0 * rig.rate / 512); ++i) rig.block ({}, 0.5f);
            rig.engine.commitFinishedRecordings();
            expectEquals (rig.engine.getSample (60)->audio.getNumSamples(), (int) (30.0 * rig.rate));
        }

        beginTest ("Clearing stops playback and lets the key record again");
        {
            Rig rig;
            rig.recordKey (60, 60);
            rig.block (Rig::on (60));
            rig.engine.clear (60);
            rig.block();
            expectEquals (peak (rig.block()), 0.0f);
            rig.block (Rig::off (60));
            rig.recordKey (60, 12);
            expectEquals (rig.engine.getSample (60)->audio.getNumSamples(), 12 * 512);
        }

        beginTest ("Save and load restores the audio, including levels above 0 dB");
        {
            Rig a, b;
            a.recordKey (40, 20, 0.5f);
            a.recordKey (99, 10, 1.8f);
            juce::MemoryOutputStream out;
            a.engine.save (out);
            juce::MemoryInputStream in (out.getData(), out.getDataSize(), false);
            expect (b.engine.load (in));
            for (int note : { 40, 99 })
            {
                auto x = a.engine.getSample (note), y = b.engine.getSample (note);
                expect (y != nullptr && x->audio.getNumSamples() == y->audio.getNumSamples());
                float worst = 0.0f;
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < x->audio.getNumSamples(); ++i)
                        worst = juce::jmax (worst, std::abs (x->audio.getSample (ch, i) - y->audio.getSample (ch, i)));
                expectLessThan (worst, 1.0e-6f);
            }
            expect (b.engine.getKeyState (41) == State::empty);
        }

        beginTest ("Takes on one key play in turn");
        {
            Rig rig;
            rig.settings.addTakes = true;
            for (float level : { 0.2f, 0.4f, 0.6f }) rig.recordKey (60, 20, level);
            expectEquals (rig.engine.getNumTakes (60), 3);
            const auto hit = [&]
            {
                rig.block (Rig::on (60));
                const auto level = peak (rig.block());
                rig.block (Rig::off (60));
                for (int i = 0; i < 8; ++i) rig.block();
                return level;
            };
            rig.settings.addTakes = false;
            for (float level : { 0.2f, 0.4f, 0.6f, 0.2f, 0.4f }) expectWithinAbsoluteError (hit(), level, 0.01f);
            expectEquals (rig.engine.getCurrentTake (60), 1);

            // Deleting a take leaves the others in order, starting again from the first.
            rig.engine.removeTake (60, rig.engine.getSample (60, 1));
            rig.block();
            for (float level : { 0.2f, 0.6f, 0.2f }) expectWithinAbsoluteError (hit(), level, 0.01f);

            // A bounce always plays, even with Add takes left on, and starts from the first take.
            rig.settings.addTakes = true;
            rig.settings.allowRecording = false;
            rig.engine.prepare (rig.rate);
            for (float level : { 0.2f, 0.6f }) expectWithinAbsoluteError (hit(), level, 0.01f);
            expectEquals (rig.engine.getNumTakes (60), 2);
        }

        beginTest ("A key holds a limited number of takes");
        {
            Rig rig;
            rig.settings.addTakes = true;
            for (int i = 0; i < SamplerEngine::maxTakes; ++i) rig.recordKey (60, 12);
            expect (rig.engine.takeNotice() == SamplerEngine::Notice::none);
            rig.recordKey (60, 12);
            expectEquals (rig.engine.getNumTakes (60), SamplerEngine::maxTakes);
            expect (rig.engine.takeNotice() == SamplerEngine::Notice::full);
        }

        beginTest ("Quick repeated takes are all kept");
        {
            Rig rig;
            rig.settings.addTakes = true;
            for (int take = 0; take < 3; ++take)
            {
                rig.block (Rig::on (60), 0.5f);
                for (int i = 0; i < 9; ++i) rig.block ({}, 0.5f);
                rig.block (Rig::off (60), 0.5f);
            }
            rig.engine.commitFinishedRecordings();
            expectEquals (rig.engine.getNumTakes (60), 3);
        }

        beginTest ("Sample sets save to a file and load back");
        {
            const juce::TemporaryFile temp (".holdset");
            const auto file = temp.getFile();
            Rig a, b;
            a.settings.addTakes = true;
            a.recordKey (60, 20, 0.2f);
            a.recordKey (60, 30, 0.4f);
            a.recordKey (72, 15, 0.6f);
            expect (a.engine.hasUnsavedChanges());
            expect (a.engine.saveSet (file));
            expect (! a.engine.hasUnsavedChanges());

            b.recordKey (10, 20);
            expect (b.engine.loadSet (file));
            expect (! b.engine.hasUnsavedChanges());
            expectEquals (b.engine.getNumTakes (10), 0);
            expectEquals (b.engine.getNumTakes (60), 2);
            expectEquals (b.engine.getNumTakes (72), 1);
            expectEquals (b.engine.getSample (60, 0)->audio.getNumSamples(), 20 * 512);
            expectEquals (b.engine.getSample (60, 1)->audio.getNumSamples(), 30 * 512);

            // Unreadable files and failed saves change nothing.
            file.replaceWithText ("not a set");
            expect (! b.engine.loadSet (file));
            expect (! b.engine.loadSet (file.getSiblingFile ("missing.holdset")));
            expectEquals (b.engine.getNumTakes (60), 2);
            b.engine.clear (72);
            expect (! b.engine.saveSet (file.getChildFile ("not/a/folder.holdset")));
            expect (b.engine.hasUnsavedChanges());
        }

        beginTest ("Start and end points play only the chosen part");
        {
            Rig rig;
            rig.recordKey (60, 60);
            auto [s, edit] = rig.engine.getTake (60, 0);
            edit.start = 5000;
            edit.end = 5000 + 10 * 512 + 100;
            rig.engine.setEdit (60, s, edit);
            auto out = rig.block (Rig::on (60));
            expectWithinAbsoluteError (out.getSample (0, 0), 0.0f, 1.0e-6f);
            for (int b = 0; b < 11; ++b)
            {
                for (int i = 0; i < 512; ++i)
                {
                    const int n = b * 512 + i;
                    if (n > 150 && n < 10 * 512 - 100)
                        expectWithinAbsoluteError (out.getSample (0, i), s->audio.getSample (0, 5000 + n), 1.0e-6f);
                    if (n >= 10 * 512 + 100)
                        expectEquals (out.getSample (0, i), 0.0f);
                }
                out = rig.block();
            }
            expectEquals (peak (out), 0.0f);
        }

        beginTest ("A loop repeats while held and stops on release, even with one-shot on");
        {
            for (bool oneShot : { false, true })
            {
                Rig rig;
                rig.settings.oneShot = oneShot;
                rig.settings.releaseSeconds = 0.01f;
                rig.recordKey (60, 20);
                auto [s, edit] = rig.engine.getTake (60, 0);
                edit.loop = true;
                edit.loopStart = 3000;
                edit.loopEnd = 7000;
                edit.crossfade = 0;
                rig.engine.setEdit (60, s, edit);
                auto out = rig.block (Rig::on (60));
                float worst = 0.0f;
                for (int b = 0; b < 200; ++b)
                {
                    for (int i = 0; i < 512; ++i)
                    {
                        const int n = b * 512 + i;
                        const int source = n < 7000 ? n : 3000 + (n - 3000) % 4000;
                        worst = juce::jmax (worst, std::abs (out.getSample (0, i) - s->audio.getSample (0, source)));
                    }
                    out = rig.block();
                }
                expectLessThan (worst, 1.0e-6f);
                rig.block (Rig::off (60));
                rig.block();
                expectEquals (peak (rig.block()), 0.0f);
            }
        }

        beginTest ("Turning looping off lets a held note play to its end");
        {
            Rig rig;
            rig.recordKey (60, 20);
            auto [s, edit] = rig.engine.getTake (60, 0);
            edit.loop = true;
            rig.engine.setEdit (60, s, edit);
            rig.block (Rig::on (60));
            for (int b = 0; b < 100; ++b) rig.block();
            expectGreaterThan (peak (rig.block()), 0.3f);
            edit.loop = false;
            rig.engine.setEdit (60, s, edit);
            for (int b = 0; b < 21; ++b) rig.block();
            expectEquals (peak (rig.block()), 0.0f);
        }

        beginTest ("A crossfade smooths the jump at the loop point");
        {
            const auto biggestStep = [&] (int crossfade)
            {
                Rig rig;
                rig.recordKey (60, 30);
                auto [s, edit] = rig.engine.getTake (60, 0);
                edit.loop = true;
                edit.loopStart = 4000;
                edit.loopEnd = 4000 + (int) (48000.0 / 440.0 * 50.25);   // a quarter cycle out of step
                edit.crossfade = crossfade;
                rig.engine.setEdit (60, s, edit);
                float step = 0.0f, last = 0.0f;
                auto out = rig.block (Rig::on (60));
                for (int b = 0; b < 100; ++b)
                {
                    for (int i = 0; i < 512; ++i)
                    {
                        if (b > 0) step = juce::jmax (step, std::abs (out.getSample (0, i) - last));
                        last = out.getSample (0, i);
                    }
                    out = rig.block();
                }
                return step;
            };
            expectGreaterThan (biggestStep (0), 0.1f);
            expectLessThan (biggestStep (1000), 0.045f);   // the tone alone steps by up to 0.029
        }

        beginTest ("Impossible edits are corrected");
        {
            juce::Random r (3);
            for (int i = 0; i < 20000; ++i)
            {
                const int length = 1 + r.nextInt (r.nextBool() ? 100 : 100000);
                Edit e;
                for (int* v : { &e.start, &e.end, &e.loopStart, &e.loopEnd, &e.crossfade }) *v = r.nextInt();
                e = e.constrained (length);
                if (! (0 <= e.start && e.start <= e.loopStart && e.loopStart < e.loopEnd && e.loopEnd <= e.end
                       && e.end <= length && e.getCrossfade() >= 0 && e.getCrossfade() <= e.loopStart))
                {
                    expect (false, "length " + juce::String (length));
                    break;
                }
            }
        }

        beginTest ("Edits are saved per take, and older saves without them still load");
        {
            Rig a, b;
            a.settings.addTakes = true;
            a.recordKey (60, 20);
            a.recordKey (60, 20);
            auto [s, edit] = a.engine.getTake (60, 1);
            edit = { 500, 9000, 2000, 8000, 700, true, -6.5f };
            a.engine.setEdit (60, s, edit);
            juce::MemoryOutputStream out;
            a.engine.save (out);
            juce::MemoryInputStream in (out.getData(), out.getDataSize(), false);
            expect (b.engine.load (in));
            expect (b.engine.getTake (60, 1).edit == edit);
            expect (b.engine.getTake (60, 0).edit == Edit::forLength (20 * 512, 48000.0));

            for (int version : { 1, 2, 3 })
            {
                juce::MemoryOutputStream old;
                old.writeInt (0x534c48 | (('0' + version) << 24));
                if (version >= 3) { old.writeBool (true); old.writeInt (72); }
                old.writeInt (1);
                old.writeInt (72);
                old.writeDouble (s->sampleRate);
                old.writeFloat (s->encodedGain);
                if (version >= 2)
                {
                    for (int value : { 500, 9000, 2000, 8000, 700 }) old.writeInt (value);
                    old.writeBool (true);
                }
                old.writeInt ((int) s->encoded.getSize());
                old.write (s->encoded.getData(), s->encoded.getSize());
                juce::MemoryInputStream oldIn (old.getData(), old.getDataSize(), false);
                const auto info = "version " + juce::String (version);
                expect (b.engine.load (oldIn), info);
                auto expected = version == 1 ? Edit::forLength (20 * 512, 48000.0) : edit;
                expected.gainDb = 0.0f;
                expect (b.engine.getTake (72, 0).edit == expected, info);
                expect (b.engine.isPitchingAllKeys() == (version == 3), info);
            }
        }

        beginTest ("Gain changes a take's level, smoothly if it is playing");
        {
            Rig rig;
            rig.recordKey (60, 60, 0.2f);
            auto [s, edit] = rig.engine.getTake (60, 0);
            edit.gainDb = 6.0f;
            rig.engine.setEdit (60, s, edit);
            rig.block (Rig::on (60));
            expectWithinAbsoluteError (peak (rig.block()), 0.2f * 1.9953f, 0.002f);

            edit.gainDb = -20.0f;
            rig.engine.setEdit (60, s, edit);
            float last = 0.0f, step = 0.0f;
            for (int b = 0; b < 8; ++b)
            {
                const auto out = rig.block();
                for (int i = 0; i < 512; ++i)
                {
                    if (b + i > 0) step = juce::jmax (step, std::abs (out.getSample (0, i) - last));
                    last = out.getSample (0, i);
                }
            }
            expectLessThan (step, 0.03f);    // the tone alone steps by up to 0.023
            expectWithinAbsoluteError (peak (rig.block()), 0.02f, 0.001f);

            edit.gainDb = 1000.0f;
            rig.engine.setEdit (60, s, edit);
            expectEquals (rig.engine.getTake (60, 0).edit.gainDb, Edit::maxGainDb);
            edit.gainDb = std::numeric_limits<float>::quiet_NaN();
            rig.engine.setEdit (60, s, edit);
            expectEquals (rig.engine.getTake (60, 0).edit.gainDb, 0.0f);
        }

        beginTest ("Normalizing makes takes equally loud without clipping");
        {
            Rig rig;
            rig.settings.addTakes = true;
            for (float level : { 0.05f, 0.4f, 0.8f }) rig.recordKey (60, 40, level);
            rig.recordKey (72, 40, 0.2f);
            const auto outputPeak = [&] (int note, int take)
            {
                const auto [s, edit] = rig.engine.getTake (note, take);
                return s->audio.getMagnitude (edit.start, edit.end - edit.start) * edit.getGain();
            };

            // One key: the others aren't touched.
            auto result = rig.engine.normalize (60);
            expectEquals (result.numTakes, 3);
            expectEquals (result.numOutOfRange, 0);
            for (int take = 0; take < 3; ++take)
                expectWithinAbsoluteError (outputPeak (60, take), 0.891f, 0.01f);
            expectEquals (rig.engine.getTake (72, 0).edit.gainDb, 0.0f);

            // Repeating it changes nothing.
            const auto before = rig.engine.getTake (60, 0).edit;
            rig.engine.normalize (60);
            expect (rig.engine.getTake (60, 0).edit == before);

            // All keys.
            expectEquals (rig.engine.normalize (-1).numTakes, 4);
            expectWithinAbsoluteError (outputPeak (72, 0), 0.891f, 0.01f);
            expectEquals (Rig().engine.normalize (-1).numTakes, 0);

            // Too far apart for the gain range: does its best, and says so.
            Rig extreme;
            extreme.settings.addTakes = true;
            extreme.recordKey (60, 40, 0.0005f);
            extreme.recordKey (60, 40, 3.0f);
            expectEquals (extreme.engine.normalize (60).numOutOfRange, 1);
        }

        beginTest ("Normalizing goes by loudness, not peaks");
        {
            // A 5 ms blip and a steady tone with the same peak.
            Rig rig;
            rig.settings.addTakes = true;
            rig.recordKey (60, 40, 0.5f);
            rig.block (Rig::on (60), 0.05f);
            for (int i = 0; i < 40; ++i) rig.block ({}, i == 20 ? 0.5f : 0.05f);
            rig.block (Rig::off (60), 0.05f);
            rig.engine.commitFinishedRecordings();
            rig.engine.normalize (60);
            const auto tone = rig.engine.getTake (60, 0).edit, blip = rig.engine.getTake (60, 1).edit;
            expectWithinAbsoluteError (blip.gainDb, 5.0f, 0.2f);      // up to a peak of -1 dB
            expectLessThan (tone.gainDb, blip.gainDb - 6.0f);         // the tone sounds louder, so comes down
        }

        beginTest ("A cued take plays next");
        {
            Rig rig;
            rig.settings.addTakes = true;
            for (float level : { 0.2f, 0.4f, 0.6f }) rig.recordKey (60, 20, level);
            rig.settings.addTakes = false;
            rig.engine.cueTake (60, 2);
            for (float level : { 0.6f, 0.2f })
            {
                rig.block (Rig::on (60));
                expectWithinAbsoluteError (peak (rig.block()), level, 0.01f);
                rig.block (Rig::off (60));
                for (int i = 0; i < 8; ++i) rig.block();
            }
        }

        beginTest ("Silence and background noise are trimmed from both ends");
        {
            for (float noise : { 0.0f, 0.0004f, 0.004f, 0.02f })
            {
                Rig rig;
                rig.block (Rig::on (60), noise);
                for (int i = 1; i < 40; ++i) rig.block ({}, noise);
                for (int i = 0; i < 30; ++i) rig.block ({}, 0.5f);
                for (int i = 0; i < 50; ++i) rig.block ({}, noise);
                rig.block (Rig::off (60), noise);
                rig.engine.commitFinishedRecordings();
                const auto [s, edit] = rig.engine.getTake (60, 0);
                const auto info = "noise " + juce::String (noise);
                expectEquals (s->audio.getNumSamples(), 120 * 512, info);      // nothing is cut from the audio itself
                expectGreaterOrEqual (edit.start, 40 * 512 - 480, info);        // within 10 ms before the sound
                expectLessOrEqual (edit.start, 40 * 512, info);
                expectGreaterOrEqual (edit.end, 70 * 512, info);
                expectLessOrEqual (edit.end, 70 * 512 + 2400, info);            // within 50 ms after it
                expect (edit.loopStart >= edit.start && edit.loopEnd == edit.end, info);

                // It starts without the gap.
                rig.block();
                expectGreaterThan (peak (rig.block (Rig::on (60))), 0.4f, info);
            }
        }

        beginTest ("A click from pressing the key is trimmed, and a sound with no silence is left alone");
        {
            juce::Random r (5);
            const auto trimmed = [&] (std::function<float (int)> wave)
            {
                Sample::Ptr s = new Sample();
                s->sampleRate = 48000.0;
                s->audio.setSize (2, 48000);
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < 48000; ++i)
                        s->audio.setSample (ch, i, wave (i) + 0.001f * (r.nextFloat() - 0.5f));
                return Edit::forLength (48000, 48000.0).withSilenceTrimmed (*s);
            };
            const auto click = trimmed ([] (int i) { return i < 200 ? 0.3f * std::sin (i * 0.5f) : i > 12000 && i < 30000 ? 0.4f * std::sin (i * 0.05f) : 0.0f; });
            expectWithinAbsoluteError (click.start, 12000, 480);

            const auto steady = trimmed ([] (int i) { return 0.4f * std::sin (i * 0.05f); });
            expectEquals (steady.start, 0);
            expectEquals (steady.end, 48000);

            // A decay is kept until it is at least 30 dB down.
            const auto decay = trimmed ([] (int i) { return 0.8f * std::exp (-i / 6000.0f) * std::sin (i * 0.05f); });
            expectEquals (decay.start, 0);
            expectGreaterThan (decay.end, (int) (6000 * 3.45));
        }

        beginTest ("One sample plays on all keys at the right pitches");
        {
            Rig rig;
            rig.recordKey (60, 150);
            rig.recordKey (64, 20, 0.1f);
            rig.engine.setPitchAllKeys (true, 60);
            const auto s = rig.engine.getSample (60);
            const auto pitchOf = [&] (int note)
            {
                rig.block (Rig::on (note));
                int crossings = 0; float last = 0.0f;
                for (int b = 0; b < 60; ++b)
                {
                    const auto out = rig.block();
                    for (int i = 0; i < 512; ++i)
                    {
                        const auto x = out.getSample (0, i);
                        if (last < 0.0f && x >= 0.0f) ++crossings;
                        last = x;
                    }
                }
                rig.block (Rig::off (note));
                for (int b = 0; b < 8; ++b) rig.block();
                return crossings / (60 * 512 / 48000.0);
            };
            expectWithinAbsoluteError (pitchOf (60), 440.0, 2.0);
            expectWithinAbsoluteError (pitchOf (72), 880.0, 2.0);
            expectWithinAbsoluteError (pitchOf (48), 220.0, 2.0);
            expectWithinAbsoluteError (pitchOf (67), 659.26, 2.0);
            expectWithinAbsoluteError (pitchOf (64), 554.37, 2.0);   // rather than its own recording
            expect (rig.engine.getKeyState (72) == State::empty);

            // The extremes must be safe, looped or not.
            auto [sample, edit] = rig.engine.getTake (60, 0);
            for (bool loop : { false, true })
            {
                edit.loop = loop;
                rig.engine.setEdit (60, sample, edit);
                for (int note : { 0, 127 })
                {
                    rig.block (Rig::on (note));
                    for (int b = 0; b < 20; ++b) expect (peak (rig.block()) < 1.5f);
                    rig.block (Rig::off (note));
                    for (int b = 0; b < 8; ++b) rig.block();
                }
            }

            // Add takes records on the root key; the others still play.
            rig.settings.addTakes = true;
            rig.recordKey (62, 20);
            expectEquals (rig.engine.getNumTakes (62), 0);
            rig.recordKey (60, 20);
            expectEquals (rig.engine.getNumTakes (60), 2);

            // The mode and root key are saved; each key's own recording is back when it's off.
            juce::MemoryOutputStream out;
            rig.engine.save (out);
            Rig other;
            juce::MemoryInputStream in (out.getData(), out.getDataSize(), false);
            expect (other.engine.load (in));
            expect (other.engine.isPitchingAllKeys());
            expectEquals (other.engine.getRootNote(), 60);
            other.engine.setPitchAllKeys (false, -1);
            other.block (Rig::on (64));
            expectWithinAbsoluteError (peak (other.block()), 0.1f, 0.01f);
        }

        beginTest ("With nothing recorded, the first key held becomes the sample for all keys");
        {
            Rig rig;
            rig.engine.setPitchAllKeys (true, -1);
            rig.block (Rig::on (50), 0.5f);
            for (int i = 0; i < 9; ++i) rig.block ({}, 0.5f);
            rig.block (Rig::on (52), 0.5f);     // ignored: the sample isn't ready
            for (int i = 0; i < 9; ++i) rig.block ({}, 0.5f);
            rig.block (Rig::off (50), 0.5f);
            rig.block (Rig::off (52), 0.5f);
            rig.engine.commitFinishedRecordings();
            expectEquals (rig.engine.getRootNote(), 50);
            expectEquals (rig.engine.getNumTakes (50), 1);
            expectEquals (rig.engine.getNumTakes (52), 0);
            rig.block (Rig::on (62));
            expectGreaterThan (peak (rig.block()), 0.4f);
            expectEquals (rig.engine.getNumTakes (62), 0);
        }

        beginTest ("The reference tone has the right pitch and leaves keys alone");
        {
            for (int note : { 21, 60, 69, 108 })
            {
                Rig rig;
                rig.engine.setReferenceNote (note);
                rig.block(); rig.block();
                int crossings = 0; float last = 0.0f, loudest = 0.0f;
                for (int n = 0; n < 188; ++n)
                {
                    auto b = rig.block ({}, 0.5f);
                    loudest = juce::jmax (loudest, peak (b));
                    for (int i = 0; i < 512; ++i)
                    {
                        const auto s = b.getSample (0, i);
                        if (last < 0.0f && s >= 0.0f) ++crossings;
                        last = s;
                    }
                }
                expectWithinAbsoluteError (crossings / (188 * 512 / rig.rate), juce::MidiMessage::getMidiNoteInHertz (note), 0.6);
                expectWithinAbsoluteError (loudest, SamplerEngine::referenceLevel, 0.001f);
                rig.engine.setReferenceNote (-1);
                rig.block(); rig.block();
                expectEquals (peak (rig.block()), 0.0f);
                rig.engine.commitFinishedRecordings();
                expect (rig.engine.getKeyState (note) == State::empty);
            }
        }

        beginTest ("Damaged saved data is refused and leaves the keys alone");
        {
            Rig rig;
            rig.recordKey (60, 20);
            juce::MemoryOutputStream out;
            rig.engine.save (out);
            juce::MemoryInputStream truncated (out.getData(), out.getDataSize() / 2, false);
            expect (! rig.engine.load (truncated));
            juce::MemoryInputStream junk ("not a sampler state", 19, false);
            expect (! rig.engine.load (junk));
            expect (rig.engine.getKeyState (60) == State::loaded);
        }

        beginTest ("Pitch and length survive a sample-rate change");
        {
            Rig rig (48000.0);
            rig.recordKey (60, 100);
            const auto seconds = rig.engine.getSample (60)->audio.getNumSamples() / 48000.0;
            rig.engine.prepare (96000.0);
            rig.block (Rig::on (60));
            int crossings = 0, samples = 512; float last = 0.0f;
            for (auto b = rig.block(); peak (b) > 0.0f; b = rig.block())
                for (int i = 0; i < 512; ++i, ++samples)
                {
                    const auto s = b.getSample (0, i);
                    if (last < 0.0f && s >= 0.0f) ++crossings;
                    last = s;
                }
            expectWithinAbsoluteError (samples / 96000.0, seconds, 0.012);
            expectWithinAbsoluteError (crossings / ((samples - 512) / 96000.0), 440.0, 6.0);
        }

        beginTest ("Clearing, saving and loading while audio runs");
        {
            Rig rig;
            std::atomic<bool> stop { false };
            std::thread other ([&]
            {
                juce::Random r (1);
                while (! stop)
                {
                    if (r.nextInt (4) == 0) rig.engine.clear (r.nextInt (128));
                    const int note = 60 + r.nextInt (12);
                    if (auto [s, edit] = rig.engine.getTake (note, 0); s != nullptr)
                    {
                        for (int* v : { &edit.start, &edit.end, &edit.loopStart, &edit.loopEnd, &edit.crossfade })
                            *v = r.nextInt (s->audio.getNumSamples() + 1);
                        edit.loop = r.nextBool();
                        edit.gainDb = r.nextFloat() * 12.0f - 12.0f;
                        rig.engine.setEdit (note, s, edit);
                    }
                    if (r.nextInt (10) == 0) rig.engine.setPitchAllKeys (r.nextBool(), r.nextInt (129) - 1);
                    juce::MemoryOutputStream out;
                    rig.engine.save (out);
                    juce::MemoryInputStream in (out.getData(), out.getDataSize(), false);
                    if (r.nextInt (20) == 0) rig.engine.load (in);
                    juce::Thread::sleep (1);
                }
            });
            juce::Random r (2);
            bool sane = true;
            for (int i = 0; i < 20000; ++i)
            {
                const int note = 60 + r.nextInt (12);
                rig.settings.addTakes = r.nextInt (3) == 0;
                auto b = rig.block (r.nextBool() ? Rig::on (note, r.nextInt (512)) : Rig::off (note, r.nextInt (512)), 0.5f);
                sane = sane && std::isfinite (peak (b)) && peak (b) < 32.0f;
                if (i % 50 == 0) juce::Thread::sleep (1);
            }
            stop = true;
            other.join();
            expect (sane);
        }
    }
};

int main()
{
    static EngineTests tests;
    juce::UnitTestRunner runner;
    runner.setAssertOnFailure (false);
    runner.runTests ({ &tests });
    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult (i)->failures;
    std::cout << (failures == 0 ? "ALL PASSED" : "FAILED") << std::endl;
    return failures == 0 ? 0 : 1;
}
