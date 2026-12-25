#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "SamplerEngine.h"

class HoldSamplerProcessor : public juce::AudioProcessor
{
public:
    HoldSamplerProcessor();

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                          { return true; }

    const juce::String getName() const override              { return JucePlugin_Name; }
    bool acceptsMidi() const override                        { return true; }
    bool producesMidi() const override                       { return false; }
    double getTailLengthSeconds() const override             { return 0.0; }

    int getNumPrograms() override                            { return 1; }
    int getCurrentProgram() override                         { return 0; }
    void setCurrentProgram (int) override                    {}
    const juce::String getProgramName (int) override         { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::AudioProcessorValueTreeState parameters;
    juce::MidiKeyboardState keyboardState;
    SamplerEngine engine;
    std::atomic<bool> addTakes { false };   // not saved, so a project never reopens ready to record

private:
    std::atomic<float>* output  = parameters.getRawParameterValue ("output");
    std::atomic<float>* release = parameters.getRawParameterValue ("release");
    std::atomic<float>* oneShot = parameters.getRawParameterValue ("oneShot");
    std::atomic<float>* monitor = parameters.getRawParameterValue ("monitor");

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HoldSamplerProcessor)
};
