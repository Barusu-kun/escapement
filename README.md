# Escapement

A live VST3 instrument host for the Yamaha P-143, playing through the piano's own speakers.

The escapement is the part of a piano's action that lets go of the hammer just before it reaches the string.

Windows only, tested on Windows 11. Made for the P-143 (USB 0499:1718); other pianos are only found if their name contains "Digital Piano", "P-145" or "Yamaha", and none of those has been tested.

## Download

A ready-made program is on the [Releases page](https://github.com/Barusu-kun/escapement/releases). Unzip it into a folder of its own and run `Escapement.exe`. It is not signed, so Windows may warn about an unknown publisher.

## What you need

- For low delay through the piano: Yamaha's Steinberg USB Driver.
- For sounds: [Surge XT](https://surge-synthesizer.github.io) (free) and/or Kontakt 8 Player with its libraries, as VST3. No sounds are included here; without an instrument there is only a test tone.

## Build

Needs Git, CMake 3.22 or newer, and the Visual Studio 2022 C++ Build Tools with a Windows 11 SDK. JUCE 9.0.7 is downloaded the first time, unless it is already in `external\JUCE`.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
.\build\SelfTest_artefacts\Release\SelfTest.exe
& '.\build\Escapement_artefacts\Release\Escapement.exe'
```

The self-test skips the instrument checks if Surge XT or Piano Uno is not installed.

## Keys

| Key | Action |
|---|---|
| 1 to 9 | Play a saved rig |
| S then 1 to 9 | Save the current sound to that rig |
| N | Name the current rig |
| M | Link the current rig to a voice on the piano: choosing that voice then calls the rig |
| W | Next view: Stage, Sounds, Touch, Settings |
| Space / Esc | Panic: release every note |
| I | Choose a sound: arrows play and change group, Enter returns to Stage |
| F | Search all sounds |
| L | Piano's own sound off/on (CC 122) |
| V | Velocity test: soft, medium, loud |
| C | Next velocity curve: Linear, Soft, Hard, Custom, My touch |
| Left / Right | Less / more contrast between soft and loud (Custom and My touch) |
| Up / Down | Volume |
| D | Dynamics report: measure how the current patch answers to touch (report only) |
| PgUp / PgDn | Volume trim for the current sound (S saves it with the rig) |
| Home / End | Less / more contrast for the current sound (S saves it with the rig) |
| T | Sound check: half a second of tone, no piano needed |
| P | Driver settings (the Yamaha driver's buffer size is set there) |
| O | Next audio output (automatic, then each device) |
| B | Buffer size 64 / 128 / 256, for outputs that allow it |
| R | Log a timing readout, then reset the counters |

Keys only work while the rig's own window is in front. An instrument's own window opens from Settings, Instruments.

Output order: Yamaha ASIO, piano over WASAPI Exclusive, Realtek Exclusive, other Exclusive devices, then shared mode with a warning.
If an Exclusive output delivers sound in bursts (some laptop sound chips do), the app moves that device to shared mode after about 3 seconds and says so. Pick it by hand with O to override.
The piano is always run at 44.1 kHz. Use ASIO for it: Exclusive mode below about 441 samples drops audio.

## Instruments and settings

New VST3 instruments are found at the next start, or with Settings, Instruments, Scan again. Other folders are added there too. Settings, Rigs removes a rig or brings back its previous version. Everything is stored in `%APPDATA%\Escapement`.
The sound that was playing when the program closed comes back at the next start.

Rigs are in `%APPDATA%\Escapement\rigs`: `rig-1.json` (name, instrument, trim, contrast, piano voice; edit it with the program closed) and `rig-1.state` (the plugin's own sound). Saving over a rig keeps the old one as `rig-1.previous.*`; to delete a rig, delete its files.
All rigs load at the start and stay in memory. Changes inside an instrument stay while the program runs, but only S writes them to the rig.

The look is in `%APPDATA%\Escapement\theme.json`: neutral greys and one accent colour (`#RRGGBB`, or `#AARRGGBB` with transparency), spacing, rounding, fonts and animation speed. Save the file and the open program changes at once. A bad value is named on the Stage view and the last good look stays; delete the file and restart to get the defaults back.

The log, with every MIDI message and the sound level it produced, is `logs\escapement.log` next to the program.

If the program is killed while the piano's own sound is off, turn the piano off and on to restore it.

## Code

- `src/AudioEngine.h`: audio callback, instrument, test tone, limiter
- `src/PluginHost.h`: VST3 scan, loading and window
- `src/Rigs.h`: rig files
- `src/PatchProfiler.h`: offline dynamics measurement
- `src/VelocityCurve.h`: curves and velocity test
- `src/AudioOutput.h`: device choice and reconnection
- `src/MidiRouter.h`: piano ports, panic, Local Control
- `src/PianoUsb.*`: finds the piano by USB ID
- `src/RigController.h`: everything the rig does, without a window
- `src/SoundLibrary.h`: every Surge and Kontakt sound file as one list
- `src/SoundHelper.cpp`: prepares a Kontakt sound once, in a hidden second copy of the program; results are in `%APPDATA%\Escapement\sounds` and can be deleted
- `src/ui/Theme.h`: look settings, theme file and font
- `src/ui/StageView.h`, `src/ui/SoundsView.h`, `src/ui/SoundView.h` (Touch), `src/ui/SettingsView.h`: the four views; `src/ui/Rows.h`: the settings rows they share
- `src/ui/MainView.h`: view switching, keys, frame timing
- `src/Main.cpp`: startup and window

## Licence

The code in this repository is under the [MIT licence](LICENSE). It uses parts with their own terms:

- [JUCE](https://github.com/juce-framework/JUCE) (downloaded, not included): AGPLv3 or a commercial JUCE licence. A built program contains JUCE, so sharing one means following the AGPLv3, including offering its source, or having a JUCE licence. JUCE bundles the ASIO SDK (GPLv3) and the VST3 SDK (MIT).
- Inter font: SIL Open Font License, in `assets/fonts/LICENSE-Inter.txt`.

VST and ASIO are trademarks of Steinberg Media Technologies GmbH. Yamaha, Kontakt and Surge XT belong to their owners; this project is not connected to them.
