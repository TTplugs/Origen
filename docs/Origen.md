# Origen · R1 for S2400

Sample rate reduction uses a fractional clock and interpolates the signal at each capture point.

[Build and installation](../README.md) · [Measurements R1](Origen-resultados.txt)

## Listening test

1. Switch off SatOn, MovOn and ChoOn. Set Noise to zero. Try Rate at 44100, 32000 and 12000 Hz on a snare with cymbals or a sibilant vocal. Rate sets the internal capture frequency. Output remains at the card’s sample rate.
2. At 12000 Hz, compare FMode settings PRE (0), POST (1) and BOTH (2). PRE filters before capture. POST lets highs through and filters after the hold stage, making aliasing more audible. BOTH runs both filters.
3. Sweep Rate around 32000. Listen for a smooth change. Very low rates retain the digital hold effect. The 64-tap filter has a finite transition band and leaves some images.
4. Return to 44100 and enable ChoOn. Try ChoAmt at 0.5 and 1 on a sustained note. Compare ChoMod Slow (0) and Fast (1) in stereo and mono. Toggle ChoOn to hear the transition.

## Panel

| Page | A | B | C | D |
|---|---|---|---|---|
| 1 | Rate | FMode | SatOn | SatAmt |
| 2 | SatMod | Tape | TapeOn | Noise |
| 3 | NPos | MovOn | MovAmt | MovMod |
| 4 | ChoOn | ChoAmt | ChoMod | — |

## Design and verification

The 15 controls, indices and TTL files are unchanged. A fractional clock interpolates each capture and holds it until the next sample. Both filters share coefficients with independent histories. The plugin prepares 257 Kaiser responses at instantiation and interpolates between them as Rate changes. The chorus keeps its clock and buffers running when disabled. Delay now centres on 8 ms with 5 and 7 ms excursions and smoothed transitions.

Two ARM64 builds were identical. In QEMU at 48 kHz with PRE and pseudorandom input, sample changes over one settled second matched 44, 12000, 31999, 32000, 32001 and 44100 Hz. Checks included switching from 44100 to 12000 and running at 44100 with a 44.1 kHz host. The full sweep produced finite audio. In-place processing matched separate buffers at 48 kHz.

For a 9 kHz sine at amplitude 0.1 with Rate at 12 kHz, the 3 kHz alias measured −114.33 dBFS in PRE, −26.88 in POST and −120.35 in BOTH. This measures only that component.

Two instrumented Fast variants at maximum mix used four tones and 20 ms windows. Worst mono power loss relative to mean stereo power at 48 kHz was 3.34 dB in quadrature and 4.36 dB with opposite modulation. At 44.1 kHz the figures were 3.36 and 4.37 dB. Quadrature gave the better worst case. Neither variant hit the read limits. Maximum left delay change was 0.03623 samples per sample. Checks covered allocation failure, cleanup and retry.

The [measurement log](Origen-resultados.txt) includes plugin measurements and separate instrumented checks. Sound, panel layout and CPU use still need checking on the S2400. The chorus has yet to be calibrated against a physical Juno.

Base revision [TTplugs/Origen](https://github.com/TTplugs/Origen/tree/a71d8f2e25efbde2ac1380a846750981cec63e81).
