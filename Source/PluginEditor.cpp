#include "PluginEditor.h"

#if JucePlugin_Build_Standalone
 #include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#endif

using KeyState = SamplerEngine::KeyState;

namespace colours
{
    const juce::Colour background { 0xff1d2125 }, panel { 0xff14171a }, outline { 0xff363d44 },
                       text { 0xffe9ecee }, dimText { 0xff9aa4ad },
                       loaded { 0xff3fb8a5 }, recording { 0xffe5484d }, reference { 0xfff0b429 }, loop { 0xff6cb2f2 }, selected { 0xffb06cf5 },
                       whiteKey { 0xfff1f2f3 }, blackKey { 0xff23282d };
}

static juce::String noteName (int note)
{
    return juce::MidiMessage::getMidiNoteName (note, true, true, 3);
}

//==============================================================================
SampleKeyboard::SampleKeyboard (HoldSamplerProcessor& p)
    : MidiKeyboardComponent (p.keyboardState, horizontalKeyboard), engine (p.engine), keyState (p.keyboardState)
{
    setAvailableRange (21, 108);
    setScrollButtonsVisible (false);
    clearKeyMappings();
    typedNotes.fill (notHeld);
    setVelocity (1.0f, false);
    setColour (whiteNoteColourId, colours::outline);   // shows through as the gaps between keys
}

SampleKeyboard::~SampleKeyboard()
{
    releaseTypedNotes();
    engine.setReferenceNote (-1);   // in case the window closes while the mouse is down
}

bool SampleKeyboard::keyStateChanged (bool)
{
    // Leave shortcuts such as Cmd+S alone. Shift is allowed: it's used for fine control while a note is held.
    const auto mods = juce::ModifierKeys::getCurrentModifiers();
    const bool isShortcut = mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown();
    bool used = false;

    for (size_t i = 0; i < typingKeys.size(); ++i)
    {
        auto& typed = typedNotes[i];
        const bool down = isKeyDown (typingKeys[i]);

        if (down && typed == notHeld)
        {
            const int note = typingLowestNote + (int) i;
            typed = isShortcut || note > 127 ? ignored : note;   // ignored until it's let go

            if (typed >= 0)
            {
                keyState.noteOn (getMidiChannel(), note, 1.0f);
                used = true;
            }
        }
        else if (! down && typed != notHeld)
        {
            if (const int note = std::exchange (typed, notHeld); note >= 0)
            {
                keyState.noteOff (getMidiChannel(), note, 0.0f);
                used = true;
            }
        }
    }

    const bool octaveDown = isKeyDown ('z'), octaveUp = isKeyDown ('x');

    if (! std::exchange (octaveKeyHeld, octaveDown || octaveUp) && octaveDown != octaveUp && ! isShortcut)
    {
        // Notes being held keep sounding, as each remembers what it is playing.
        typingLowestNote = juce::jlimit (24, 96, typingLowestNote + (octaveUp ? 12 : -12));
        repaint();
        used = true;

        if (onOctaveChange)
            onOctaveChange (typingLowestNote);
    }

    return used;
}

bool SampleKeyboard::keyPressed (const juce::KeyPress& key)
{
    // Claim only our own keys, so the DAW still gets the rest, such as Space.
    const auto mods = key.getModifiers();
    const auto letter = (char) juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) key.getKeyCode());
    return ! (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown())
        && key.getKeyCode() < 128
        && (typingKeys.find (letter) != std::string_view::npos || letter == 'z' || letter == 'x');
}

void SampleKeyboard::releaseTypedNotes()
{
    for (auto& typed : typedNotes)
        if (const int note = std::exchange (typed, notHeld); note >= 0)
            keyState.noteOff (getMidiChannel(), note, 0.0f);
}

void SampleKeyboard::focusGained (FocusChangeType)   { repaint(); }

void SampleKeyboard::focusLost (FocusChangeType cause)
{
    releaseTypedNotes();
    MidiKeyboardComponent::focusLost (cause);
    repaint();
}

void SampleKeyboard::drawTypingLetter (int note, juce::Graphics& g, juce::Rectangle<float> area) const
{
    const int index = note - typingLowestNote;

    if (index < 0 || index >= (int) typingKeys.size())
        return;

    // Faint until a click in the window makes typing work.
    const bool isDark = keyColour (note, juce::MidiMessage::isMidiNoteBlack (note) ? colours::blackKey : colours::whiteKey,
                                   false, false).getPerceivedBrightness() < 0.5f;
    g.setColour ((isDark ? colours::text : colours::panel).withAlpha (hasKeyboardFocus (false) ? 0.75f : 0.3f));
    g.setFont (juce::FontOptions (11.0f));
    g.drawText (juce::String::charToString ((juce::juce_wchar) typingKeys[(size_t) index]).toUpperCase(),
                area, juce::Justification::centred, false);
}

void SampleKeyboard::refresh (int selectedNote)
{
    // While one sample plays on all keys, its root key is the only one whose recording is in use.
    const int root = engine.isPitchingAllKeys() ? engine.getRootNote() : -1;
    const int activeRoot = root >= 0 && engine.getNumTakes (root) > 0 ? root : -1;
    const int reference = engine.getReferenceNote();

    bool changed = std::exchange (shownReference, reference) != reference;
    changed |= std::exchange (shownRoot, activeRoot) != activeRoot;
    changed |= std::exchange (selected, selectedNote) != selectedNote;

    for (int note = 0; note < SamplerEngine::numKeys; ++note)
        if (const auto state = engine.getKeyState (note); shown[(size_t) note] != state)
        {
            shown[(size_t) note] = state;
            changed = true;
        }

    for (int note = 0; note < SamplerEngine::numKeys; ++note)
        if (const auto takes = engine.getNumTakes (note); std::exchange (shownTakes[(size_t) note], takes) != takes)
            changed = true;

    if (changed)
        repaint();
}

juce::Colour SampleKeyboard::keyColour (int note, juce::Colour empty, bool isDown, bool isOver) const
{
    const auto state = shown[(size_t) note];
    auto c = note == shownReference       ? colours::reference
           : state == KeyState::recording ? colours::recording
           : shownRoot >= 0 && note != shownRoot ? empty.interpolatedWith (colours::loaded, 0.4f)
           : state == KeyState::loaded    ? colours::loaded
                                          : empty;
    if (isDown)       c = c.interpolatedWith (juce::Colours::black, 0.25f);
    else if (isOver)  c = c.interpolatedWith (juce::Colours::grey, 0.25f);
    return c;
}

void SampleKeyboard::drawWhiteNote (int note, juce::Graphics& g, juce::Rectangle<float> area,
                                    bool isDown, bool isOver, juce::Colour, juce::Colour)
{
    g.setColour (keyColour (note, colours::whiteKey, isDown, isOver));
    g.fillRect (area.withTrimmedRight (1.0f));

    if (note == selected)
    {
        g.setColour (colours::selected);
        g.drawRect (area.withTrimmedRight (1.0f), 3.0f);
    }

    if (note % 12 == 0)
    {
        g.setColour (colours::panel);
        g.setFont (juce::FontOptions (10.0f));
        g.drawText (noteName (note), area.withTrimmedBottom (4.0f), juce::Justification::centredBottom, false);
    }

    if (const int takes = shownTakes[(size_t) note]; takes > 1)
    {
        g.setColour (colours::panel);
        g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        g.drawText (juce::String (takes), area.withTrimmedBottom (15.0f), juce::Justification::centredBottom, false);
    }

    drawTypingLetter (note, g, area.withTop (area.getBottom() - 39.0f).withHeight (12.0f));
}

void SampleKeyboard::drawBlackNote (int note, juce::Graphics& g, juce::Rectangle<float> area,
                                    bool isDown, bool isOver, juce::Colour)
{
    g.setColour (colours::panel);
    g.fillRect (area);
    g.setColour (keyColour (note, colours::blackKey, isDown, isOver));
    g.fillRect (area.reduced (1.0f, 0.0f).withTrimmedBottom (1.0f));

    if (note == selected)
    {
        g.setColour (colours::selected);
        g.drawRect (area, 2.5f);
    }

    if (const int takes = shownTakes[(size_t) note]; takes > 1)
    {
        g.setColour (colours::panel);
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        g.drawText (juce::String (takes), area.withTrimmedBottom (4.0f), juce::Justification::centredBottom, false);
    }

    drawTypingLetter (note, g, area.withTop (area.getBottom() - 32.0f).withHeight (12.0f));
}

bool SampleKeyboard::mouseDownOnKey (int note, const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        if (onRightClick)
            onRightClick (note);

        return false;
    }

    if (e.mods.isCommandDown())   // Ctrl on Windows
    {
        engine.setReferenceNote (note);
        return false;             // not a key press, so it neither records nor plays the sample
    }

    return true;
}

void SampleKeyboard::mouseUp (const juce::MouseEvent& e)
{
    engine.setReferenceNote (-1);
    MidiKeyboardComponent::mouseUp (e);
}

bool SampleKeyboard::mouseDraggedToKey (int, const juce::MouseEvent&)
{
    return false;   // sliding across keys would leave a trail of accidental recordings
}

//==============================================================================
void WaveformView::showTake (const Take& t)
{
    if (t.sample != take.sample)
        hover = dragging = Handle::none;
    else if (t.edit == take.edit && live.empty())
        return;

    take = t;
    live.clear();
    repaint();
}

void WaveformView::addLiveLevel (float level)
{
    take = {};
    hover = dragging = Handle::none;
    live.push_back (level);
    repaint();
}

int WaveformView::getHandlePosition (Handle h) const
{
    switch (h)
    {
        case Handle::start:     return take.edit.start;
        case Handle::end:       return take.edit.end;
        case Handle::loopStart: return take.edit.loopStart;
        case Handle::loopEnd:   return take.edit.loopEnd;
        case Handle::none:      break;
    }
    return 0;
}

float WaveformView::getHandleX (Handle h) const
{
    const auto area = getWaveArea();
    const auto length = take.sample != nullptr ? take.sample->audio.getNumSamples() : 1;
    return area.getX() + area.getWidth() * (float) getHandlePosition (h) / (float) length;
}

WaveformView::Handle WaveformView::findHandle (juce::Point<float> p) const
{
    if (take.sample == nullptr)
        return Handle::none;

    // The nearer of a pair, if it's close enough. When both sit together, the side you're on decides.
    const auto nearest = [&] (Handle first, Handle second)
    {
        const auto a = std::abs (p.x - getHandleX (first)), b = std::abs (p.x - getHandleX (second));
        const bool useFirst = a < b || (getHandlePosition (first) == getHandlePosition (second) && p.x < getHandleX (first));
        return juce::jmin (a, b) > 10.0f ? Handle::none : useFirst ? first : second;
    };

    if (take.edit.loop && p.y > (float) getHeight() * 0.5f)
        if (const auto h = nearest (Handle::loopStart, Handle::loopEnd); h != Handle::none)
            return h;

    return nearest (Handle::start, Handle::end);
}

void WaveformView::setHover (Handle h)
{
    if (std::exchange (hover, h) != h)
    {
        setMouseCursor (h == Handle::none ? juce::MouseCursor::NormalCursor : juce::MouseCursor::LeftRightResizeCursor);
        repaint();
    }
}

void WaveformView::mouseMove (const juce::MouseEvent& e)   { setHover (findHandle (e.position)); }
void WaveformView::mouseExit (const juce::MouseEvent&)     { setHover (Handle::none); }

void WaveformView::mouseDown (const juce::MouseEvent& e)
{
    dragging = findHandle (e.position);
    setHover (dragging);
    dragPosition = getHandlePosition (dragging);
    lastDragX = e.position.x;
}

void WaveformView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging == Handle::none || take.sample == nullptr)
        return;

    const int length = take.sample->audio.getNumSamples();
    const auto samplesPerPixel = length / (double) getWaveArea().getWidth();
    dragPosition += (e.position.x - lastDragX) * samplesPerPixel * (e.mods.isShiftDown() ? 0.05 : 1.0);
    lastDragX = e.position.x;

    // Each point stops at its partner instead of pushing it along.
    auto edit = take.edit;
    const int position = juce::roundToInt (juce::jlimit (0.0, (double) length, dragPosition));

    switch (dragging)
    {
        case Handle::start:     edit.start     = juce::jmin (position, edit.end - Edit::minLength); break;
        case Handle::end:       edit.end       = juce::jmax (position, edit.start + Edit::minLength); break;
        case Handle::loopStart: edit.loopStart = position; break;
        case Handle::loopEnd:   edit.loopEnd   = juce::jmax (position, edit.loopStart + Edit::minLoopLength); break;
        case Handle::none:      break;
    }

    take.edit = edit.constrained (length);
    repaint();

    if (onEdit)
        onEdit (take);
}

void WaveformView::mouseUp (const juce::MouseEvent& e)
{
    dragging = Handle::none;
    setHover (findHandle (e.position));
    repaint();
}

juce::String WaveformView::getDragText() const
{
    if (dragging == Handle::none || take.sample == nullptr)
        return {};

    const auto name = dragging == Handle::start     ? "Start "
                    : dragging == Handle::end       ? "End "
                    : dragging == Handle::loopStart ? "Loop start "
                                                    : "Loop end ";
    return name + juce::String (getHandlePosition (dragging) / take.sample->sampleRate, 3)
         + " s   (hold Shift for fine control)";
}

void WaveformView::drawHandle (juce::Graphics& g, Handle h, juce::Colour colour) const
{
    const auto area = getWaveArea();
    const auto x = getHandleX (h);
    const bool active = h == hover || h == dragging;
    const bool isLoop = h == Handle::loopStart || h == Handle::loopEnd;
    const bool opensRight = h == Handle::start || h == Handle::loopStart;

    g.setColour (active ? colour.brighter (0.6f) : colour);
    g.fillRect (juce::Rectangle<float> (x - (active ? 1.0f : 0.5f), area.getY(), active ? 2.0f : 1.0f, area.getHeight()));

    // A flag pointing into the region: at the top for start and end, at the bottom for the loop.
    const auto y = isLoop ? area.getBottom() : area.getY();
    const auto dx = opensRight ? 9.0f : -9.0f;
    const auto dy = isLoop ? -11.0f : 11.0f;
    juce::Path flag;
    flag.addTriangle (x, y, x + dx, y, x, y + dy);
    g.fillPath (flag);
}

void WaveformView::paint (juce::Graphics& g)
{
    g.setColour (colours::panel);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 4.0f);

    const auto area = getWaveArea();
    const auto middle = area.getCentreY();
    const auto half = area.getHeight() * 0.5f;
    const int width = (int) area.getWidth();

    const auto drawColumn = [&] (int x, float low, float high)
    {
        const auto top    = middle - juce::jlimit (-1.0f, 1.0f, high) * half;
        const auto bottom = middle - juce::jlimit (-1.0f, 1.0f, low) * half;
        g.fillRect (area.getX() + (float) x, top, 1.0f, juce::jmax (1.0f, bottom - top));
    };

    if (! live.empty())
    {
        g.setColour (colours::recording);
        const int count = (int) live.size();
        const int perColumn = 1 + count / juce::jmax (1, width);   // squeeze long recordings to fit

        for (int i = 0; i < count; ++i)
            drawColumn (i / perColumn, -live[(size_t) i], live[(size_t) i]);
    }
    else if (take.sample != nullptr)
    {
        const auto& audio = take.sample->audio;
        const auto& edit = take.edit;
        const auto length = (juce::int64) audio.getNumSamples();
        const auto gain = edit.getGain();
        const auto loopX = getHandleX (Handle::loopStart), loopEndX = getHandleX (Handle::loopEnd);

        if (edit.loop)
        {
            g.setColour (colours::loop.withAlpha (0.14f));
            g.fillRect (area.withLeft (loopX).withRight (loopEndX));
        }

        for (int x = 0; x < width; ++x)
        {
            const auto start = (int) (length * x / width);
            const auto end = juce::jmin ((int) length, juce::jmax (start + 1, (int) (length * (x + 1) / width)));

            if (end <= start)
                continue;

            const auto range = audio.findMinMax (0, start, end - start);
            const auto low = range.getStart() * gain, high = range.getEnd() * gain;
            const bool plays = end > edit.start && start < edit.end;
            const bool clips = juce::jmax (-low, high) > 1.0f;
            g.setColour (! plays ? colours::outline : clips ? colours::recording : colours::loaded);
            drawColumn (x, low, high);
        }

        if (edit.loop)
        {
            // The crossfade: this stretch fades out while the one before the loop start fades in.
            const auto fadeWidth = area.getWidth() * (float) edit.getCrossfade() / (float) length;
            g.setColour (colours::loop);
            g.drawLine (loopEndX - fadeWidth, area.getY(), loopEndX, area.getBottom(), 1.5f);
            g.drawLine (loopX - fadeWidth, area.getBottom(), loopX, area.getY(), 1.5f);
            drawHandle (g, Handle::loopStart, colours::loop);
            drawHandle (g, Handle::loopEnd, colours::loop);
        }

        drawHandle (g, Handle::start, colours::text);
        drawHandle (g, Handle::end, colours::text);
    }
    else
    {
        g.setColour (colours::outline);
        g.fillRect (area.withY (middle).withHeight (1.0f));
    }
}

//==============================================================================
HoldSamplerEditor::HoldSamplerEditor (HoldSamplerProcessor& p)
    : AudioProcessorEditor (p), sampler (p), engine (p.engine), keyboard (p),
      outputAttachment  (p.parameters, "output", output),
      releaseAttachment (p.parameters, "release", release),
      oneShotAttachment (p.parameters, "oneShot", oneShot),
      monitorAttachment (p.parameters, "monitor", monitor)
{
    look.setColour (juce::Slider::rotarySliderFillColourId, colours::loaded);
    look.setColour (juce::Slider::rotarySliderOutlineColourId, colours::outline);
    look.setColour (juce::Slider::thumbColourId, colours::text);
    look.setColour (juce::TextButton::buttonColourId, colours::background);
    look.setColour (juce::ComboBox::outlineColourId, colours::outline);
    look.setColour (juce::ToggleButton::tickColourId, colours::loaded);
    setLookAndFeel (&look);

    title.setText (JucePlugin_Name, juce::dontSendNotification);
    title.setFont (juce::FontOptions (18.0f, juce::Font::bold));
    selectedKey.setFont (juce::FontOptions (22.0f, juce::Font::bold));
    selectedKey.setColour (juce::Label::textColourId, colours::selected.brighter (0.3f));
    status.setFont (juce::FontOptions (14.0f));
    outputLabel.setText ("Output", juce::dontSendNotification);
    releaseLabel.setText ("Release", juce::dontSendNotification);

    crossfadeLabel.setText ("Crossfade", juce::dontSendNotification);

    crossfade.setSliderStyle (juce::Slider::LinearHorizontal);
    crossfade.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    crossfade.setColour (juce::Slider::trackColourId, colours::loop);
    crossfade.setTextBoxStyle (juce::Slider::TextBoxRight, false, 86, 18);
    crossfade.setRange (0.0, 1000.0, 1.0);
    crossfade.setSkewFactorFromMidPoint (100.0);
    crossfade.textFromValueFunction = [this] (double ms)
    {
        // Show what will really be heard when there isn't enough audio before the loop start.
        const auto& [sample, edit] = shownTake;
        const auto limit = sample != nullptr ? edit.getCrossfade() * 1000.0 / sample->sampleRate : ms;
        return limit < ms - 1.0 ? juce::String (juce::roundToInt (limit)) + " ms (max)"
                                : juce::String (juce::roundToInt (ms)) + " ms";
    };
    gainLabel.setText ("Gain", juce::dontSendNotification);
    gain.setSliderStyle (juce::Slider::LinearVertical);
    gain.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    gain.setColour (juce::Slider::trackColourId, colours::loaded);
    gain.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 62, 18);
    gain.setRange (-Edit::maxGainDb, Edit::maxGainDb, 0.1);
    gain.setDoubleClickReturnValue (true, 0.0);
    gain.setTextValueSuffix (" dB");
    gain.onValueChange = [this] { changeEdit ([this] (Edit& e) { e.gainDb = (float) gain.getValue(); }); };

    crossfade.onValueChange = [this]
    {
        changeEdit ([this] (Edit& e) { e.crossfade = juce::roundToInt (crossfade.getValue() * 0.001 * shownTake.sample->sampleRate); });
    };
    normalize.onClick = [this] { normalizeMenu(); };
    trim.onClick = [this] { trimSilence(); };
    pitchAll.onClick = [this] { setPitchAllKeys (pitchAll.getToggleState(), selectedNote); };
    loop.onClick = [this] { changeEdit ([this] (Edit& e) { e.loop = loop.getToggleState(); }); };
    waveform.onEdit = [this] (const Take& t) { if (selectedNote >= 0) engine.setEdit (selectedNote, t.sample, t.edit); };
    previousTake.onClick = [this] { stepTake (-1); };
    nextTake.onClick = [this] { stepTake (1); };

    for (auto* l : { &outputLabel, &releaseLabel, &crossfadeLabel, &takeLabel, &gainLabel })
    {
        l->setJustificationType (juce::Justification::centred);
        l->setColour (juce::Label::textColourId, colours::dimText);
        l->setFont (juce::FontOptions (13.0f));
    }

    output.setTextValueSuffix (" dB");
    release.setTextValueSuffix (" ms");

    for (auto* s : { &output, &release })
    {
        s->setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s->setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 72, 18);
    }

    // Keep typing on the computer keyboard going to the piano after using a control.
    for (auto* c : std::initializer_list<juce::Component*> { &output, &release, &oneShot, &monitor, &clearKey, &clearAll,
                                                                &addTakes, &save, &load, &loop, &crossfade,
                                                                &previousTake, &nextTake, &trim, &pitchAll, &gain, &normalize })
        c->setWantsKeyboardFocus (false);

    for (auto* c : std::initializer_list<juce::Component*> { &title, &selectedKey, &status, &normalize, &trim, &pitchAll, &gainLabel, &gain, &waveform, &outputLabel, &releaseLabel,
                                                             &output, &release, &oneShot, &monitor,
                                                             &clearKey, &clearAll, &addTakes, &save, &load, &loop, &crossfadeLabel, &crossfade,
                                                             &previousTake, &takeLabel, &nextTake, &keyboard })
        addAndMakeVisible (c);

    keyboard.onRightClick = [this] (int note) { clearKeyMenu (note); };
    keyboard.onOctaveChange = [this] (int lowestNote)
    {
        showNotice ("Computer keys now start at " + noteName (lowestNote) + ". Z and X change the octave.");
    };
    clearKey.onClick = [this] { if (selectedNote >= 0) engine.clear (selectedNote); };
    clearAll.onClick = [this] { clearAllMenu(); };
    save.onClick = [this] { saveSet(); };
    load.onClick = [this] { loadSetMenu(); };

    addTakes.setClickingTogglesState (true);
    addTakes.setColour (juce::TextButton::buttonOnColourId, colours::recording);
    addTakes.setToggleState (sampler.addTakes, juce::dontSendNotification);
    addTakes.onClick = [this] { sampler.addTakes = addTakes.getToggleState(); };

   #if JucePlugin_Build_Standalone
    // The standalone app mutes its input by default to prevent feedback. Input is only passed
    // through when monitoring is on, so with it off it is safe (and necessary) to unmute.
    if (juce::JUCEApplicationBase::isStandaloneApp() && ! monitor.getToggleState())
        if (auto* holder = juce::StandalonePluginHolder::getInstance())
            holder->getMuteInputValue().setValue (false);
   #endif

    setSize (936, 460);
    startTimerHz (30);
    timerCallback();
}

HoldSamplerEditor::~HoldSamplerEditor()
{
    setLookAndFeel (nullptr);
}

void HoldSamplerEditor::clearKeyMenu (int note)
{
    juce::PopupMenu menu;
    const int takes = engine.getNumTakes (note);

    if (takes > 1)
    {
        for (int i = 0; i < takes; ++i)
            if (const auto s = engine.getSample (note, i))
                menu.addItem ("Remove take " + juce::String (i + 1) + "  ("
                                + juce::String (s->audio.getNumSamples() / s->sampleRate, 2) + " s)",
                              [safe = SafePointer (this), note, s] { if (safe != nullptr) safe->engine.removeTake (note, s); });

        menu.addSeparator();
    }

    menu.addItem ("Play " + noteName (note) + " on all keys", takes > 0, engine.isPitchingAllKeys() && engine.getRootNote() == note,
                  [safe = SafePointer (this), note] { if (safe != nullptr) safe->setPitchAllKeys (true, note); });
    menu.addSeparator();
    menu.addItem ("Clear " + noteName (note) + (takes > 1 ? " (all " + juce::String (takes) + " takes)" : juce::String()),
                  takes > 0, false,
                  [safe = SafePointer (this), note] { if (safe != nullptr) safe->engine.clear (note); });
    menu.showMenuAsync ({});
}

int HoldSamplerEditor::countRecordings() const
{
    int count = 0;
    for (int note = 0; note < SamplerEngine::numKeys; ++note)
        count += engine.getNumTakes (note);
    return count;
}

void HoldSamplerEditor::changeEdit (const std::function<void (Edit&)>& change)
{
    if (shownTake.sample == nullptr)
        return;

    change (shownTake.edit);
    engine.setEdit (selectedNote, shownTake.sample, shownTake.edit);
}

int HoldSamplerEditor::findSelectedNote() const
{
    if (const int root = engine.getRootNote(); engine.isPitchingAllKeys() && root >= 0
                                               && engine.getKeyState (root) != KeyState::empty)
        return root;

    if (const int note = engine.getLastPlayedNote(); note >= 0)
        return note;

    // Nothing played yet, as when a project has just been opened: show the first recording.
    for (int note = 0; note < SamplerEngine::numKeys; ++note)
        if (engine.getNumTakes (note) > 0)
            return note;

    return -1;
}

void HoldSamplerEditor::setPitchAllKeys (bool shouldPitch, int root)
{
    // With an empty key selected, leave the root open: the next key pressed becomes it.
    engine.setPitchAllKeys (shouldPitch, root >= 0 && engine.getNumTakes (root) > 0 ? root : -1);
}

void HoldSamplerEditor::trimSilence()
{
    if (shownTake.sample == nullptr)
        return;

    const auto before = shownTake.edit;
    const auto length = shownTake.sample->audio.getNumSamples();
    changeEdit ([&] (Edit& e)
    {
        // Measured on the whole recording, so it also undoes a trim that went too far.
        e.start = 0;
        e.end = length;
        e = e.withSilenceTrimmed (*shownTake.sample);
    });

    const auto& edit = shownTake.edit;
    const auto seconds = [&] (int samples) { return juce::String (samples / shownTake.sample->sampleRate, 2) + " s"; };

    if (edit.start == 0 && edit.end == length)
        showNotice ("No silence found at either end.");
    else if (edit == before)
        showNotice ("Already trimmed.");
    else
        showNotice ("Trimmed " + seconds (edit.start) + " from the start and " + seconds (length - edit.end) + " from the end.");
}

void HoldSamplerEditor::normalizeMenu()
{
    const int onKey = selectedNote >= 0 ? engine.getNumTakes (selectedNote) : 0;
    const int total = countRecordings();
    const auto takes = [] (int n) { return juce::String (n) + (n == 1 ? " take" : " takes"); };

    juce::PopupMenu menu;
    menu.addSectionHeader ("Match loudness (replaces each take's gain)");
    menu.addItem (onKey > 0 ? noteName (selectedNote) + " only (" + takes (onKey) + ")" : juce::String ("Selected key only"),
                  onKey > 0, false,
                  [safe = SafePointer (this), note = selectedNote] { if (safe != nullptr) safe->normalizeTakes (note); });
    menu.addItem ("All keys (" + takes (total) + ")", total > 0, false,
                  [safe = SafePointer (this)] { if (safe != nullptr) safe->normalizeTakes (-1); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (normalize));
}

void HoldSamplerEditor::normalizeTakes (int note)
{
    const auto result = engine.normalize (note);
    const auto matched = result.numTakes - result.numOutOfRange;

    showNotice (result.numOutOfRange == 0
                    ? "Matched the loudness of " + juce::String (matched) + (matched == 1 ? " take." : " takes.")
                    : juce::String (result.numOutOfRange) + " of " + juce::String (result.numTakes)
                          + " takes couldn't be matched: the levels are too far apart.");
}

void HoldSamplerEditor::stepTake (int direction)
{
    if (const int count = selectedNote >= 0 ? engine.getNumTakes (selectedNote) : 0; count > 1)
        engine.cueTake (selectedNote, (engine.getCurrentTake (selectedNote) + direction + count) % count);
}

void HoldSamplerEditor::updateLoopControls()
{
    const bool hasTake = shownTake.sample != nullptr;
    const auto& edit = shownTake.edit;

    trim.setEnabled (hasTake);
    pitchAll.setToggleState (engine.isPitchingAllKeys(), juce::dontSendNotification);
    loop.setEnabled (hasTake);
    loop.setToggleState (hasTake && edit.loop, juce::dontSendNotification);
    crossfade.setEnabled (hasTake && edit.loop);
    crossfadeLabel.setEnabled (hasTake && edit.loop);

    gain.setEnabled (hasTake);
    gainLabel.setEnabled (hasTake);

    if (! gain.isMouseButtonDown())
        gain.setValue (hasTake ? edit.gainDb : 0.0f, juce::dontSendNotification);

    if (hasTake && ! crossfade.isMouseButtonDown())
        crossfade.setValue (edit.crossfade * 1000.0 / shownTake.sample->sampleRate, juce::dontSendNotification);

    crossfade.updateText();

    const int count = selectedNote >= 0 ? engine.getNumTakes (selectedNote) : 0;
    takeLabel.setText ("Take " + juce::String (juce::jmin (count, engine.getCurrentTake (juce::jmax (0, selectedNote)) + 1))
                         + " of " + juce::String (count), juce::dontSendNotification);

    for (auto* c : std::initializer_list<juce::Component*> { &previousTake, &takeLabel, &nextTake })
        c->setVisible (count > 1);
}

void HoldSamplerEditor::showNotice (const juce::String& text)
{
    noticeText = text;
    noticeUntil = juce::Time::getMillisecondCounter() + 5000;
}

void HoldSamplerEditor::saveSet()
{
    if (countRecordings() == 0)
    {
        showNotice ("Nothing to save yet. Record a key first.");
        return;
    }

    using Flags = juce::FileBrowserComponent;
    chooser = std::make_unique<juce::FileChooser> ("Save sample set",
                                                   setFile.isDirectory() ? setFile.getChildFile ("My samples.holdset") : setFile,
                                                   "*.holdset");
    chooser->launchAsync (Flags::saveMode | Flags::canSelectFiles | Flags::warnAboutOverwriting,
                          [this] (const juce::FileChooser& c)
    {
        if (c.getResult() == juce::File())
            return;

        const auto file = c.getResult().withFileExtension ("holdset");

        if (engine.saveSet (file))
        {
            setFile = file;
            showNotice ("Saved " + file.getFileNameWithoutExtension() + ".");
        }
        else
        {
            showNotice ("Couldn't save there. Check that you can write to that folder and that the disk isn't full.");
        }
    });
}

void HoldSamplerEditor::loadSetMenu()
{
    const int count = countRecordings();

    if (count == 0 || ! engine.hasUnsavedChanges())
    {
        loadSet();
        return;
    }

    // A second click to confirm, since loading replaces takes that may not be in a set.
    juce::PopupMenu menu;
    menu.addSectionHeader ("Anything not saved in a set will be lost");
    menu.addItem ("Replace " + juce::String (count) + (count == 1 ? " take" : " takes") + " on the keys...",
                  [safe = SafePointer (this)] { if (safe != nullptr) safe->loadSet(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (load));
}

void HoldSamplerEditor::loadSet()
{
    using Flags = juce::FileBrowserComponent;
    chooser = std::make_unique<juce::FileChooser> ("Load sample set", setFile, "*.holdset");
    chooser->launchAsync (Flags::openMode | Flags::canSelectFiles, [this] (const juce::FileChooser& c)
    {
        const auto file = c.getResult();

        if (file == juce::File())
            return;

        if (engine.loadSet (file))
        {
            setFile = file;
            showNotice ("Loaded " + file.getFileNameWithoutExtension() + ".");
        }
        else
        {
            showNotice ("Couldn't read that file. Your current recordings haven't changed.");
        }
    });
}

void HoldSamplerEditor::clearAllMenu()
{
    const int count = countRecordings();

    // A second click to confirm, since this can't be undone.
    juce::PopupMenu menu;
    if (count > 0)
        menu.addSectionHeader (engine.hasUnsavedChanges() ? "Anything not saved in a set will be lost"
                                                          : "Your saved set won't be affected");

    menu.addItem (count == 0 ? juce::String ("No takes to remove")
                             : "Remove " + juce::String (count) + (count == 1 ? " take" : " takes") + " from the keys",
                  count > 0, false,
                  [safe = SafePointer (this)] { if (safe != nullptr) safe->engine.clearAll(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (clearAll));
}

void HoldSamplerEditor::timerCallback()
{
    const auto peak = engine.takeInputPeak();
    // Keep typing going to the piano whenever this window is in use and nothing else needs the keys. A
    // DAW keeps the keyboard for its own shortcuts until the plugin is clicked.
    if (const auto* peer = getPeer(); peer != nullptr && peer->isFocused())
        if (auto* focused = getCurrentlyFocusedComponent(); focused == nullptr || focused == this || ! isParentOf (focused))
            if (focused == nullptr || focused->getPeer() == peer)
                keyboard.grabKeyboardFocus();

    meterLevel = juce::jmax (peak, meterLevel * 0.85f);
    repaint (meterArea);

    selectedNote = findSelectedNote();

    const bool isRecording = selectedNote >= 0 && engine.getKeyState (selectedNote) == KeyState::recording;
    shownTake = selectedNote >= 0 && ! isRecording ? engine.getTake (selectedNote, engine.getCurrentTake (selectedNote)) : Take();

    if (isRecording)
        waveform.addLiveLevel (peak);
    else
        waveform.showTake (shownTake);

    updateLoopControls();
    keyboard.refresh (selectedNote);
    updateStatus();
}

void HoldSamplerEditor::updateStatus()
{
    const auto now = juce::Time::getMillisecondCounter();
    const auto name = selectedNote >= 0 ? noteName (selectedNote) : juce::String();
    const auto state = selectedNote >= 0 ? engine.getKeyState (selectedNote) : KeyState::empty;

    switch (engine.takeNotice())
    {
        case SamplerEngine::Notice::tooShort:
            showNotice ("Too short to keep. Hold the key while the sound plays.");
            break;
        case SamplerEngine::Notice::silent:
            showNotice ("No input heard, so nothing was kept. Check that audio is reaching the plugin.");
            break;
        case SamplerEngine::Notice::full:
            showNotice ("That key already has " + juce::String (SamplerEngine::maxTakes) + " takes. Right-click it to remove one.");
            break;
        case SamplerEngine::Notice::none:
            break;
    }

    juce::String text;

    if (const int note = engine.getReferenceNote(); note >= 0)
        text = "Reference " + noteName (note) + "  "
                 + juce::String (juce::MidiMessage::getMidiNoteInHertz (note), 1) + " Hz";
    else if (const auto drag = waveform.getDragText(); drag.isNotEmpty())
        text = drag;
    else if (state == KeyState::recording)
        text = "Recording  " + juce::String (engine.getRecordedSeconds (selectedNote), 1) + " s";
    else if (now < noticeUntil)
        text = noticeText;
    else if (sampler.addTakes)
        text = "Hold any key to record another take. Turn off Add takes to play.";
    else if (const auto& [s, edit] = shownTake; s != nullptr)
        text = (engine.getNumTakes (selectedNote) > 1 ? takeLabel.getText() + ", " : juce::String())
                 + juce::String ((edit.end - edit.start) / s->sampleRate, 2) + " s"
                 + (engine.isPitchingAllKeys() ? ", playing on all keys" : "");
    else if (engine.isPitchingAllKeys())
        text = "Hold a key to record the sample for all keys.";
    else if (selectedNote >= 0)
        text = "Empty. Hold this key to record it.";
    else
        text = "Hold an empty key to record, then again to play. Cmd+click to hear a key's pitch.";

    selectedKey.setText (name, juce::dontSendNotification);
    status.setText (text, juce::dontSendNotification);
    status.setColour (juce::Label::textColourId, state == KeyState::recording && engine.getReferenceNote() < 0
                                                       ? colours::recording : colours::dimText);
    clearKey.setEnabled (state == KeyState::loaded);
}

void HoldSamplerEditor::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);

    // Input meter, -60 to 0 dB
    const auto area = meterArea.toFloat();
    const auto db = juce::Decibels::gainToDecibels (meterLevel, -60.0f);
    const auto level = juce::jlimit (0.0f, 1.0f, juce::jmap (db, -60.0f, 0.0f, 0.0f, 1.0f));
    g.setColour (colours::panel);
    g.fillRect (area);
    g.setColour (meterLevel >= 1.0f ? colours::recording : colours::loaded);
    g.fillRect (area.withTop (area.getBottom() - area.getHeight() * level));
}

void HoldSamplerEditor::resized()
{
    auto area = getLocalBounds();
    keyboard.setBounds (area.removeFromBottom (130));
    keyboard.setKeyWidth ((float) getWidth() / 52.0f);   // 88 keys have 52 white ones

    area.reduce (16, 12);
    auto header = area.removeFromTop (28);
    title.setBounds (header.removeFromLeft (160));
    load.setBounds (header.removeFromRight (95));
    header.removeFromRight (8);
    save.setBounds (header.removeFromRight (95));
    selectedKey.setBounds (header.removeFromLeft (64));
    status.setBounds (header);
    area.removeFromTop (10);

    auto controls = area.removeFromRight (300);
    area.removeFromRight (16);
    meterArea = area.removeFromLeft (8);
    area.removeFromLeft (8);

    auto strip = area.removeFromBottom (26);
    area.removeFromBottom (8);
    auto gainArea = area.removeFromRight (62);
    area.removeFromRight (4);
    gainLabel.setBounds (gainArea.removeFromTop (18));
    gain.setBounds (gainArea);
    waveform.setBounds (area);
    loop.setBounds (strip.removeFromLeft (70));
    crossfadeLabel.setBounds (strip.removeFromLeft (74));
    crossfade.setBounds (strip.removeFromLeft (190));
    strip.removeFromLeft (6);
    trim.setBounds (strip.removeFromLeft (96));
    nextTake.setBounds (strip.removeFromRight (22).reduced (5, 6));
    takeLabel.setBounds (strip.removeFromRight (84));
    previousTake.setBounds (strip.removeFromRight (22).reduced (5, 6));

    auto buttons = controls.removeFromBottom (28);
    clearKey.setBounds (buttons.removeFromLeft (146));
    clearAll.setBounds (buttons.removeFromRight (146));
    controls.removeFromBottom (6);
    buttons = controls.removeFromBottom (28);
    addTakes.setBounds (buttons.removeFromLeft (146));
    normalize.setBounds (buttons.removeFromRight (146));
    controls.removeFromBottom (10);

    pitchAll.setBounds (controls.removeFromBottom (26));
    controls.removeFromBottom (2);
    auto toggles = controls.removeFromBottom (26);
    oneShot.setBounds (toggles.removeFromLeft (145));
    monitor.setBounds (toggles.removeFromRight (145));
    controls.removeFromBottom (6);

    auto left = controls.removeFromLeft (145), right = controls.removeFromRight (145);
    outputLabel.setBounds (left.removeFromTop (18));
    output.setBounds (left);
    releaseLabel.setBounds (right.removeFromTop (18));
    release.setBounds (right);
}
