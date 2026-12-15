# CloudSeedCore (vendored)

The reverb engine of Cloud Seed by Ghost Note Audio, copied from
https://github.com/GhostNoteAudio/CloudSeedCore at commit
deb21ded9eb7dad9b3ff94ce1ba96a963716594e (22 Sep 2024).

Licence: MIT (see LICENSE). Hachi Studio's Reverb effect builds on it, adding its own shimmer
(a pitch-shifted feedback loop). CloudSeed.h and CloudSeed.cpp are Hachi Studio's: they supply the
build settings the original sets on the compiler's command line.

## Changes in Hachi Studio

- `DSP/MultitapDelay.h`: each tap's delay and gain are worked out once per block instead of for
  every tap of every sample (an `expf` each), which made the early reflections cost up to
  about a quarter of a CPU core with many taps. The sound is the same.
- `DSP/ModulatedDelay.h` and `DSP/ModulatedAllpass.h` allocate their rings when prepared
  for a sample rate. The two seconds of line delay and 125 ms per diffuser stage include
  space for modulation. Each ring has two extra samples for interpolation. Parameter
  changes during playback never resize these rings.
- `DSP/DelayLine.h` transfers the feedback FIFO in up to two contiguous spans.
  `DSP/AllpassDiffuser.h` and `DSP/ReverbChannel.h` reuse existing scratch buffers.
