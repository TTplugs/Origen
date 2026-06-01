#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "lv2/core/lv2.h"

static const char* kUri = "urn:asier:lv2:origen";

enum PortIndex : uint32_t {
  IN_L = 0,
  IN_R,
  OUT_L,
  OUT_R,
  RESAMPLE_FREQ,
  TAPE_SATURATION,
  NOISE,
  MOVEMENT,
  CHORUS
};

enum ParamIndex : uint32_t {
  P_RESAMPLE_FREQ = 0,
  P_TAPE_SATURATION,
  P_NOISE,
  P_MOVEMENT,
  P_CHORUS,
  kParamCount
};

struct ParamDef {
  float def;
  float min;
  float max;
};

static const ParamDef kParamDefs[kParamCount] = {
    {12000.0f, 200.0f, 22050.0f},  // resample_freq
    {0.25f, 0.0f, 1.0f},           // tape_saturation
    {0.10f, 0.0f, 1.0f},           // noise
    {0.20f, 0.0f, 1.0f},           // movement
    {0.15f, 0.0f, 1.0f}            // chorus
};

static constexpr float kPi = 3.14159265358979323846f;
static constexpr float kTwoPi = 6.28318530717958647692f;
static constexpr float kRefSampleRate = 48000.0f;
static constexpr uint32_t kMoveSize = 8192u;
static constexpr uint32_t kMoveMask = kMoveSize - 1u;
static constexpr uint32_t kChorusSize = 4096u;
static constexpr uint32_t kChorusMask = kChorusSize - 1u;

struct Plugin {
  float sr;
  const float* in_l;
  const float* in_r;
  float* out_l;
  float* out_r;
  const float* controls[kParamCount];
  float smooth[kParamCount];

  uint32_t rng;

  // Noise state.
  float pink_l[7];
  float pink_r[7];
  float noise_env_phase;

  // Resampler state.
  float rs_pre_l;
  float rs_pre_r;
  float rs_post_l;
  float rs_post_r;
  float rs_hold_l;
  float rs_hold_r;
  uint32_t rs_counter;
  uint32_t rs_factor;

  // Tape memory.
  float tape_mem_l;
  float tape_mem_r;

  // Movement delay.
  float move_l[kMoveSize];
  float move_r[kMoveSize];
  uint32_t move_wpos;
  float wow_phase;
  float flutter_phase;
  float rand_mod_l;
  float rand_mod_r;

  // Chorus delay.
  float chorus_l[kChorusSize];
  float chorus_r[kChorusSize];
  uint32_t chorus_wpos;
  float chorus_phase;
  float bbd_lp_l;
  float bbd_lp_r;
};

static bool finite_float(float x) {
  return __builtin_isfinite(x);
}

static bool finite_double(double x) {
  return __builtin_isfinite(x);
}

static float finite_or(float x, float fallback) {
  return finite_float(x) ? x : fallback;
}

static float clamp(float x, float lo, float hi) {
  x = finite_or(x, lo);
  return x < lo ? lo : (x > hi ? hi : x);
}

static float zap(float x) {
  x = finite_or(x, 0.0f);
  return fabsf(x) < 1.0e-20f ? 0.0f : x;
}

static float sample_rate(const Plugin* p) {
  return (p && finite_float(p->sr) && p->sr >= 1000.0f && p->sr <= 384000.0f) ? p->sr : kRefSampleRate;
}

static int nearest_int(float x) {
  x = finite_or(x, 0.0f);
  return static_cast<int>(x + (x >= 0.0f ? 0.5f : -0.5f));
}

static float quantize_2(float x) {
  x = finite_or(x, 0.0f);
  const float scaled = x * 100.0f;
  const int32_t rounded = static_cast<int32_t>(scaled + (scaled >= 0.0f ? 0.5f : -0.5f));
  return static_cast<float>(rounded) * 0.01f;
}

static float time_coef_ms(const Plugin* p, float ms) {
  ms = clamp(ms, 0.1f, 20000.0f);
  const float sr = sample_rate(p);
  return finite_or(expf(-1.0f / (0.001f * ms * sr)), 0.0f);
}

static float wrap_phase01(float x) {
  if (!finite_float(x)) return 0.0f;
  while (x >= 1.0f) x -= 1.0f;
  while (x < 0.0f) x += 1.0f;
  return x;
}

static float soft_clip(float x) {
  x = finite_or(x, 0.0f);
  return finite_or(tanhf(x), 0.0f);
}

static uint32_t next_u32(Plugin* p) {
  p->rng ^= p->rng << 13;
  p->rng ^= p->rng >> 17;
  p->rng ^= p->rng << 5;
  return p->rng;
}

static float frand_bi(Plugin* p) {
  return (static_cast<float>((next_u32(p) >> 8) & 0x00FFFFFFu) * (1.0f / 16777215.0f)) * 2.0f - 1.0f;
}

static float one_pole_alpha(float fc, float sr) {
  fc = clamp(fc, 20.0f, sr * 0.45f);
  return clamp(1.0f - finite_or(expf(-2.0f * kPi * fc / sr), 0.0f), 0.00001f, 0.99f);
}

static float read_hermite(const float* buf, uint32_t mask, uint32_t wpos, float delay_samples) {
  delay_samples = clamp(delay_samples, 1.0f, static_cast<float>(mask - 2u));
  float r = static_cast<float>(wpos) - delay_samples;
  while (r < 0.0f) r += static_cast<float>(mask + 1u);
  while (r >= static_cast<float>(mask + 1u)) r -= static_cast<float>(mask + 1u);

  const int32_t i = static_cast<int32_t>(r);
  const float frac = r - static_cast<float>(i);
  const uint32_t i0 = static_cast<uint32_t>(i - 1) & mask;
  const uint32_t i1 = static_cast<uint32_t>(i) & mask;
  const uint32_t i2 = static_cast<uint32_t>(i + 1) & mask;
  const uint32_t i3 = static_cast<uint32_t>(i + 2) & mask;

  const float x0 = buf[i0];
  const float x1 = buf[i1];
  const float x2 = buf[i2];
  const float x3 = buf[i3];

  const float a = -0.5f * x0 + 1.5f * x1 - 1.5f * x2 + 0.5f * x3;
  const float b = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
  const float c = -0.5f * x0 + 0.5f * x2;
  const float d = x1;
  return finite_or(((a * frac + b) * frac + c) * frac + d, 0.0f);
}

static float pink_sample(float* b, float white) {
  b[0] = 0.99886f * b[0] + white * 0.0555179f;
  b[1] = 0.99332f * b[1] + white * 0.0750759f;
  b[2] = 0.96900f * b[2] + white * 0.1538520f;
  b[3] = 0.86650f * b[3] + white * 0.3104856f;
  b[4] = 0.55000f * b[4] + white * 0.5329522f;
  b[5] = -0.7616f * b[5] - white * 0.0168980f;
  const float out = b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + white * 0.5362f;
  b[6] = white * 0.115926f;
  return finite_or(out * 0.11f, 0.0f);
}

static float tape_process(float x, float sat, float* mem) {
  sat = clamp(sat, 0.0f, 1.0f);
  x = finite_or(x, 0.0f);
  const float alpha = 0.80f + sat * 0.18f;
  *mem = alpha * (*mem) + (1.0f - alpha) * x;
  const float drive = 1.0f + sat * 8.5f;
  const float bias = sat * 0.04f;
  const float raw = tanhf((*mem + bias) * drive) - tanhf(bias * drive);
  const float norm = 1.0f / finite_or(tanhf(drive), 1.0f);
  return finite_or(raw * norm * (1.0f - sat * 0.15f), 0.0f);
}

static void init_plugin(Plugin* p, float sr) {
  memset(p, 0, sizeof(Plugin));
  p->sr = sr;
  p->rng = 0x4F524947u;  // "ORIG"
  p->rs_factor = 1u;
  for (uint32_t i = 0; i < kParamCount; ++i) {
    p->controls[i] = nullptr;
    p->smooth[i] = kParamDefs[i].def;
  }
}

static void reset_dsp_state(Plugin* p) {
  if (!p) return;
  p->noise_env_phase = 0.0f;
  p->rs_pre_l = p->rs_pre_r = 0.0f;
  p->rs_post_l = p->rs_post_r = 0.0f;
  p->rs_hold_l = p->rs_hold_r = 0.0f;
  p->rs_counter = 0u;
  p->rs_factor = 1u;
  p->tape_mem_l = p->tape_mem_r = 0.0f;
  p->move_wpos = 0u;
  p->wow_phase = 0.0f;
  p->flutter_phase = 0.0f;
  p->rand_mod_l = p->rand_mod_r = 0.0f;
  p->chorus_wpos = 0u;
  p->chorus_phase = 0.0f;
  p->bbd_lp_l = p->bbd_lp_r = 0.0f;
  p->rng = 0x4F524947u;
  memset(p->pink_l, 0, sizeof(p->pink_l));
  memset(p->pink_r, 0, sizeof(p->pink_r));
  memset(p->move_l, 0, sizeof(p->move_l));
  memset(p->move_r, 0, sizeof(p->move_r));
  memset(p->chorus_l, 0, sizeof(p->chorus_l));
  memset(p->chorus_r, 0, sizeof(p->chorus_r));
}

static LV2_Handle instantiate(const LV2_Descriptor*, double rate, const char*, const LV2_Feature* const*) {
  Plugin* p = static_cast<Plugin*>(malloc(sizeof(Plugin)));
  if (!p) return nullptr;
  const float sr = (finite_double(rate) && rate >= 1000.0 && rate <= 384000.0) ? static_cast<float>(rate) : kRefSampleRate;
  init_plugin(p, sr);
  reset_dsp_state(p);
  return p;
}

static void connect_port(LV2_Handle instance, uint32_t port, void* data) {
  Plugin* p = static_cast<Plugin*>(instance);
  if (!p) return;

  switch (port) {
    case IN_L:
      p->in_l = static_cast<const float*>(data);
      break;
    case IN_R:
      p->in_r = static_cast<const float*>(data);
      break;
    case OUT_L:
      p->out_l = static_cast<float*>(data);
      break;
    case OUT_R:
      p->out_r = static_cast<float*>(data);
      break;
    case RESAMPLE_FREQ:
      p->controls[P_RESAMPLE_FREQ] = static_cast<const float*>(data);
      break;
    case TAPE_SATURATION:
      p->controls[P_TAPE_SATURATION] = static_cast<const float*>(data);
      break;
    case NOISE:
      p->controls[P_NOISE] = static_cast<const float*>(data);
      break;
    case MOVEMENT:
      p->controls[P_MOVEMENT] = static_cast<const float*>(data);
      break;
    case CHORUS:
      p->controls[P_CHORUS] = static_cast<const float*>(data);
      break;
  }
}

static void activate(LV2_Handle instance) {
  reset_dsp_state(static_cast<Plugin*>(instance));
}

static void run(LV2_Handle instance, uint32_t nframes) {
  Plugin* p = static_cast<Plugin*>(instance);
  if (!p || !p->in_l || !p->in_r || !p->out_l || !p->out_r) return;

  const float sr = sample_rate(p);
  const float smooth_step = 1.0f - time_coef_ms(p, 9.0f);

  for (uint32_t i = 0; i < nframes; ++i) {
    for (uint32_t k = 0; k < kParamCount; ++k) {
      const ParamDef* def = &kParamDefs[k];
      float target = p->controls[k] ? *p->controls[k] : def->def;
      target = clamp(target, def->min, def->max);
      target = quantize_2(target);
      p->smooth[k] += (target - p->smooth[k]) * smooth_step;
      p->smooth[k] = zap(clamp(p->smooth[k], def->min, def->max));
    }

    float x_l = finite_or(p->in_l[i], 0.0f);
    float x_r = finite_or(p->in_r[i], 0.0f);

    const float resample_freq = clamp(p->smooth[P_RESAMPLE_FREQ], 200.0f, 22050.0f);
    const float sat = clamp(p->smooth[P_TAPE_SATURATION], 0.0f, 1.0f);
    const float noise_amt = clamp(p->smooth[P_NOISE], 0.0f, 1.0f);
    const float movement = clamp(p->smooth[P_MOVEMENT], 0.0f, 1.0f);
    const float chorus = clamp(p->smooth[P_CHORUS], 0.0f, 1.0f);

    // Noise injection before resampling so noise is degraded by downsampling.
    p->noise_env_phase = wrap_phase01(p->noise_env_phase + 0.07f / sr);
    const float noise_env = 1.0f + 0.05f * sinf(kTwoPi * p->noise_env_phase);
    const float n_l = pink_sample(p->pink_l, frand_bi(p)) * noise_amt * 0.16f * noise_env;
    const float n_r = pink_sample(p->pink_r, frand_bi(p)) * noise_amt * 0.16f * noise_env;
    x_l += n_l;
    x_r += n_r;

    // Resampler core: anti-alias filter -> downsample hold -> reconstruction low-pass.
    const float nyquist_target = clamp(resample_freq, 200.0f, sr * 0.49f);
    int factor_i = nearest_int(sr / (2.0f * nyquist_target));
    if (factor_i < 1) factor_i = 1;
    if (factor_i > 96) factor_i = 96;
    const uint32_t factor = static_cast<uint32_t>(factor_i);
    p->rs_factor = factor;

    const float aa_a = one_pole_alpha(nyquist_target, sr);
    p->rs_pre_l += (x_l - p->rs_pre_l) * aa_a;
    p->rs_pre_r += (x_r - p->rs_pre_r) * aa_a;
    p->rs_pre_l = zap(clamp(p->rs_pre_l, -4.0f, 4.0f));
    p->rs_pre_r = zap(clamp(p->rs_pre_r, -4.0f, 4.0f));

    if (p->rs_counter == 0u) {
      p->rs_hold_l = p->rs_pre_l;
      p->rs_hold_r = p->rs_pre_r;
    }
    p->rs_counter += 1u;
    if (p->rs_counter >= p->rs_factor) p->rs_counter = 0u;

    const float rec_a = one_pole_alpha(nyquist_target * 0.85f, sr);
    p->rs_post_l += (p->rs_hold_l - p->rs_post_l) * rec_a;
    p->rs_post_r += (p->rs_hold_r - p->rs_post_r) * rec_a;
    x_l = p->rs_post_l;
    x_r = p->rs_post_r;

    // Tape saturation after resampler, to regenerate harmonics in-band.
    x_l = tape_process(x_l, sat, &p->tape_mem_l);
    x_r = tape_process(x_r, sat, &p->tape_mem_r);

    // Movement: variable delay with wow + flutter and random mode blend.
    p->move_l[p->move_wpos] = x_l;
    p->move_r[p->move_wpos] = x_r;

    p->rand_mod_l = 0.995f * p->rand_mod_l + 0.005f * frand_bi(p);
    p->rand_mod_r = 0.995f * p->rand_mod_r + 0.005f * frand_bi(p);

    const float wow_rate = 0.60f + movement * 1.10f;
    const float flutter_rate = 6.0f + movement * 8.5f;
    p->wow_phase = wrap_phase01(p->wow_phase + wow_rate / sr);
    p->flutter_phase = wrap_phase01(p->flutter_phase + flutter_rate / sr);

    const float base_delay = 0.0050f * sr;
    const float depth = movement * 0.0045f * sr;
    const float fixed_blend = (movement <= 0.5f) ? 1.0f : (1.0f - (movement - 0.5f) * 2.0f * 0.7f);
    const float random_blend = (movement <= 0.5f) ? 0.0f : ((movement - 0.5f) * 2.0f);

    const float wow_mod = sinf(kTwoPi * p->wow_phase) * 0.70f;
    const float flutter_mod = sinf(kTwoPi * p->flutter_phase) * 0.25f;
    const float mod_l = (wow_mod + flutter_mod) * fixed_blend + p->rand_mod_l * 0.55f * random_blend;
    const float mod_r = (wow_mod + flutter_mod) * fixed_blend + p->rand_mod_r * 0.55f * random_blend;

    const float d_l = clamp(base_delay + mod_l * depth, 1.0f, static_cast<float>(kMoveSize - 3u));
    const float d_r = clamp(base_delay + mod_r * depth, 1.0f, static_cast<float>(kMoveSize - 3u));
    x_l = read_hermite(p->move_l, kMoveMask, p->move_wpos, d_l);
    x_r = read_hermite(p->move_r, kMoveMask, p->move_wpos, d_r);
    p->move_wpos = (p->move_wpos + 1u) & kMoveMask;

    // Juno-inspired chorus with slow/fast mode behavior on a single knob.
    p->chorus_l[p->chorus_wpos] = x_l;
    p->chorus_r[p->chorus_wpos] = x_r;

    const float mode_fast = (chorus > 0.5f) ? (chorus - 0.5f) * 2.0f : 0.0f;
    const float mode_slow = (chorus <= 0.5f) ? chorus * 2.0f : 1.0f - mode_fast * 0.3f;
    const float rate = 0.50f * mode_slow + 0.82f * mode_fast;
    const float depth_ms = (0.0030f * mode_slow + 0.0058f * mode_fast) * sr;
    const float mix = clamp(chorus * 0.70f, 0.0f, 0.70f);

    p->chorus_phase = wrap_phase01(p->chorus_phase + rate / sr);
    const float lfo_l = sinf(kTwoPi * p->chorus_phase);
    const float lfo_r = sinf(kTwoPi * wrap_phase01(p->chorus_phase + 0.25f));
    const float ch_base = 0.0050f * sr;
    const float ch_d_l = clamp(ch_base + depth_ms * lfo_l, 1.0f, static_cast<float>(kChorusSize - 3u));
    const float ch_d_r = clamp(ch_base + depth_ms * lfo_r, 1.0f, static_cast<float>(kChorusSize - 3u));
    float wet_l = read_hermite(p->chorus_l, kChorusMask, p->chorus_wpos, ch_d_l);
    float wet_r = read_hermite(p->chorus_r, kChorusMask, p->chorus_wpos, ch_d_r);
    p->chorus_wpos = (p->chorus_wpos + 1u) & kChorusMask;

    const float bbd_fc = 9000.0f - chorus * 1800.0f;
    const float bbd_a = one_pole_alpha(bbd_fc, sr);
    p->bbd_lp_l += (wet_l - p->bbd_lp_l) * bbd_a;
    p->bbd_lp_r += (wet_r - p->bbd_lp_r) * bbd_a;
    wet_l = p->bbd_lp_l;
    wet_r = p->bbd_lp_r;

    x_l = x_l * (1.0f - mix) + wet_l * mix;
    x_r = x_r * (1.0f - mix) + wet_r * mix;

    x_l = soft_clip(x_l);
    x_r = soft_clip(x_r);
    p->out_l[i] = clamp(zap(x_l), -1.0f, 1.0f);
    p->out_r[i] = clamp(zap(x_r), -1.0f, 1.0f);
  }
}

static void cleanup(LV2_Handle instance) {
  Plugin* p = static_cast<Plugin*>(instance);
  if (!p) return;
  free(p);
}

static const LV2_Descriptor descriptor = {
    kUri, instantiate, connect_port, activate, run, nullptr, cleanup, nullptr};

extern "C" LV2_SYMBOL_EXPORT const LV2_Descriptor* lv2_descriptor(uint32_t index) {
  return index == 0 ? &descriptor : nullptr;
}
