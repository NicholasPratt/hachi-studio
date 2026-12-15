# Ultramaster KR-106 DSP (vendored)

The DSP headers of Ultramaster KR-106, a Juno-6/60/106 emulation, copied from
https://github.com/kayrockscreenprinting/ultramaster_kr106 at commit
bc15caee5843ab238a25d0969e68d57db2b1615f (7 May 2026).

Licence: GNU GPL v3 (see LICENSE); authors in AUTHORS. Hachi Studio uses the voice engine
(KR106_DSP.h) for its Juno-style synth and the BBD chorus (KR106Chorus.h) for the Juno modes
of its Chorus effect.

## Changes in Hachi Studio

- `KR106_DSP.h` / `KR106Voice.h`: voices that have finished their note and whose VCA has
  closed are paused instead of processed (`Voice::IsSilent`). Upstream runs every voice's full
  DCO, VCF and VCA chain at 4x all the time, about half a CPU core per synth even in silence.
- Hachi Studio sets 2× oversampling before preparing the voices and mix bus, for both live
  playback and export. The original 4× setting used substantially more CPU. High resonance
  and bright patches can sound slightly different. At 1× the filter attenuates resonance
  near Nyquist, so Hachi keeps the decimator and the 2× resonance curve.
- `KR106VCF_OPTIMIZED.h` combines saturation and its derivative into a single Newton quotient
  and caches resonance-dependent terms independently of cutoff for 2× and 4× processing.
- `KR106Voice.h` computes static pitch and keyboard tracking terms once per render span.
  Glide updates keyboard tracking per sample. `KR106_DSP.h` skips clearing and copying
  output channels that the decimator and chorus overwrite.
- Mono uses six voices with square-root level compensation. Poly I and Poly II retain the
  full voice pool. The silent output stage sleeps after one second below −140 dB when
  the noise sources are disabled. The LFO and voice drift continue to advance.
- `KR106VoiceBatch.h` processes four independent 2× wavetable filters at once using
  128-bit vectors on SSE2 and ARM64 with Clang or GCC. Other configurations and
  leftover voices use the scalar filter. The filter state travels with the voice
  when the group changes. Scratch space holds at most 32 frames per voice.
- `KR106OscillatorsWT.h` caches octave selection at fixed pitch and uses linear interpolation
  for upper tables, retaining cubic interpolation in the bass. Instances share prepared
  tables at a common sample rate. Construction reuses a sine period for all harmonics.
