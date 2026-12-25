// Renders the plugin window to PNGs without opening a DAW: Snapshot <output folder>
#include "../Source/PluginEditor.h"
#include <iostream>
#include <set>

struct Demo : juce::Timer
{
    explicit Demo (juce::File f) : folder (f)
    {
        processor.setRateAndBufferSizeDetails (48000.0, 480);
        processor.prepareToPlay (48000.0, 480);

        for (int note : { 48, 50, 52, 53, 55, 58, 60, 64 })
        {
            block (juce::MidiMessage::noteOn (1, note, 1.0f));
            for (int i = 0; i < 90; ++i) block();
            block (juce::MidiMessage::noteOff (1, note));
            processor.engine.commitFinishedRecordings();
        }

        processor.addTakes = true;
        for (int note : { 48, 58, 58, 64, 64 })
        {
            block (juce::MidiMessage::noteOn (1, note, 1.0f));
            for (int i = 0; i < 60 + note / 2; ++i) block();
            block (juce::MidiMessage::noteOff (1, note));
            processor.engine.commitFinishedRecordings();
        }
        processor.addTakes = false;

        editor.reset (processor.createEditor());
        save ("filled.png");
        block (juce::MidiMessage::noteOn (1, 67, 1.0f));
        startTimer (10);
    }

    /** Presses or releases a key of the on-screen keyboard. Goes in just after JUCE's hit test, which
        only accepts clicks on windows that are really on screen. */
    void mouse (int note, juce::ModifierKeys mods, bool down)
    {
        for (auto* child : editor->getChildren())
            if (auto* keys = dynamic_cast<SampleKeyboard*> (child))
            {
                const auto position = keys->getRectangleForKey (note).getCentre();
                const auto now = juce::Time::getCurrentTime();
                const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), position, mods,
                                          0.0f, 0.0f, 0.0f, 0.0f, 0.0f, keys, keys, now, position, now, 1, false);
                if (down) keys->mouseDownOnKey (note, e);
                else      keys->mouseUp (e);
            }
    }

    /** Sets which computer keys are down, as if they had just been pressed or released. */
    void type (std::set<int> keysDown, juce::ModifierKeys mods = {})
    {
        for (auto* child : editor->getChildren())
            if (auto* keys = dynamic_cast<SampleKeyboard*> (child))
            {
                const auto previous = std::exchange (juce::ModifierKeys::currentModifiers, mods);
                keys->isKeyDown = [keysDown] (int k) { return keysDown.count (k) > 0; };
                keys->keyStateChanged (true);
                juce::ModifierKeys::currentModifiers = previous;
            }
    }

    std::vector<int> notesDown() const
    {
        std::vector<int> notes;
        for (int note = 0; note < 128; ++note)
            if (processor.keyboardState.isNoteOn (1, note))
                notes.push_back (note);
        return notes;
    }

    /** Drags a waveform handle by a distance in pixels, returning where it ends up. */
    float drag (WaveformView::Handle handle, bool lowerHalf, float distance)
    {
        for (auto* child : editor->getChildren())
            if (auto* view = dynamic_cast<WaveformView*> (child))
            {
                const juce::Point<float> from { view->getHandleX (handle), view->getHeight() * (lowerHalf ? 0.8f : 0.2f) };
                const auto now = juce::Time::getCurrentTime();
                const auto event = [&] (juce::Point<float> p)
                {
                    return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys::leftButtonModifier,
                                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f, view, view, now, from, now, 1, true);
                };
                view->mouseDown (event (from));
                view->mouseDrag (event (from.translated (distance, 0.0f)));
                view->mouseUp (event (from.translated (distance, 0.0f)));
                return view->getHandleX (handle) - from.x;
            }
        return 0.0f;
    }

    void timerCallback() override
    {
        block();
    }

    void block (std::optional<juce::MidiMessage> m = {})
    {
        juce::AudioBuffer<float> b (2, 480);
        juce::MidiBuffer midi;
        if (m) { midi.addEvent (*m, 0); time = 0; }
        for (int i = 0; i < 480; ++i, ++time)
        {
            const auto t = time / 48000.0;
            const auto s = (float) (0.8 * std::exp (-2.5 * std::fmod (t, 0.45)) * std::sin (t * 900.0) * (0.7 + 0.3 * std::sin (t * 37.0)));
            b.setSample (0, i, s);
            b.setSample (1, i, s);
        }
        processor.processBlock (b, midi);
    }

    void save (const juce::String& name)
    {
        auto file = folder.getChildFile (name);
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat().writeImageToStream (editor->createComponentSnapshot (editor->getLocalBounds(), true, 2.0f), out);
    }

    juce::File folder;
    HoldSamplerProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor;
    juce::int64 time = 0;
};

int main (int argc, char** argv)
{
    const juce::ScopedJuceInitialiser_GUI init;
    Demo demo (juce::File::getCurrentWorkingDirectory().getChildFile (argc > 1 ? argv[1] : "."));
    juce::MessageManager::getInstance()->runDispatchLoopUntil (2500);
    demo.save ("recording.png");
    demo.block (juce::MidiMessage::noteOff (1, 67));

    // Trim and loop the new recording by dragging the handles.
    const auto pump = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (300); };
    auto& engine = demo.processor.engine;
    pump();
    {
        auto [sample, edit] = engine.getTake (67, 0);
        edit.loop = true;
        edit.crossfade = 12000;
        engine.setEdit (67, sample, edit);
    }
    pump();
    using Handle = WaveformView::Handle;
    const bool dragged = std::abs (demo.drag (Handle::start, false, 40.0f) - 40.0f) < 0.5f
                      && std::abs (demo.drag (Handle::end, false, -60.0f) + 60.0f) < 0.5f
                      && std::abs (demo.drag (Handle::loopStart, true, 50.0f) - 50.0f) < 0.5f
                      && std::abs (demo.drag (Handle::loopEnd, true, -40.0f) + 40.0f) < 0.5f;
    const auto edit = engine.getTake (67, 0).edit;
    const bool edited = dragged && edit.start > 0 && edit.start < edit.loopStart && edit.loopEnd < edit.end;
    std::cout << (edited ? "Handles OK" : "Handles FAILED") << std::endl;
    pump();
    demo.save ("loop.png");

    // Turn up the gain with the slider beside the waveform.
    for (auto* child : demo.editor->getChildren())
        if (auto* slider = dynamic_cast<juce::Slider*> (child); slider != nullptr && slider->isVertical())
            slider->setValue (5.0, juce::sendNotificationSync);
    pump();
    demo.save ("gain.png");
    const bool gained = std::abs (engine.getTake (67, 0).edit.gainDb - 5.0f) < 0.01f;
    std::cout << (gained ? "Gain OK" : "Gain FAILED") << std::endl;

    // Play from the computer keyboard.
    using Notes = std::vector<int>;
    using M = juce::ModifierKeys;
    bool typed = true;
    const auto check = [&] (const char* what, Notes expected)
    {
        if (demo.notesDown() != expected)
        {
            typed = false;
            std::cout << "Typing FAILED: " << what << std::endl;
        }
    };
    demo.type ({ 'a', 'd', 'g' });               check ("chord", { 60, 64, 67 });
    demo.type ({ 'a', 'd' }, M::shiftModifier);  check ("Shift keeps notes", { 60, 64 });
    demo.type ({ 'a', 'x' });                    check ("octave change keeps held note", { 60 });
    demo.type ({ 'a', 'x', 'w' });               check ("next note is an octave up", { 60, 73 });
    demo.type ({});                              check ("released", {});
    demo.type ({ 'z' });
    demo.type ({ 's' }, M::commandModifier);     check ("Cmd+S is not a note", {});
    demo.type ({ 's' });                         check ("nor when Cmd is let go first", {});
    demo.type ({});
    demo.type ({ 's' });                         check ("back in the first octave", { 62 });
    demo.type ({});                              check ("all released", {});
    std::cout << (typed ? "Typing OK" : "Typing FAILED") << std::endl;
    pump();

    // One sample on all keys, with another key held.
    engine.setPitchAllKeys (true, 60);
    demo.block (juce::MidiMessage::noteOn (1, 69, 1.0f));
    pump();
    demo.save ("all-keys.png");
    demo.block (juce::MidiMessage::noteOff (1, 69));
    engine.setPitchAllKeys (false, -1);

    // Cmd+click an empty key: it should sound the reference tone and stay empty.
    using Mods = juce::ModifierKeys;
    const int note = 72;
    demo.mouse (note, Mods::leftButtonModifier | Mods::commandModifier, true);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
    demo.save ("reference.png");
    const bool sounded = demo.processor.engine.getReferenceNote() == note;
    demo.mouse (note, Mods::commandModifier, false);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);

    const bool ok = sounded && demo.processor.engine.getReferenceNote() < 0
                 && demo.processor.engine.getKeyState (note) == SamplerEngine::KeyState::empty;
    std::cout << (ok ? "Cmd+click OK" : "Cmd+click FAILED") << std::endl;
    return ok && edited && gained && typed ? 0 : 1;
}
