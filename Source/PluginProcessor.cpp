#include "PluginProcessor.h"
#include "PluginEditor.h"

static juce::AudioProcessorValueTreeState::ParameterLayout createParameters()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "output", 1 }, "Output",
                                                       NormalisableRange<float> (-36.0f, 12.0f, 0.1f), 0.0f,
                                                       AudioParameterFloatAttributes().withLabel ("dB")));

    NormalisableRange<float> releaseRange (5.0f, 5000.0f, 1.0f);
    releaseRange.setSkewForCentre (300.0f);
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "release", 1 }, "Release", releaseRange, 50.0f,
                                                       AudioParameterFloatAttributes().withLabel ("ms")));

    layout.add (std::make_unique<AudioParameterBool> (ParameterID { "oneShot", 1 }, "One-shot", false));
    layout.add (std::make_unique<AudioParameterBool> (ParameterID { "monitor", 1 }, "Monitor input", false));
    return layout;
}

HoldSamplerProcessor::HoldSamplerProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      parameters (*this, nullptr, "Parameters", createParameters())
{
}

bool HoldSamplerProcessor::isBusesLayoutSupported (const BusesLayout& layout) const
{
    const auto in = layout.getMainInputChannelSet();
    return layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        && (in.isDisabled() || in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
}

void HoldSamplerProcessor::prepareToPlay (double sampleRate, int)
{
    engine.prepare (sampleRate);
}

void HoldSamplerProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    const juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();

    keyboardState.processNextMidiBuffer (midi, 0, numSamples, true);  // adds on-screen key presses

    int numInputs = getMainBusNumInputChannels();

    if (numInputs == 1)
    {
        buffer.copyFrom (1, 0, buffer, 0, 0, numSamples);
        numInputs = 2;
    }
    else if (numInputs == 0)
    {
        buffer.clear();
    }

    SamplerEngine::Settings settings;
    settings.outputGain     = juce::Decibels::decibelsToGain (output->load());
    settings.releaseSeconds = release->load() * 0.001f;
    settings.oneShot        = oneShot->load() > 0.5f;
    settings.monitorInput   = monitor->load() > 0.5f;
    settings.allowRecording = ! isNonRealtime();   // a bounce should never fill empty keys

    settings.addTakes       = addTakes;

    engine.process (buffer, numInputs, midi, settings);
    midi.clear();
}

void HoldSamplerProcessor::getStateInformation (juce::MemoryBlock& data)
{
    juce::MemoryOutputStream out (data, false);
    parameters.copyState().writeToStream (out);
    engine.save (out);
}

void HoldSamplerProcessor::setStateInformation (const void* data, int size)
{
    juce::MemoryInputStream in (data, (size_t) size, false);
    const auto tree = juce::ValueTree::readFromStream (in);

    if (tree.hasType (parameters.state.getType()))
    {
        parameters.replaceState (tree);
        engine.load (in);
    }
}

juce::AudioProcessorEditor* HoldSamplerProcessor::createEditor()
{
    return new HoldSamplerEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new HoldSamplerProcessor();
}
