/*
 * Copyright (C) 2010 mbelib Author
 * GPG Key ID: 0xEA5EFE2C (9E7A 5527 9CDC EBF7 BF1B  D772 4F98 E863 EA5E FE2C)
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND ISC DISCLAIMS ALL WARRANTIES WITH
 * REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
 * AND FITNESS.  IN NO EVENT SHALL ISC BE LIABLE FOR ANY SPECIAL, DIRECT,
 * INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
 * LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
 * OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
 * PERFORMANCE OF THIS SOFTWARE.
 */

#include <stdlib.h>
#include <stdio.h>
#include <math.h>

#include "mbelib.h"
#include "mbelib_const.h"

#include <stdint.h>

/* CARDPUTER_FAST_SYNTH_PATCH_BEGIN
 *
 * Every cosine in the synthesizer has the form cos(a * n + b) over the
 * 160 sample frame. Instead of evaluating it per sample, keep the phase in
 * an unsigned 32 bit accumulator (one turn = 2^32, wraps for free) and read
 * a 1024 entry table with linear interpolation. Per sample this is one
 * integer add and a table lookup, with no floorf, divisions or libm calls,
 * and it is more accurate than the float argument a * n it replaces.
 */
#define MBE_COS_BITS 10
#define MBE_COS_SIZE (1 << MBE_COS_BITS)
#define MBE_COS_FRAC_BITS (32 - MBE_COS_BITS)

static float mbe_cos_table[MBE_COS_SIZE + 1];
static int mbe_cos_ready = 0;

static void mbe_cos_init(void)
{
  if (mbe_cos_ready) return;
  for (int i = 0; i <= MBE_COS_SIZE; ++i)
    mbe_cos_table[i] = cosf ((float) i * (2.0f * (float) M_PI) / (float) MBE_COS_SIZE);
  mbe_cos_ready = 1;
}

/* Radians to a 32 bit phase (turn fraction). */
static inline uint32_t mbe_phase_q32 (float rad)
{
  float t = rad * (float) (1.0 / (2.0 * M_PI));
  t -= floorf (t);
  float s = t * 4294967296.0f;
  if (s >= 4294967040.0f) return 0;   /* rounds up to a full turn */
  return (uint32_t) s;
}

static inline float mbe_cos_q32 (uint32_t ph)
{
  const uint32_t idx = ph >> MBE_COS_FRAC_BITS;
  const float frac = (float) (ph & ((1u << MBE_COS_FRAC_BITS) - 1u))
                   * (1.0f / (float) (1u << MBE_COS_FRAC_BITS));
  const float a = mbe_cos_table[idx];
  return a + (mbe_cos_table[idx + 1] - a) * frac;
}

/* xorshift32 noise source, much cheaper than libc rand(). */
static uint32_t mbe_rng_state = 0x2545F491u;

static float
mbe_rand()
{
#if defined(MBE_TEST_CONST_RAND)
  return 0.5f;   /* host equivalence tests only */
#elif defined(MBE_TEST_LIBC_RAND)
  return ((float) rand () / (float) RAND_MAX);
#else
  uint32_t x = mbe_rng_state;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  mbe_rng_state = x;
  return (float) (x >> 8) * (1.0f / 16777215.0f);   /* [0, 1] */
#endif
}
/* CARDPUTER_FAST_SYNTH_PATCH_END */

static float
mbe_rand_phase()
{
  return mbe_rand() * (((float)M_PI) * 2.0F) - ((float)M_PI);
}

void
mbe_printVersion (char *str)
{
  sprintf (str, "%s", MBELIB_VERSION);
}

void
mbe_moveMbeParms (mbe_parms * cur_mp, mbe_parms * prev_mp)
{
  int l;
  prev_mp->w0 = cur_mp->w0;
  prev_mp->L = cur_mp->L;
  prev_mp->K = cur_mp->K;
  prev_mp->Ml[0] = (float) 0;
  prev_mp->gamma = cur_mp->gamma;
  prev_mp->repeat = cur_mp->repeat;
  for (l = 0; l <= 56; l++)
    {
      prev_mp->Ml[l] = cur_mp->Ml[l];
      prev_mp->Vl[l] = cur_mp->Vl[l];
      prev_mp->log2Ml[l] = cur_mp->log2Ml[l];
      prev_mp->PHIl[l] = cur_mp->PHIl[l];
      prev_mp->PSIl[l] = cur_mp->PSIl[l];
    }
}

void
mbe_useLastMbeParms (mbe_parms * cur_mp, mbe_parms * prev_mp)
{
  int l;
  cur_mp->w0 = prev_mp->w0;
  cur_mp->L = prev_mp->L;
  cur_mp->K = prev_mp->K;
  cur_mp->Ml[0] = (float) 0;
  cur_mp->gamma = prev_mp->gamma;
  cur_mp->repeat = prev_mp->repeat;
  for (l = 0; l <= 56; l++)
    {
      cur_mp->Ml[l] = prev_mp->Ml[l];
      cur_mp->Vl[l] = prev_mp->Vl[l];
      cur_mp->log2Ml[l] = prev_mp->log2Ml[l];
      cur_mp->PHIl[l] = prev_mp->PHIl[l];
      cur_mp->PSIl[l] = prev_mp->PSIl[l];
    }
}

void
mbe_initMbeParms (mbe_parms * cur_mp, mbe_parms * prev_mp, mbe_parms * prev_mp_enhanced)
{
  int l;
  prev_mp->w0 = 0.09378;
  prev_mp->L = 30;
  prev_mp->K = 10;
  prev_mp->gamma = (float) 0;
  for (l = 0; l <= 56; l++)
    {
      prev_mp->Ml[l] = (float) 0;
      prev_mp->Vl[l] = 0;
      prev_mp->log2Ml[l] = (float) 0;
      prev_mp->PHIl[l] = (float) 0;
      prev_mp->PSIl[l] = (M_PI / (float) 2);
    }
  prev_mp->repeat = 0;
  mbe_moveMbeParms (prev_mp, cur_mp);
  mbe_moveMbeParms (prev_mp, prev_mp_enhanced);
}

void
mbe_spectralAmpEnhance (mbe_parms * cur_mp)
{
  float Rm0, Rm1, R2m0, R2m1, Wl[57];
  int l;
  float sum, gamma, M;

  Rm0 = 0;
  Rm1 = 0;
  for (l = 1; l <= cur_mp->L; l++)
    {
      Rm0 = Rm0 + (cur_mp->Ml[l] * cur_mp->Ml[l]);
      Rm1 = Rm1 + ((cur_mp->Ml[l] * cur_mp->Ml[l]) * cosf (cur_mp->w0 * (float) l));
    }

  R2m0 = (Rm0*Rm0);
  R2m1 = (Rm1*Rm1);

  for (l = 1; l <= cur_mp->L; l++)
    {
      if (cur_mp->Ml[l] != 0)
        {
          Wl[l] = sqrtf (cur_mp->Ml[l]) * powf ((((float) 0.96 * (float) M_PI * ((R2m0 + R2m1) - ((float) 2 * Rm0 * Rm1 * cosf (cur_mp->w0 * (float) l)))) / (cur_mp->w0 * Rm0 * (R2m0 - R2m1))), (float) 0.25);

          if ((8 * l) <= cur_mp->L) {}
          else if (Wl[l] > 1.2f)
            cur_mp->Ml[l] = 1.2f * cur_mp->Ml[l];
          else if (Wl[l] < 0.5f)
            cur_mp->Ml[l] = 0.5f * cur_mp->Ml[l];
          else
            cur_mp->Ml[l] = Wl[l] * cur_mp->Ml[l];
        }
    }

  sum = 0;
  for (l = 1; l <= cur_mp->L; l++)
    {
      M = cur_mp->Ml[l];
      if (M < 0) M = -M;
      sum += (M*M);
    }

  if (sum == 0) gamma = (float) 1.0;
  else gamma = sqrtf (Rm0 / sum);

  for (l = 1; l <= cur_mp->L; l++)
    cur_mp->Ml[l] = gamma * cur_mp->Ml[l];
}

void
mbe_synthesizeSilencef (float *aout_buf)
{
  int n;
  for (n = 0; n < 160; n++) aout_buf[n] = 0.0f;
}

void
mbe_synthesizeSilence (short *aout_buf)
{
  int n;
  for (n = 0; n < 160; n++) aout_buf[n] = 0;
}

/* Adds amp(n) * sum_i cos(a_i n + b_i) + noise over the frame, where
 * amp(n) = win[n] * scale. Used for the unvoiced harmonic components. */
static void
mbe_add_unvoiced (float *out, const float *win, float scale,
                  float w0, int l, float wl, float uvthreshold,
                  float uvstep, float uvoffset, int uvquality,
                  const float *rph, float uvrand)
{
  uint32_t ph[64], inc[64];
  const int N = 160;
  const int noisy = wl > uvthreshold;
  const float noiseAmp = (wl - uvthreshold) * uvrand;

  for (int i = 0; i < uvquality; i++)
    {
      const float a = w0 * ((float) l + ((float) i * uvstep) - uvoffset);
      inc[i] = mbe_phase_q32 (a);
      ph[i] = mbe_phase_q32 (rph[i]);
    }

  for (int n = 0; n < N; n++)
    {
      float c = 0;
      for (int i = 0; i < uvquality; i++)
        {
          c += mbe_cos_q32 (ph[i]);
          ph[i] += inc[i];
          if (noisy)
            c += noiseAmp * mbe_rand();
        }
      out[n] += c * win[n] * scale;
    }
}

void
mbe_synthesizeSpeechf (float *aout_buf, mbe_parms * cur_mp, mbe_parms * prev_mp, int uvquality)
{
  mbe_cos_init();

  int i, l, n, maxl;
  float loguvquality;
  int numUv;
  float cw0, pw0, cw0l, pw0l;
  float uvsine, uvrand, uvthreshold, uvthresholdf;
  float uvstep, uvoffset;
  float qfactor;
  float rphase[64], rphase2[64];
  const int N = 160;

  uvthresholdf = (float) 2700;
  uvthreshold = ((uvthresholdf * (float) M_PI) / (float) 4000);
  uvsine = (float) 1.3591409 * (float) M_E;
  uvrand = (float) 2.0;

  if ((uvquality < 1) || (uvquality > 64)) uvquality = 3;

  if (uvquality == 1) loguvquality = (float) 1 / (float) M_E;
  else loguvquality = logf ((float) uvquality) / (float) uvquality;

  uvstep = (float) 1.0 / (float) uvquality;
  qfactor = loguvquality;
  uvoffset = (uvstep * (float) (uvquality - 1)) / (float) 2;

  numUv = 0;
  for (l = 1; l <= cur_mp->L; l++)
    if (cur_mp->Vl[l] == 0) numUv++;

  cw0 = cur_mp->w0;
  pw0 = prev_mp->w0;

  for (n = 0; n < N; n++) aout_buf[n] = 0.0f;

  if (cur_mp->L > prev_mp->L)
    {
      maxl = cur_mp->L;
      for (l = prev_mp->L + 1; l <= maxl; l++)
        {
          prev_mp->Ml[l] = 0.0f;
          prev_mp->Vl[l] = 1;
        }
    }
  else
    {
      maxl = prev_mp->L;
      for (l = cur_mp->L + 1; l <= maxl; l++)
        {
          cur_mp->Ml[l] = 0.0f;
          cur_mp->Vl[l] = 1;
        }
    }

  for (l = 1; l <= 56; l++)
    {
      cur_mp->PSIl[l] = prev_mp->PSIl[l] + ((pw0 + cw0) * ((float) (l * N) / (float) 2));
      if (l <= (int) (cur_mp->L / 4))
        cur_mp->PHIl[l] = cur_mp->PSIl[l];
      else
        cur_mp->PHIl[l] = cur_mp->PSIl[l] + ((numUv * mbe_rand_phase()) / cur_mp->L);
    }

  for (l = 1; l <= maxl; l++)
    {
      cw0l = cw0 * (float) l;
      pw0l = pw0 * (float) l;

      /* Voiced terms: previous frame fading out, current frame fading in.
       *   prev: Ws[n + N] * Ml * cos(pw0l * n + PHI)
       *   cur:  Ws[n]     * Ml * cos(cw0l * (n - N) + PHI)          */
      const int prevVoiced = prev_mp->Vl[l] == 1;
      const int curVoiced = cur_mp->Vl[l] == 1;

      if (!curVoiced && prevVoiced)
        {
          for (i = 0; i < uvquality; i++) rphase[i] = mbe_rand_phase();
          /* Noise and voiced terms must draw random numbers in the original
           * order, so the voiced part is interleaved sample by sample. */
          uint32_t ph = mbe_phase_q32 (prev_mp->PHIl[l]);
          const uint32_t inc = mbe_phase_q32 (pw0l);
          const float amp = prev_mp->Ml[l];
          float uv[160];
          for (n = 0; n < N; n++) uv[n] = 0.0f;
          mbe_add_unvoiced (uv, Ws, cur_mp->Ml[l] * uvsine * qfactor, cw0, l, cw0l,
                            uvthreshold, uvstep, uvoffset, uvquality, rphase, uvrand);
          for (n = 0; n < N; n++)
            {
              aout_buf[n] += Ws[n + N] * amp * mbe_cos_q32 (ph) + uv[n];
              ph += inc;
            }
        }
      else if (curVoiced && !prevVoiced)
        {
          for (i = 0; i < uvquality; i++) rphase[i] = mbe_rand_phase();
          uint32_t ph = mbe_phase_q32 (cur_mp->PHIl[l] - cw0l * (float) N);
          const uint32_t inc = mbe_phase_q32 (cw0l);
          const float amp = cur_mp->Ml[l];
          float uv[160];
          for (n = 0; n < N; n++) uv[n] = 0.0f;
          mbe_add_unvoiced (uv, Ws + N, prev_mp->Ml[l] * uvsine * qfactor, pw0, l, pw0l,
                            uvthreshold, uvstep, uvoffset, uvquality, rphase, uvrand);
          for (n = 0; n < N; n++)
            {
              aout_buf[n] += Ws[n] * amp * mbe_cos_q32 (ph) + uv[n];
              ph += inc;
            }
        }
      else if (curVoiced || prevVoiced)
        {
          uint32_t ph1 = mbe_phase_q32 (prev_mp->PHIl[l]);
          const uint32_t inc1 = mbe_phase_q32 (pw0l);
          uint32_t ph2 = mbe_phase_q32 (cur_mp->PHIl[l] - cw0l * (float) N);
          const uint32_t inc2 = mbe_phase_q32 (cw0l);
          const float amp1 = prev_mp->Ml[l];
          const float amp2 = cur_mp->Ml[l];
          for (n = 0; n < N; n++)
            {
              aout_buf[n] += Ws[n + N] * amp1 * mbe_cos_q32 (ph1)
                           + Ws[n] * amp2 * mbe_cos_q32 (ph2);
              ph1 += inc1;
              ph2 += inc2;
            }
        }
      else
        {
          for (i = 0; i < uvquality; i++) rphase[i] = mbe_rand_phase();
          for (i = 0; i < uvquality; i++) rphase2[i] = mbe_rand_phase();
          /* Original order draws previous and current noise per sample,
           * interleaved; equivalence of the noise sequence is statistical. */
          mbe_add_unvoiced (aout_buf, Ws + N, prev_mp->Ml[l] * uvsine * qfactor, pw0, l, pw0l,
                            uvthreshold, uvstep, uvoffset, uvquality, rphase, uvrand);
          mbe_add_unvoiced (aout_buf, Ws, cur_mp->Ml[l] * uvsine * qfactor, cw0, l, cw0l,
                            uvthreshold, uvstep, uvoffset, uvquality, rphase2, uvrand);
        }
    }
}

void
mbe_synthesizeSpeech (short *aout_buf, mbe_parms * cur_mp, mbe_parms * prev_mp, int uvquality)
{
  float float_buf[160];
  mbe_synthesizeSpeechf (float_buf, cur_mp, prev_mp, uvquality);
  mbe_floattoshort (float_buf, aout_buf);
}

void
mbe_floattoshort (float *float_buf, short *aout_buf)
{
  short *aout_buf_p;
  float *float_buf_p;
  int i, again;
  float audio;

  again = 7;
  aout_buf_p = aout_buf;
  float_buf_p = float_buf;

  for (i = 0; i < 160; i++)
    {
      audio = again * *float_buf_p;

      if (audio > 32760) audio = 32760;
      else if (audio < -32760) audio = -32760;

      *aout_buf_p = (short) audio;
      aout_buf_p++;
      float_buf_p++;
    }
}
