> **WIP:** Origen is a S2400-focused LV2 lofi effect prototype updated from the new `cymatics_origin_dsp.md` specification.

# Origen for S2400

This implementation follows the new DSP document architecture:

1. Optional `Noise` injection (`PRE` or `POST`)
2. Resampler with `filter_mode` (`PRE`, `POST`, `BOTH`)
3. Tape saturation stage with enable/mode/tape-type controls
4. Movement stage with `RANDOM` / `WOW_FLUTTER`
5. Juno-style chorus with `SLOW` / `FAST`

## Scope

- LV2 effect plugin (`lv2:FilterPlugin`)
- Stereo audio input + stereo audio output
- No GUI
- ARM64-first target
- 15 control ports (`index 4..18`)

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
- `4` `resample_freq`
- `5` `filter_mode` (`PRE`, `POST`, `BOTH`)
- `6` `sat_enabled`
- `7` `sat_amount`
- `8` `sat_mode` (`TUBE`, `DRIVE`)
- `9` `tape_type`
- `10` `tape_enabled`
- `11` `noise_level`
- `12` `noise_position` (`PRE`, `POST`)
- `13` `mov_enabled`
- `14` `mov_amount`
- `15` `mov_mode` (`RANDOM`, `WOW_FLUTTER`)
- `16` `chorus_enabled`
- `17` `chorus_amount`
- `18` `chorus_mode` (`SLOW`, `FAST`)

## Notes

- Movement and chorus buffers keep running internally even when toggled off to reduce click/pop when re-enabled.
- `filter_mode` controls activation of pre/downsample anti-alias filtering and/or post/upsample reconstruction filtering.
- Saturation section supports type presets through `tape_type` and can be globally bypassed with `sat_enabled`.
