# Origen · LV2 for S2400

Lo-fi sample rate reduction with a fractional clock and interpolation at each capture point, plus saturation, modulation and chorus.

[Panel and listening guide](docs/Origen.md) · [R1 measurements](docs/Origen-resultados.txt)

## Build and install

On ARM64 Linux, install GNU Make, GCC, G++, pkg-config and the LV2 development headers. Run the following command from a clean checkout.

```sh
make -j1 all
```

The `.lv2` folders are in the project root. Copy each complete plugin folder to the card’s plugin directory, including the `.so` library, `manifest.ttl` and the other `.ttl` file. Move previous versions outside the scan path to avoid duplicate URIs. Rescan the plugins and start at low volume.

## Verification

The R1 ARM64 builds were tested under QEMU at 44.1 and 48 kHz. See the listening guides for settings and measurements. The panel, sound and CPU load still need checking on a physical S2400.

[Previous README](https://github.com/TTplugs/Origen/blob/a71d8f2e25efbde2ac1380a846750981cec63e81/README.md)
