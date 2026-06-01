> **WIP:** Origen is an early S2400-focused LV2 vintage/lofi effect prototype inspired by the provided Cymatics Origin DSP document.

# Origen for S2400

Origen is a stereo LV2 effect that follows the documented signal chain:

1. Noise injection (pink-ish) before resampling
2. Resampler with anti-alias/reconstruction filtering
3. Tape saturation after resample
4. Movement (wow/flutter + random blend) via variable delay
5. Juno-style chorus stage

## Scope

- LV2 effect plugin (`lv2:FilterPlugin`)
- Stereo audio input + stereo audio output
- No GUI
- ARM64-first target
- 5 controls (`index 4..8`)

## Build on Ubuntu ARM64

```bash
cd /Origen
make clean
make
make check
```

## Bundle

```text
Origen.lv2
```

## Expected checks

```bash
file Origen.lv2/Origen.so
readelf -d Origen.lv2/Origen.so | grep NEEDED
strings -a Origen.lv2/Origen.so | grep -E 'GLIBC_|GLIBCXX_|GCC_' | sort -V | uniq
nm -D Origen.lv2/Origen.so | grep lv2_descriptor
```

## Copy to Plugin Folder

```bash
ssh root@[IP] 'rm -rf "/mnt/user/Musica/Desarrollo LV2/Origen.lv2"'
scp -r Origen.lv2 root@[IP]:'/mnt/user/Musica/Desarrollo LV2/'
```

## Port Order

- `0` `in_l`
- `1` `in_r`
- `2` `out_l`
- `3` `out_r`
- `4` `resample_freq` (200..22050 Hz)
- `5` `tape_saturation` (0..1)
- `6` `noise` (0..1)
- `7` `movement` (0..1)
- `8` `chorus` (0..1)

## Notes on Control Behavior

- `resample_freq`: sets target anti-alias/reconstruction cutoff and decimation factor.
- `tape_saturation`: asymmetric soft saturation with simple magnetic-memory behavior.
- `noise`: pink noise with slow amplitude drift.
- `movement`: blends fixed wow/flutter and random wobble at higher settings.
- `chorus`: single-knob Juno-like slow/fast behavior with quadrature modulation.
