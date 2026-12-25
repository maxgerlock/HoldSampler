cmake_minimum_required(VERSION 3.22)
project(HoldSampler VERSION 0.1.0 LANGUAGES C CXX OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")

add_subdirectory(libs/JUCE)

juce_add_plugin(HoldSampler
    PRODUCT_NAME "Hold Sampler"
    COMPANY_NAME "HoldSampler"              # Shown as the vendor in your DAW. Change before releasing.
    BUNDLE_ID "com.holdsampler.holdsampler" # Change before releasing, then never again.
    PLUGIN_MANUFACTURER_CODE Hsmp           # Same: DAWs use these two codes to find the plugin in saved projects.
    PLUGIN_CODE Hld1
    FORMATS AU VST3 Standalone
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    VST3_CATEGORIES Instrument Sampler
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Hold Sampler records your audio input when you hold an empty key."
    COPY_PLUGIN_AFTER_BUILD TRUE)           # Installs into ~/Library/Audio/Plug-Ins

# The same plugin, listed as an effect. REAPER always mixes a track's audio into the output of an instrument,
# so there the live input would be heard while recording.
juce_add_plugin(HoldSamplerFX
    PRODUCT_NAME "Hold Sampler FX"
    COMPANY_NAME "HoldSampler"
    BUNDLE_ID "com.holdsampler.holdsamplerfx"
    PLUGIN_MANUFACTURER_CODE Hsmp
    PLUGIN_CODE Hld2
    FORMATS AU VST3
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    VST3_CATEGORIES Fx Sampler
    AU_MAIN_TYPE kAudioUnitType_MusicEffect
    COPY_PLUGIN_AFTER_BUILD TRUE)

foreach(plugin HoldSampler HoldSamplerFX)
    target_sources(${plugin} PRIVATE
        Source/SamplerEngine.cpp
        Source/PluginProcessor.cpp
        Source/PluginEditor.cpp)

    target_compile_definitions(${plugin} PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0)

    target_link_libraries(${plugin}
        PRIVATE juce::juce_audio_utils
        PUBLIC  juce::juce_recommended_config_flags
                juce::juce_recommended_warning_flags)
endforeach()

# JUCE signs the plugins but leaves the standalone app only partly signed.
if(APPLE)
    add_custom_command(TARGET HoldSampler_Standalone POST_BUILD VERBATIM
        COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:HoldSampler_Standalone>")
endif()

# --- Engine tests: ctest --test-dir build --output-on-failure
enable_testing()
juce_add_console_app(EngineTests PRODUCT_NAME "EngineTests")
target_sources(EngineTests PRIVATE Tests/EngineTests.cpp Source/SamplerEngine.cpp)
target_compile_definitions(EngineTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(EngineTests
    PRIVATE juce::juce_audio_formats
    PUBLIC  juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
add_test(NAME EngineTests COMMAND EngineTests)

# --- Renders the interface to PNGs: cmake --build build --target Snapshot
juce_add_console_app(Snapshot PRODUCT_NAME "Snapshot")
target_sources(Snapshot PRIVATE Tests/Snapshot.cpp
    Source/SamplerEngine.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_compile_definitions(Snapshot PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1 JucePlugin_Name="Hold Sampler" JucePlugin_Build_Standalone=0)
target_link_libraries(Snapshot
    PRIVATE juce::juce_audio_utils
    PUBLIC  juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)
