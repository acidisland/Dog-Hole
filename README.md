# Dog Hole

A pitched dog-sample instrument for Akai MPC standalone hardware, by Acid-Island.

Pick a breed and a dog sound, then play it across the keyboard like any other instrument: barks, howls, yips and growls become melodies, basslines and chords. Each sound plays at its natural pitch around C4 (MPC note names). A talking dog on the screen opens its mouth as it sings.

![Dog Hole on the MPC screen](docs/screenshot.png)

## What's in it

- **14 breeds:** Husky, Beagle, Hound, Malamute, Shepherd, Malinois, Collie, Chihuahua, Pomeranian, Terrier, Bulldog, Puppy, Kangal and Mutt.
- **10 dog sounds:** Howl, Bay, Whine, Bark, Woof, Yip, Growl, Snort, Pant and Squeal. Each breed offers only the sounds it really has: 34 recordings in all, one per breed and sound.
- **32 presets,** themed by breed, sound and size.

## Controls

The screen has three columns. Each one is also a column of Q-Links.

- **The Dog:** Breed, Voice (the dog sound), Size (Toy to Kaiju: a body EQ that makes the dog smaller or bigger), Volume.
- **Fetch:** Play Mode (One-Shot, Loop or Ping-Pong), Loop Start, Loop End.
- **Walkies:** Attack, Decay, Sustain, Release.
- **Pet for preset:** tap the preset name at the top to pick one of the 32 presets (also on Q-Link 16).

Tap Breed or Voice to open a list. Loops always sustain, whatever the Loop Start and Loop End settings.

## Requirements

- MPC OS 3.10.1 or later on a standalone MPC.
- On the MPC: Preferences > Enhancements (Beta) > Enable Enhancements and External Plugin Support.
- Dog Hole is an instrument, so it does not run on the MPC Sample.

## Install

Download the zip from the latest release and follow `INSTALL.txt` inside it: copy the `Acid-Island - VST - Dog Hole` folder into the `VST2 Plugins` folder on one of your MPC's drives, restart the MPC, and find Dog Hole under External Plugins.

## Build from source

Dog Hole is built with the official [MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) (version 1.2).

1. Copy this repository into the SDK's `plugins/` folder as `plugins/Dog Hole`.
2. From the SDK folder:

```
python3 tools/build.py "plugins/Dog Hole"
python3 tools/package.py "plugins/Dog Hole"
```

## Project layout

- `plugin.json`: manifest (name, manufacturer, uid `AHwr`, version).
- `src/DogHole.cpp`: the plugin (parameters, sample playback, looping, envelope, presets).
- `params.lock`: the permanent parameter order. Never reorder; only append.
- `ui.json`: which parameters appear on the MPC screen and Q-Links.
- `skins/`: the touchscreen skin (TUI.json and images).
- `Content/`: the dog recordings (`Samples/`), `dogs.txt` (which recording each breed and sound uses, and its root note) and `CREDITS.txt`.

## License and credits

- **Code:** MIT License (see `LICENSE`). Built on the MPC Plugin SDK by inMusic Brands, Inc. (MIT).
- **Dog recordings:** all CC0 (public domain) from [Freesound](https://freesound.org). Thank you to every recordist; the full list, with links, is in `Content/CREDITS.txt`.
- **Dog photos** on the polaroid come from [Pexels](https://www.pexels.com) under the Pexels License, cropped and edited.
- **Lettering:** the graffiti titles are drawn in the Permanent Marker font by Font Diner (Apache License 2.0). On-screen text uses the MPC's Titillium Web and Roboto fonts.

"MPC" and "Akai Professional" are trademarks of inMusic Brands, Inc. Dog Hole is an independent project and is not made or endorsed by inMusic.
