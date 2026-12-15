#pragma once

#include "KR106Voice.h"

// Four independent 2x filters in parallel. Only the recursive filter needs
// batching: oscillators, envelopes, glide and firmware timing stay per voice.
// GCC and Clang lower the 128-bit arithmetic to SSE2 or ARM64 NEON.
#if (defined(__clang__) || defined(__GNUC__)) && (defined(__SSE2__) || defined(__aarch64__))
#define HACHI_KR106_BATCH 1
#if defined(__SSE2__)
#include <xmmintrin.h>
#else
#include <arm_neon.h>
#endif

namespace kr106
{
struct VoiceBatch
{
  using F = float __attribute__((vector_size(16)));
  using U = uint32_t __attribute__((vector_size(16)));
  static constexpr int frames = 32;

  static F absolute(F a) { return a < 0.f ? -a : a; }
  static F root(F a)
  {
   #if defined(__SSE2__)
    return _mm_sqrt_ps(a);
   #else
    return vsqrtq_f32(a);
   #endif
  }

  // Same saturation and Newton step as VCF::NLStage, with the flat
  // saturation endpoints selected independently for each lane.
  static F stage(F& state, F input, F g, F g1)
  {
    F y = state + g1 * (input - state);
    F diff = input - y;
    F x = diff * VCF::kOTAScaleBase;
    F x2 = x * x;
    F d = 27.f + 9.f * x2;
    F d2 = d * d;
    F f = (y - state) * d2 - g * diff * (27.f + x2) * d;
    F df = d2 + g * 27.f * (27.f - 3.f * x2);
    F limit = g * (1.f / VCF::kOTAScaleBase);
    y = absolute(x) <= 3.f ? y - f / df : state + (x < 0.f ? -limit : limit);
    state = 2.f * y - state;
    return y;
  }

  template <typename T>
  static void render(Voice<T>** v, T** mods, int modCount, float* mix, int count)
  {
    F s[4] {}, dc {}, k {}, scale {}, invScale {};
    U seed {};
    const float dcG = v[0]->mPostVcfDcG;
    for (int j = 0; j < 4; ++j)
    {
      for (int i = 0; i < 4; ++i) s[i][j] = v[j]->mVCF.mS[i];
      dc[j] = v[j]->mPostVcfDcS;
      seed[j] = v[j]->mVCF.mNoiseSeed;
    }

    FilterInput input[4][frames];
    for (int start = 0; start < count; start += frames)
    {
      const int n = std::min(frames, count - start);
      for (int j = 0; j < 4; ++j)
      {
        v[j]->ProcessSamplesAccumulating(mods, mix, modCount, start, n, input[j]);
        const auto& c = v[j]->mVCF.mC;
        k[j] = c.k;
        scale[j] = c.kFbScale;
        invScale[j] = c.invKFbScale;
      }

      for (int i = 0; i < n; ++i)
      {
        F a {}, b {}, gain {}, g1 {}, invDen {}, env {};
        for (int j = 0; j < 4; ++j)
        {
          const auto& p = input[j][i];
          a[j] = p.a; b[j] = p.b; gain[j] = p.gain;
          g1[j] = p.g1; invDen[j] = p.invDen; env[j] = p.env;
        }
        F energy = absolute(s[0]) + absolute(s[1]) + absolute(s[2]) + absolute(s[3]);
        energy = env > energy ? env : energy;
        F noise = 0.005f / (1.f + energy * 1000.f);
        F g2 = g1 * g1, g3 = g2 * g1;
        for (int sub = 0; sub < 2; ++sub)
        {
          seed = seed * 196314165u + 907633515u;
          F white = __builtin_convertvector(seed >> 9, F) * 0x1p-22f - 1.f;
          F x = (sub ? b : a) + white * noise;
          s[0] += 1.e-20f;
          F feedback = (1.f - g1) * (s[0] * g3 + s[1] * g2 + s[2] * g1 + s[3]);
          F z = (x * VCF::kInputRatio - feedback) * scale;
          z = z > 3.f ? 3.f : z;
          z = z < -3.f ? -3.f : z;
          F ota = z * (27.f + z*z) / (27.f + 9.f * (z*z)) * invScale;
          F y = (x * VCF::kDirectGain + k * ota) * invDen;
          F df = 1.f / root(1.f + 0.6f * s[3] * s[3]);
          F pole = g1 / (df < 0.65f ? 0.65f : df);
          pole = pole > 0.98f ? 0.98f : pole;
          F g = pole / (1.f - pole);
          for (auto& state : s) y = stage(state, y, g, pole);
          y *= 8.59f;
          F delta = (y - dc) * dcG / (1.f + dcG);
          F low = dc + delta;
          dc = low + delta;
          F out = (y - low) * gain;
          auto& dest = mix[2 * (start + i) + sub];
          for (int j = 0; j < 4; ++j) dest += out[j];
        }
      }
    }
    for (int j = 0; j < 4; ++j)
    {
      for (int i = 0; i < 4; ++i) v[j]->mVCF.mS[i] = s[i][j];
      v[j]->mPostVcfDcS = dc[j];
      v[j]->mVCF.mNoiseSeed = seed[j];
    }
  }
};
}
#endif
