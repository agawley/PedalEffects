# PedalEffects

A true stereo plate reverb for the [Hothouse DIY DSP Platform](https://github.com/clevelandmusicco/HothouseExamples), built on the Dattorro/Griesinger topology from [Mutable Instruments Clouds](https://github.com/pichenettes/eurorack).

## Controls

| Knob   | Parameter   | Range     | Description                                              |
|--------|-------------|-----------|----------------------------------------------------------|
| KNOB 1 | Time        | 0.0 - 1.0 | Reverb decay time                                        |
| KNOB 2 | Damping     | 0.0 - 1.0 | Low-pass filter in the feedback loop (higher = brighter) |
| KNOB 3 | Diffusion   | 0.0 - 0.95| Smearing of transients (higher = smoother, denser wash)  |
| KNOB 4 | Amount      | 0.0 - 1.0 | Wet/dry mix                                              |
| KNOB 5 | Input Gain  | 0.0 - 0.5 | Signal level into the reverb                             |

| Switch       | Function |
|--------------|----------|
| FOOTSWITCH 2 | Bypass toggle |
| LED 2        | Bypass indicator (on = effect active) |

## Bypass Tail

When bypass is engaged, the reverb tail rings out naturally rather than cutting off abruptly. New input stops feeding the reverb, but the existing tail is mixed with the dry signal until it decays to silence.

## Architecture

Two independent reverb instances process the left and right channels separately, providing true stereo operation. Each instance uses a 16KB delay buffer (32KB total).

## Building

Requires the [Daisy toolchain](https://github.com/electro-smith/DaisyWiki/wiki/1.-Setting-Up-Your-Development-Environment).

```
make
make program-dfu
```

## License

MIT License. See [LICENSE](LICENSE) for details.
