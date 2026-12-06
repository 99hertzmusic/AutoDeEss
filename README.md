# AutoDeEss

A de-esser that finds the esses by itself: it works out where they are and how loud is too loud. It's gentle by default. Audio effect: VST3 and AU (`aufx ADes Hz99`) on macOS, VST3 on Windows. Built with [JUCE](https://juce.com) 8.

How it works (`Source/DeEssEngine.h`):

- **Detector.** It compares the air above the ess band with the voice's body (300 Hz-3 kHz), in dB, so the take's loudness doesn't matter. AUTO tracks where that ratio usually sits (median and 90th percentile while the voice plays) and sets the threshold 80 % of the way up. AMOUNT moves the threshold, the slope and the most it will take off (5.5 dB at the default, up to 12 dB).
- **Finding the band.** A bank of 8 bands compares what it hears during the brightest moments with what it hears all the time. The band that rises most during esses wins, and the working band glides there (at most an octave a second).
- **Audio.** A 5 ms lookahead, then a dynamic bell at the band (Q 0.9), the same gain on both channels. With WIDE, the whole top dips instead. With no reduction it's a wire.
- **HEAR ESSES** plays exactly what is taken out. **ORIGINAL** plays the input with the same delay.

Free vs upgrade lives in `Source/Features.h` (`ade::gate`). Free: AMOUNT, AUTO, HEAR ESSES, ORIGINAL. Upgrade: setting the band yourself, and WIDE. The licence product id is `autodeess` (not on the server allowlist yet).

Copyright (c) 2026 99 Hertz Limited

## Licence

AutoDeEss is free software: you can redistribute it and/or modify it under the terms of the GNU Affero General Public License version 3 (AGPLv3). See [LICENSE](LICENSE).

Third-party parts:

- **JUCE** 8, used under its AGPLv3 open-source licence. Not included in this repo.
- **TweetNaCl** (`Source/Licence/tweetnacl.c`, `tweetnacl.h`), public domain.
- **Barlow Condensed** and **Share Tech Mono** fonts (`Resources/Fonts/`), SIL Open Font License 1.1.

## Building

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target AutoDeEss_VST3 AutoDeEss_AU -j2
```

Tests: configure with `-DAUTODEESS_BUILD_TEST=ON`, then run `AUTODEESS_SOURCES=<folder of vocal WAVs> AutoDeEssTest <outdir> [ess,trans,state,gate,alloc,editor,ui]`. Everything runs by default; UI snapshots go to `<outdir>`.
Render one file: `AutoDeEssTest render <in.wav> <out.wav> <amount %> [wide 0/1]`.
Benchmark against FabFilter Pro-DS and RX 11 De-ess: `scripts/bench/bench_deess.py <vocals> <out> <AutoDeEssTest>` (pedalboard).
