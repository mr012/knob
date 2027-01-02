# Knob

A tiny Windows 10/11 tray app for sound and screens: one ~700 KB exe, no installer, no background services. It only uses parts that ship with Windows.

## What it does

**Sound**
- Volume and mute for every output and input device
- Click a speaker to switch to it; in Settings › Sound, drag lines to play on several speakers at once
- A connected Bluetooth speaker or earbuds has a Disconnect button on hover, to hand them back to your phone; its row stays, faded, with Connect to take them back
- Nothing and CMF earbuds: a button on their row opens a window beside the panel with what the phone app sets, in a few sections of which one is open: battery of each bud and the case, noise control, presets and a custom one, Ultra Bass, spatial audio, low lag, in-ear detection, two devices at once, LDAC, touch controls and the smart dial, find my earbuds and the ear tip test (built for the CMF Buds Pro 2; others show what they answer). You can add your own picture of them. Knob talks to them only while they're connected
- realme speakers (Brick, Cobble, Pocket): the same button for the audio mode, low lag and battery, if the speaker answers
- Battery of other connected Bluetooth devices (mouse, keyboard, controller, phone) at the end of the Sound tab, with the same 20% and 10% warning cards
- Auto sync lines speakers up with your microphone; each delay can also be typed in
- Pick the microphone; mute every microphone with one button
- Scroll over the tray icon to change the volume (2% a notch), middle-click it to mute

**Apps**
- Master volume (moves all selected outputs together)
- Per-app volume and mute, with a live "playing" indicator
- Send an app to its own speaker (click its icon); on Windows 11 an app can play on several speakers

**Display**
- Brightness and contrast for external monitors (DDC/CI), brightness for the laptop panel
- Orientation, refresh rate and input for each display, plus an "identify displays" button
- Extend or duplicate a screen (with a 15-second "keep these settings?" safety), HDR on/off for screens that support it
- Night light per screen (warm tint, optional evening schedule) and "Dim further" below the monitor's 0%
- Named profiles (for example Day / Night) and automatic restore when a monitor reconnects
- Turn off displays right away or on a timer, with an optional dim clock on the black screen and an option to power monitors fully off (DDC/CI)
- Party screen: a screen of soft light that moves with the music, in the cover's colours (four looks)
- Arrangement at real size: drag your screens where they are on your desk so the mouse crosses where the edges really meet
- Lower refresh rate on battery for the laptop screen

**Flyouts** (media, Up next and toggles are off until you switch them on in Settings › Flyouts; the speaker and battery cards are always on)
- Media: what's playing, its player, play controls, shuffle / repeat and a draggable progress bar, with cover glows; six layouts (Standard, Big cover, Island, Vinyl, Poster, Slim)
- Up next when a song starts on its own
- Toggles: Caps, Num, Scroll, Insert and Mic going on or off (Mic also when another app or a headset button mutes it); pick which ones in Settings
- Speaker card: when the speaker changes without the panel (Next speaker / Switch to shortcuts, headphones in or out), a small card shows which one plays now, with its battery if it's Bluetooth
- Low battery: a card when Bluetooth earbuds or a speaker drop to 20%, and another at 10% (again once it's back above 30% or reconnects); checked every few minutes, only while one is connected
- Never take focus, stay hidden while something runs full screen; position, screen, timings in ms

**Also**
- Solid or Glass style, Windows accent or one of six accent colors
- Shortcuts from a short list: open on Sound / Apps / Display, volume, mute, brightness, next speaker and more
- Keep awake, start with Windows
- Updates itself from this repo's releases

## Privacy

Knob's only network use is checking GitHub for updates. Nothing about what you play, your screens or your speakers ever leaves your PC, and nothing about what you play is saved. Covers come only from the player itself.

## Install

Download `Knob.exe` from the [latest release](../../releases/latest) and run it. It installs itself to `%LOCALAPPDATA%\Knob` and runs from the tray. Running a newer `Knob.exe` later replaces the installed one.

Settings live in `%APPDATA%\Knob\settings.ini`.

> Knob is not code-signed yet, so Windows SmartScreen may warn ("More info → Run anyway"), and Smart App Control blocks it.

## Build

Cross-compiles from Linux with MinGW-w64:

```sh
sudo apt install g++-mingw-w64-x86-64
./build.sh       # Knob.exe — the official build, the one that goes in dist/
./build.sh dev   # Knob-dev.exe — for development only: adds a hidden --demo mode
```

`Knob-dev.exe --demo` fills Knob with the design's sample speakers, apps and screens, for comparing
the app with the design. It is never shipped: the official build leaves it out entirely.

## Updating

Knob checks `dist/version.txt` on the `main` branch every 6 hours (and when you click **Check now**).
If that version is newer than the running one, the footer shows a red **Update to vX** pill;
clicking it downloads `dist/Knob.exe` and replaces the installed copy.

To ship an update: bump `APP_VERSION` / `APP_VERNUM` in `knob.cpp` and the versions in `app.rc` and `app.manifest`,
build, copy `Knob.exe` to `dist/`, write the new version to `dist/version.txt`, and push to `main`.
