# Hold Sampler

Hold an empty key to record the plugin's audio input into it. Let go, and that key plays the recording.
Right-click a key to clear it. Cmd+click and hold a key to hear a sine wave at its pitch. Recordings are saved inside your DAW project.

- **Computer keyboard:** the letters on the piano show which keys play it. Z and X change the octave. In a DAW, click
  the plugin first; if the DAW keeps the keys for itself, look for its setting to send keyboard input to plugins.
- **Round robin:** turn on Add takes, then hold a key to record another take on it (up to 8). With Add takes off,
  each press plays the next take. Right-click a key to remove a take.
- **One sample on all keys:** plays the selected key's recording across the keyboard, changing its speed to change the
  pitch. That key plays at the original speed, so record a C on a C key to stay in tune. Right-click another recorded
  key to use it instead.
- **Silence trimming:** each new recording has silence and background noise trimmed from both ends. Trim silence does
  the same for the take on show. Only the start and end flags move, so you can drag them back.
- **Gain:** the slider beside the waveform sets each take's level, and the waveform scales to match. Peaks over 0 dB are
  red. Double-click the slider to reset it.
- **Normalize:** sets the gain of every take on the selected key, or on all keys, so they sound equally loud with
  peaks no higher than -1 dB. It only measures the part between the start and end flags.
- **Trim and loop:** drag the white flags at the top of the waveform to set the start and end. Turn on Loop and drag
  the blue flags at the bottom to set the loop. Hold Shift for fine control. Every take has its own settings, and the
  recording itself is never cut.
- **Sample sets:** Save set and Load set keep every key's takes in one `.holdset` file. The knobs, One-shot
  and Monitor input aren't included. Loading a set replaces everything on
  the keys. Clear all and Clear key only empty the keys: they never touch saved set files.

![The Hold Sampler window](screenshots/gain.png)

## Build

Needs macOS with Apple's Command Line Tools (`xcode-select --install`), and CMake and Ninja (`brew install cmake ninja`).

    git clone --recursive https://github.com/maxgerlock/HoldSampler.git
    cd HoldSampler
    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build

This installs the AU and VST3 into `~/Library/Audio/Plug-Ins`. The standalone app is in
`build/HoldSampler_artefacts/Release/Standalone`.

    ctest --test-dir build --output-on-failure             # engine tests
    auval -v aumu Hld1 Hsmp                                # Apple's AU validation (instrument)
    auval -v aumf Hld2 Hsmp                                # the same for the effect
    build/Snapshot_artefacts/Release/Snapshot screenshots  # render the interface to PNGs

## Getting audio into it

The plugin needs both audio (to record) and MIDI or clicks on its piano (to play keys). It comes in two versions with
the same features, and they can open each other's sample sets:

- **Hold Sampler** is listed as an instrument.
- **Hold Sampler FX** is listed as an effect. Use this one in REAPER, which always mixes a track's audio into the
  output of an instrument, so you would hear the live input while recording.

- **Standalone:** choose your input under Options > Audio/MIDI Settings.
- **REAPER:** add Hold Sampler FX to a track, set the track's input to your mic, arm it and turn on monitoring. Play it
  with the mouse or computer keyboard. To use a MIDI keyboard as well, put that on a second track, armed and monitored,
  with a send to the first.
- **Logic:** choose the audio source from the Side Chain menu at the top right of the plugin window.

## Code

- `Source/SamplerEngine.*`: recording, playback and saving. No interface code; covered by `Tests/EngineTests.cpp`.
- `Source/PluginProcessor.*`: connects the engine to the DAW, and defines the parameters.
- `Source/PluginEditor.*`: the interface.

Limits (constants at the top of `SamplerEngine.h`): 30 s per recording, 4 keys recording at once, 32 voices.

## Before releasing

Change the company name, bundle ID and manufacturer code in `CMakeLists.txt`.

## Licence

Copyright (C) 2026 Max Gerlock

Hold Sampler is free software: you can redistribute it and/or modify it under the terms of the
[GNU Affero General Public License, version 3](LICENSE). It comes with no warranty.

It is built with [JUCE](https://juce.com), used here under the AGPLv3.
