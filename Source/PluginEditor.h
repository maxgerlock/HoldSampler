#pragma once

#include "PluginProcessor.h"
#include <string_view>

/** Piano keyboard that colours each key by whether it is empty, recording or filled.

    It also plays from the computer keyboard: A W S E D... are piano keys, Z and X change octave. This
    replaces JUCE's version, which stops notes while Shift is held and has no octave keys. */
class SampleKeyboard : public juce::MidiKeyboardComponent
{
public:
    explicit SampleKeyboard (HoldSamplerProcessor&);
    ~SampleKeyboard() override;

    std::function<void (int note)> onRightClick;
    std::function<void (int lowestNote)> onOctaveChange;
    std::function<bool (int keyCode)> isKeyDown = [] (int k) { return juce::KeyPress::isKeyCurrentlyDown (k); };
    void refresh (int selectedNote);   // repaints if anything has changed
    bool keyStateChanged (bool) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override;
    bool mouseDownOnKey (int, const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    void drawWhiteNote (int, juce::Graphics&, juce::Rectangle<float>, bool, bool, juce::Colour, juce::Colour) override;
    void drawBlackNote (int, juce::Graphics&, juce::Rectangle<float>, bool, bool, juce::Colour) override;
    bool mouseDraggedToKey (int, const juce::MouseEvent&) override;
    void releaseTypedNotes();
    void drawTypingLetter (int note, juce::Graphics&, juce::Rectangle<float> area) const;
    juce::Colour keyColour (int note, juce::Colour empty, bool isDown, bool isOver) const;

    SamplerEngine& engine;
    juce::MidiKeyboardState& keyState;
    std::array<SamplerEngine::KeyState, SamplerEngine::numKeys> shown {};
    std::array<int, SamplerEngine::numKeys> shownTakes {};
    static constexpr std::string_view typingKeys { "awsedftgyhujkolp;" };   // upwards from C
    enum : int { notHeld = -1, ignored = -2 };
    std::array<int, typingKeys.size()> typedNotes;   // what each key is playing
    int typingLowestNote = 60;
    bool octaveKeyHeld = false;

    int shownReference = -1, shownRoot = -1, selected = -1;
};

/** Shows the selected take with draggable start, end and loop points, or the input level while recording.
    Start and end are dragged by the upper half of the display, loop points by the lower half. */
class WaveformView : public juce::Component
{
public:
    std::function<void (const Take&)> onEdit;

    void showTake (const Take&);
    void addLiveLevel (float);
    juce::String getDragText() const;      // describes the point being dragged, or empty

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    enum class Handle { none, start, end, loopStart, loopEnd };
    float getHandleX (Handle) const;

private:
    juce::Rectangle<float> getWaveArea() const   { return getLocalBounds().toFloat().reduced (8.0f); }
    int getHandlePosition (Handle) const;
    Handle findHandle (juce::Point<float>) const;
    void setHover (Handle);
    void drawHandle (juce::Graphics&, Handle, juce::Colour) const;

    Take take;
    std::vector<float> live;
    Handle hover = Handle::none, dragging = Handle::none;
    double dragPosition = 0.0;
    float lastDragX = 0.0f;
};

class HoldSamplerEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit HoldSamplerEditor (HoldSamplerProcessor&);
    ~HoldSamplerEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    using APVTS = juce::AudioProcessorValueTreeState;

    void timerCallback() override;
    void updateStatus();
    void clearKeyMenu (int note);
    void clearAllMenu();
    void saveSet();
    void loadSetMenu();
    void loadSet();
    void showNotice (const juce::String&);
    int countRecordings() const;
    int findSelectedNote() const;
    void setPitchAllKeys (bool, int root);
    void trimSilence();
    void normalizeMenu();
    void normalizeTakes (int note);
    void updateLoopControls();
    void changeEdit (const std::function<void (Edit&)>&);
    void stepTake (int direction);

    HoldSamplerProcessor& sampler;
    SamplerEngine& engine;

    juce::LookAndFeel_V4 look;
    SampleKeyboard keyboard;
    WaveformView waveform;
    juce::Label title, selectedKey, status, outputLabel, releaseLabel, crossfadeLabel, takeLabel, gainLabel;
    juce::Slider output, release, crossfade, gain;
    juce::ToggleButton oneShot { "One-shot" }, monitor { "Monitor input" }, loop { "Loop" }, pitchAll { "Play one sample on all keys" };
    juce::TextButton clearKey { "Clear key" }, clearAll { "Clear all..." },
                     addTakes { "Add takes" }, save { "Save set..." }, load { "Load set..." }, trim { "Trim silence" }, normalize { "Normalize..." };
    juce::ArrowButton previousTake { "Previous take", 0.5f, juce::Colour (0xff9aa4ad) },
                      nextTake { "Next take", 0.0f, juce::Colour (0xff9aa4ad) };

    APVTS::SliderAttachment outputAttachment, releaseAttachment;
    APVTS::ButtonAttachment oneShotAttachment, monitorAttachment;

    std::unique_ptr<juce::FileChooser> chooser;
    juce::File setFile = juce::File::getSpecialLocation (juce::File::userMusicDirectory);

    juce::Rectangle<int> meterArea;
    float meterLevel = 0.0f;
    int selectedNote = -1;
    Take shownTake;
    juce::String noticeText;
    juce::uint32 noticeUntil = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HoldSamplerEditor)
};
