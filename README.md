# intelhd.audio

AHI playback driver for Intel PCI High Definition Audio controllers on AmigaOS
3.x. Analog speaker and headphone paths are discovered from the codec topology.
Headphone jack detection switches between headphones and internal speakers.

Speaker playback is verified on Intel `8086:9d71`; physical headphone hot-plug
validation is pending. PCI resources, DMA and interrupts use `pcie.library`.

Install `intelhd.audio` in `DEVS:AHI/` and `INTELHD` in `DEVS:AudioModes/`.
The current stereo mode uses an experimental AHI ID and 48 kHz, 16-bit PCM.

## Building

Use the m68k-amigaos cross-toolchain with the AmigaOS and AHI SDKs.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    -DM68K_CPU=custom -DM68K_FPU=custom -DM68K_CRT=custom
cmake --build build --parallel
cmake --install build --prefix install
```

## License

MPL-2.0. The AHI frontend and controller transport are derived from
[AmigaPorts/hdaudio.audio](https://github.com/AmigaPorts/hdaudio.audio).
Codec programming follows the Intel High Definition Audio specification.
