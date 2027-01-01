#include <math.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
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
  FILTER_MODE,
  SAT_ENABLED,
  SAT_AMOUNT,
  SAT_MODE,
  TAPE_TYPE,
  TAPE_ENABLED,
  NOISE_LEVEL,
  NOISE_POSITION,
  MOV_ENABLED,
  MOV_AMOUNT,
  MOV_MODE,
  CHORUS_ENABLED,
  CHORUS_AMOUNT,
  CHORUS_MODE
};

enum ParamIndex : uint32_t {
  P_RESAMPLE_FREQ = 0,
  P_FILTER_MODE,
  P_SAT_ENABLED,
  P_SAT_AMOUNT,
  P_SAT_MODE,
  P_TAPE_TYPE,
  P_TAPE_ENABLED,
  P_NOISE_LEVEL,
  P_NOISE_POSITION,
  P_MOV_ENABLED,
  P_MOV_AMOUNT,
  P_MOV_MODE,
  P_CHORUS_ENABLED,
  P_CHORUS_AMOUNT,
  P_CHORUS_MODE,
  kParamCount
};

enum FilterMode : int {
  FILTER_PRE = 0,
  FILTER_POST = 1,
  FILTER_BOTH = 2
};

enum SatMode : int {
  SAT_TUBE = 0,
  SAT_DRIVE = 1
};

enum TapeType : int {
  TAPE_REEL_TO_REEL_1 = 0,
  TAPE_REEL_TO_REEL_2 = 1,
  TAPE_CASSETTE = 2,
  TAPE_VINTAGE = 3
};

enum NoisePosition : int {
  NOISE_PRE = 0,
  NOISE_POST = 1
};

enum MovMode : int {
  MOV_RANDOM = 0,
  MOV_WOW_FLUTTER = 1
};

enum ChorusMode : int {
  CHORUS_SLOW = 0,
  CHORUS_FAST = 1
};

struct ParamDef {
  float def;
  float min;
  float max;
};

static const ParamDef kParamDefs[kParamCount] = {
    {44100.0f, 44.0f, 44100.0f},  // resample_freq
    {2.0f, 0.0f, 2.0f},           // filter_mode
    {0.0f, 0.0f, 1.0f},           // sat_enabled
    {0.0f, 0.0f, 1.0f},           // sat_amount
    {0.0f, 0.0f, 1.0f},           // sat_mode
    {0.0f, 0.0f, 3.0f},           // tape_type
    {1.0f, 0.0f, 1.0f},           // tape_enabled
    {0.0f, 0.0f, 1.0f},           // noise_level
    {0.0f, 0.0f, 1.0f},           // noise_position
    {0.0f, 0.0f, 1.0f},           // mov_enabled
    {0.0f, 0.0f, 1.0f},           // mov_amount
    {1.0f, 0.0f, 1.0f},           // mov_mode
    {0.0f, 0.0f, 1.0f},           // chorus_enabled
    {0.0f, 0.0f, 1.0f},           // chorus_amount
    {0.0f, 0.0f, 1.0f}            // chorus_mode
};

static const uint8_t kDiscreteParam[kParamCount] = {
    0, 1, 1, 0, 1, 1, 1, 0, 1, 1, 0, 1, 1, 0, 1};

struct TapePreset {
  float bias;
  float pre_alpha;
  float hf_fc;
  float hf_gain_db;
  float drive_mul;
};

static const TapePreset kTapePresets[4] = {
    {0.018f, 0.82f, 7600.0f, -1.0f, 1.00f},
    {0.026f, 0.86f, 6200.0f, -2.3f, 1.15f},
    {0.031f, 0.90f, 4800.0f, -3.8f, 1.30f},
    {0.038f, 0.93f, 3600.0f, -5.5f, 1.45f}};

static constexpr float kPi = 3.14159265358979323846f;
static constexpr float kTwoPi = 6.28318530717958647692f;
static constexpr float kRefSampleRate = 48000.0f;
static constexpr uint32_t kFirLen = 64u;
static constexpr uint32_t kMovBufSize = 16384u;
static constexpr uint32_t kMovBufMask = kMovBufSize - 1u;
// At 384 kHz the 15 ms peak needs 5760 frames plus Hermite neighbours.
// Use the next power of two for masked indexing.
static constexpr uint32_t kChorusBufSize = 8192u;
static_assert(kChorusBufSize >= 5760u+3u, "chorus history");
// Eight cutoff steps per FIR frequency bin from DC to Nyquist.
static constexpr uint32_t kIntervals = 4*kFirLen;
static constexpr uint32_t kChorusBufMask = kChorusBufSize - 1u;

// Mirrored history keeps all taps contiguous, newest first. Each SIMD
// lane follows one channel in R1 order, without horizontal reductions.
// Four NEON accumulators, each holding two stereo frames. The extra
// history preserves all 64 taps for the earliest frame of a batch.
static constexpr uint32_t kBatch = 8;
static constexpr uint32_t kHistory = kFirLen + kBatch - 1;
struct StereoFir {
  float history[4*kHistory];
  uint32_t pos;
};

struct Plugin {
  float sr;
  const float* in_l;
  const float* in_r;
  float* out_l;
  float* out_r;
  const float* controls[kParamCount];
  float smooth[kParamCount];

  uint32_t rng_noise;
  uint32_t rng_mov;

  // Pink noise states.
  float pink_l[7];
  float pink_r[7];
  float noise_env_phase;

  // Resampler coefficients and states.
  float aa_coeff[kFirLen];
  float bank[kIntervals+1][kFirLen];
  StereoFir aa, rec;
  float resample_fc_last;
  double clock_hz, phase;
  uint32_t filter_tick;
  float previous_l, previous_r;
  bool primed;
  float held_l;
  float held_r;

  // Saturation states.
  float sat_pre_l;
  float sat_pre_r;
  float sat_deemph_l;
  float sat_deemph_r;

  // Movement states.
  float rand_lp_state;
  float rand_lp_alpha;
  float wow_phase;
  float flutter_phase;
  float mov_buf_l[kMovBufSize];
  float mov_buf_r[kMovBufSize];
  uint32_t mov_write;

  // Chorus states.
  float chorus_buf_l[kChorusBufSize];
  float chorus_buf_r[kChorusBufSize];
  uint32_t chorus_write;
  double chorus_phase;
  float chorus_depth, chorus_mix;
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

static float db_to_gain(float db) {
  return finite_or(powf(10.0f, db / 20.0f), 1.0f);
}

static float soft_clip(float x) {
  x = finite_or(x, 0.0f);
  return finite_or(tanhf(x), 0.0f);
}

static int control_switch(float x) {
  return x >= 0.5f ? 1 : 0;
}

static uint32_t next_u32(uint32_t* state) {
  *state ^= *state << 13;
  *state ^= *state >> 17;
  *state ^= *state << 5;
  return *state;
}

static float rand_bi(uint32_t* state) {
  return (static_cast<float>((next_u32(state) >> 8) & 0x00FFFFFFu) * (1.0f / 16777215.0f)) * 2.0f - 1.0f;
}

static float bessel_i0(float x) {
  x = fabsf(x);
  float sum = 1.0f;
  float y = 1.0f;
  const float t = x * 0.5f;
  for (int k = 1; k < 20; ++k) {
    y *= (t / static_cast<float>(k));
    const float add = y * y;
    sum += add;
    if (add < 1.0e-8f) break;
  }
  return sum;
}

static void design_kaiser_lowpass(float* coeffs, uint32_t len, float fc_norm, float beta) {
  fc_norm = clamp(fc_norm, 0.0005f, 0.499f);
  const float denom = bessel_i0(beta);
  const float center = 0.5f * static_cast<float>(len - 1u);

  float norm = 0.0f;
  for (uint32_t n = 0; n < len; ++n) {
    const float m = static_cast<float>(n) - center;
    float h = 0.0f;
    if (fabsf(m) < 1.0e-6f) {
      h = 2.0f * fc_norm;
    } else {
      h = sinf(2.0f * kPi * fc_norm * m) / (kPi * m);
    }

    const float r = (2.0f * static_cast<float>(n) / static_cast<float>(len - 1u)) - 1.0f;
    const float w = bessel_i0(beta * sqrtf(fmaxf(0.0f, 1.0f - r * r))) / denom;
    coeffs[n] = h * w;
    norm += coeffs[n];
  }

  if (fabsf(norm) > 1.0e-12f) {
    const float inv = 1.0f / norm;
    for (uint32_t n = 0; n < len; ++n) coeffs[n] *= inv;
  }
}

static inline void fir_batch(StereoFir& f, const float* coeff, float* frames, uint32_t count) {
  for (uint32_t i=0; i<count; ++i) {
    f.pos = f.pos ? f.pos-1 : kHistory-1;
    float* h = f.history + 2*f.pos;
    h[0] = h[2*kHistory] = frames[2*i];
    h[1] = h[2*kHistory+1] = frames[2*i+1];
  }
  const float* h = f.history + 2*f.pos;
#if defined(__aarch64__)
  if (count == kBatch) {
    float32x4_t a = vdupq_n_f32(0.f), b = a, c = a, d = a;
    for (uint32_t j=0; j<kFirLen; ++j) {
      const float* x = h + 2*j;
      const float gain = coeff[j];
      a = vfmaq_n_f32(a, vld1q_f32(x), gain);
      b = vfmaq_n_f32(b, vld1q_f32(x+4), gain);
      c = vfmaq_n_f32(c, vld1q_f32(x+8), gain);
      d = vfmaq_n_f32(d, vld1q_f32(x+12), gain);
    }
    // History runs backwards. Swap stereo pairs, never left and right.
    vst1q_f32(frames,    vextq_f32(d,d,2));
    vst1q_f32(frames+4,  vextq_f32(c,c,2));
    vst1q_f32(frames+8,  vextq_f32(b,b,2));
    vst1q_f32(frames+12, vextq_f32(a,a,2));
    for (unsigned i=0; i<2*kBatch; ++i) frames[i]=finite_or(frames[i],0.f);
    return;
  }
#endif
  for (uint32_t i=0; i<count; ++i) {
    const float* x = h + 2*(count-i-1);
    float a=0, b=0;
    for (uint32_t j=0; j<kFirLen; ++j) {
      a += coeff[j]*x[2*j];
      b += coeff[j]*x[2*j+1];
    }
    frames[2*i]=finite_or(a,0.f);
    frames[2*i+1]=finite_or(b,0.f);
  }
}

static float pink_tick(float* b, float white) {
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

static void update_resampler(Plugin* p, float hz) {
  const float fc = clamp(hz/(2.f*p->sr),0.0005f,0.499f);
  if (fc == p->resample_fc_last) return;
  const float index=fc*kIntervals;
  const uint32_t row=(uint32_t)index;
  const float t=index-row;
  for (uint32_t j=0;j<kFirLen;++j) {
    const float a=p->bank[row][j];
    p->aa_coeff[j]=a+t*(p->bank[row+1][j]-a);
  }
  p->resample_fc_last=fc;
}

// Keep the intermediate rounding used by the R1 ARM64 binary.
static inline float rounded_product(float x) {
#if defined(__GNUC__) && __GNUC__ >= 12 && !defined(__clang__)
    return __builtin_assoc_barrier(x);
#else
    volatile float value = x;
    return value;
#endif
}

struct SatSettings {
  float drive, bias, offset, norm, gain, shelf;
};

static float saturate_tube(float x, const SatSettings& st, const TapePreset* tp, float* pre_state, float* deemph_state) {
  const float alpha = clamp(tp->pre_alpha, 0.0f, 0.9999f);
  *pre_state = alpha * (*pre_state) + (1.0f - alpha) * x;

  const float raw = tanhf((*pre_state + st.bias) * st.drive) - st.offset;
  float y = raw / st.norm;

  // De-emphasis style high shelf approximation: lowpass split + HF gain.
  const float a = st.shelf;
  *deemph_state += (y - *deemph_state) * a;
  const float low = *deemph_state;
  const float high = y - low;
  const float hg = st.gain;
  y = low + rounded_product(high * hg);
  return finite_or(y, 0.0f);
}

static float saturate_drive(float x, const SatSettings& st, const TapePreset* tp, float* pre_state, float* deemph_state) {
  const float alpha = clamp(tp->pre_alpha + 0.04f, 0.0f, 0.9999f);
  *pre_state = alpha * (*pre_state) + (1.0f - alpha) * x;

  float y = *pre_state * st.drive;
  const float abs_y = fabsf(y);
  if (abs_y > 0.7f) {
    const float s = (y >= 0.0f) ? 1.0f : -1.0f;
    const float t = clamp((abs_y - 0.7f) / 0.6f, 0.0f, 1.0f);
    y = s * (0.7f + (1.0f - expf(-3.0f * t)) * 0.35f);
  }
  y = clamp(y, -1.0f, 1.0f);
  y = soft_clip(y);

  const float a = st.shelf;
  *deemph_state += (y - *deemph_state) * a;
  const float low = *deemph_state;
  const float high = y - low;
  const float hg = st.gain;
  y = low + rounded_product(high * hg);
  return finite_or(y, 0.0f);
}

static void init_plugin(Plugin* p, float sr) {
  memset(p, 0, sizeof(Plugin));
  p->sr = sr;
  p->rng_noise = 0xC0FFEE11u;
  p->rng_mov = 0x51A7E33Fu;
  p->resample_fc_last = -1.0f;
  // Design only at instantiation. PRE and POST have separate histories.
  for (uint32_t j=0;j<=kIntervals;++j)
    design_kaiser_lowpass(p->bank[j],kFirLen,0.5f*j/kIntervals,6.f);
  for (uint32_t i = 0; i < kParamCount; ++i) {
    p->controls[i] = nullptr;
    p->smooth[i] = kParamDefs[i].def;
  }
}

static void reset_dsp_state(Plugin* p) {
  if (!p) return;
  p->rng_noise = 0xC0FFEE11u;
  p->rng_mov = 0x51A7E33Fu;
  p->noise_env_phase = 0.0f;
  memset(p->pink_l, 0, sizeof(p->pink_l));
  memset(p->pink_r, 0, sizeof(p->pink_r));

  p->resample_fc_last = -1.0f;
  for (uint32_t j=0;j<kParamCount;++j) {
    const auto& d=kParamDefs[j];
    p->smooth[j]=p->controls[j] ? clamp(finite_or(*p->controls[j],d.def),d.min,d.max) : d.def;
  }
  p->clock_hz=fmin(p->sr,p->smooth[P_RESAMPLE_FREQ]);
  p->phase=0;
  p->primed=false;
  p->filter_tick=0;
  p->previous_l=p->previous_r=0;
  p->held_l = 0.0f;
  p->held_r = 0.0f;
  p->aa = {};
  p->rec = {};
  memset(p->aa_coeff, 0, sizeof(p->aa_coeff));


  p->sat_pre_l = 0.0f;
  p->sat_pre_r = 0.0f;
  p->sat_deemph_l = 0.0f;
  p->sat_deemph_r = 0.0f;

  p->rand_lp_state = 0.0f;
  p->rand_lp_alpha = 1.0f - expf(-2.0f * kPi * 1.5f / sample_rate(p));
  p->wow_phase = 0.0f;
  p->flutter_phase = 0.0f;
  p->mov_write = 0u;
  memset(p->mov_buf_l, 0, sizeof(p->mov_buf_l));
  memset(p->mov_buf_r, 0, sizeof(p->mov_buf_r));

  p->chorus_write = 0u;
  p->chorus_phase = 0;
  p->chorus_depth=control_switch(p->smooth[P_CHORUS_MODE]) ? .007f : .005f;
  p->chorus_mix=control_switch(p->smooth[P_CHORUS_ENABLED]) ? .60f*p->smooth[P_CHORUS_AMOUNT] : 0;
  p->bbd_lp_l = 0.0f;
  p->bbd_lp_r = 0.0f;
  memset(p->chorus_buf_l, 0, sizeof(p->chorus_buf_l));
  memset(p->chorus_buf_r, 0, sizeof(p->chorus_buf_r));
}

static LV2_Handle instantiate(const LV2_Descriptor*, double rate, const char*, const LV2_Feature* const*) {
  Plugin* p = static_cast<Plugin*>(malloc(sizeof(Plugin)));
  if (!p) return nullptr;

  const float sr = (finite_double(rate) && rate >= 1000.0 && rate <= 384000.0) ? static_cast<float>(rate) : kRefSampleRate;
  init_plugin(p, sr);
  reset_dsp_state(p);
  update_resampler(p, p->smooth[P_RESAMPLE_FREQ]);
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
    case FILTER_MODE:
      p->controls[P_FILTER_MODE] = static_cast<const float*>(data);
      break;
    case SAT_ENABLED:
      p->controls[P_SAT_ENABLED] = static_cast<const float*>(data);
      break;
    case SAT_AMOUNT:
      p->controls[P_SAT_AMOUNT] = static_cast<const float*>(data);
      break;
    case SAT_MODE:
      p->controls[P_SAT_MODE] = static_cast<const float*>(data);
      break;
    case TAPE_TYPE:
      p->controls[P_TAPE_TYPE] = static_cast<const float*>(data);
      break;
    case TAPE_ENABLED:
      p->controls[P_TAPE_ENABLED] = static_cast<const float*>(data);
      break;
    case NOISE_LEVEL:
      p->controls[P_NOISE_LEVEL] = static_cast<const float*>(data);
      break;
    case NOISE_POSITION:
      p->controls[P_NOISE_POSITION] = static_cast<const float*>(data);
      break;
    case MOV_ENABLED:
      p->controls[P_MOV_ENABLED] = static_cast<const float*>(data);
      break;
    case MOV_AMOUNT:
      p->controls[P_MOV_AMOUNT] = static_cast<const float*>(data);
      break;
    case MOV_MODE:
      p->controls[P_MOV_MODE] = static_cast<const float*>(data);
      break;
    case CHORUS_ENABLED:
      p->controls[P_CHORUS_ENABLED] = static_cast<const float*>(data);
      break;
    case CHORUS_AMOUNT:
      p->controls[P_CHORUS_AMOUNT] = static_cast<const float*>(data);
      break;
    case CHORUS_MODE:
      p->controls[P_CHORUS_MODE] = static_cast<const float*>(data);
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
  const auto* knob=p->controls[P_RESAMPLE_FREQ];
  const double target_hz=fmin(sr,round(100.*clamp(knob ? finite_or(*knob,44100.f) : 44100.f,44.f,44100.f))*.01);
  const float bbd_a=clamp(1.f-expf(-2.f*kPi*9000.f/sr),.00001f,.99f);

  if (!nframes) return;
  // ControlPort values are scalar for this run. Preserve the four
  // continuous ramps and the separate double precision capture clock.
  float targets[kParamCount] = {};
  for (uint32_t k=1; k<kParamCount; ++k) {
    const ParamDef& d = kParamDefs[k];
    const float v = clamp(p->controls[k] ? *p->controls[k] : d.def, d.min, d.max);
    if (kDiscreteParam[k])
      p->smooth[k] = clamp(float(nearest_int(v)), d.min, d.max);
    else targets[k] = quantize_2(v);
  }
  const int filter_mode = nearest_int(p->smooth[P_FILTER_MODE]);
  const int sat_enabled = control_switch(p->smooth[P_SAT_ENABLED]);
  const int sat_mode = nearest_int(p->smooth[P_SAT_MODE]);
  const int tape_type = nearest_int(p->smooth[P_TAPE_TYPE]);
  const int tape_enabled = control_switch(p->smooth[P_TAPE_ENABLED]);
  const int noise_position = nearest_int(p->smooth[P_NOISE_POSITION]);
  const int mov_enabled = control_switch(p->smooth[P_MOV_ENABLED]);
  const int mov_mode = nearest_int(p->smooth[P_MOV_MODE]);
  const int chorus_enabled = control_switch(p->smooth[P_CHORUS_ENABLED]);
  const int chorus_mode = nearest_int(p->smooth[P_CHORUS_MODE]);
  const int t_idx = tape_type < 0 ? 0 : (tape_type > 3 ? 3 : tape_type);
  TapePreset tp = kTapePresets[t_idx];
  if (!tape_enabled) {
    tp.bias = 0.0f;
    tp.pre_alpha = 0.80f;
    tp.hf_fc = 9000.0f;
    tp.hf_gain_db = 0.0f;
    tp.drive_mul = 1.0f;
  }
  const float shelf = clamp(1.f-expf(-2.f*kPi*tp.hf_fc/sr), .00001f, .99f);
  SatSettings settings = {};
  float last_amount = -1.f;
  auto ramp = [&](unsigned k) {
    float& v = p->smooth[k];
    v += (targets[k]-v)*smooth_step;
    v = zap(clamp(v,0.f,1.f));
    return v;
  };
  // Split at every coefficient refresh. No read or write crosses a host
  // block. All stages keep R1's sample order and independent state.
  for (uint32_t base=0; base<nframes;) {
    uint32_t count = nframes-base;
    if (count>kBatch) count=kBatch;
    const uint32_t until_refresh = 32u - (p->filter_tick % 32u);
    if (count>until_refresh) count=until_refresh;
    float frames[2*kBatch], noise[kBatch];
    double hz[kBatch];
    for (uint32_t j=0; j<count; ++j) {
      const uint32_t i=base+j;
      const float noise_level=noise[j]=ramp(P_NOISE_LEVEL);
      p->clock_hz+=(target_hz-p->clock_hz)*smooth_step;
      if (fabs(target_hz-p->clock_hz)<.005) p->clock_hz=target_hz;
      hz[j]=p->clock_hz;
      if (p->filter_tick++ % 32u == 0) update_resampler(p,(float)p->clock_hz);
      float x_l = finite_or(p->in_l[i], 0.0f);
      float x_r = finite_or(p->in_r[i], 0.0f);
      // Stage 1: noise pre.
      if (noise_position == NOISE_PRE && noise_level > 1.0e-6f) {
        p->noise_env_phase = wrap_phase01(p->noise_env_phase + 0.07f / sr);
        const float env = 1.0f + 0.05f * sinf(kTwoPi * p->noise_env_phase);
        x_l += pink_tick(p->pink_l, rand_bi(&p->rng_noise)) * noise_level * env * 0.18f;
        x_r += pink_tick(p->pink_r, rand_bi(&p->rng_noise)) * noise_level * env * 0.18f;
      }
      frames[2*j]=x_l;
      frames[2*j+1]=x_r;
    }
    if (filter_mode == FILTER_PRE || filter_mode == FILTER_BOTH)
      fir_batch(p->aa, p->aa_coeff, frames, count);
    for (uint32_t j=0; j<count; ++j) {
      float rs_l=frames[2*j], rs_r=frames[2*j+1];
      // Phase is measured in Hz, so integer rates accumulate exactly.
      // Interpolate at the crossing, then hold until the next sample.
      if (!p->primed) {
        p->held_l=rs_l;
        p->held_r=rs_r;
        p->primed=true;
      } else {
        p->phase+=hz[j];
        if (p->phase>=sr) {
          p->phase-=sr;
          const float back=(float)(p->phase/hz[j]);
          p->held_l=rs_l+back*(p->previous_l-rs_l);
          p->held_r=rs_r+back*(p->previous_r-rs_r);
        }
      }
      p->previous_l=rs_l;
      p->previous_r=rs_r;
      frames[2*j]=p->held_l;
      frames[2*j+1]=p->held_r;
    }
    if (filter_mode == FILTER_POST || filter_mode == FILTER_BOTH)
      fir_batch(p->rec, p->aa_coeff, frames, count);
    for (uint32_t j=0; j<count; ++j) {
      const uint32_t i=base+j;
      float x_l=frames[2*j], x_r=frames[2*j+1];
      const float noise_level=noise[j];
      const float sat_amount = ramp(P_SAT_AMOUNT);
      const float mov_amount = ramp(P_MOV_AMOUNT);
      const float chorus_amount = ramp(P_CHORUS_AMOUNT);
      // Stage 3: noise post.
      if (noise_position == NOISE_POST && noise_level > 1.0e-6f) {
        p->noise_env_phase = wrap_phase01(p->noise_env_phase + 0.07f / sr);
        const float env = 1.0f + 0.05f * sinf(kTwoPi * p->noise_env_phase);
        x_l += pink_tick(p->pink_l, rand_bi(&p->rng_noise)) * noise_level * env * 0.18f;
        x_r += pink_tick(p->pink_r, rand_bi(&p->rng_noise)) * noise_level * env * 0.18f;
      }

      // Stage 4: saturation with tape presets.
      if (sat_enabled) {
        // Both channels use identical gain and bias for a given ramp value.
        if (sat_amount != last_amount) {
          last_amount = sat_amount;
          settings.shelf = shelf;
          if (sat_mode == SAT_DRIVE) {
            settings.drive = 1.f + sat_amount * 10.f * tp.drive_mul;
            settings.gain = db_to_gain(tp.hf_gain_db * (0.8f + 0.2f * sat_amount));
          } else {
            settings.drive = 1.f + sat_amount * 8.f * tp.drive_mul;
            settings.bias = tp.bias * (0.4f + sat_amount * 0.6f);
            settings.offset = tanhf(settings.bias * settings.drive);
            settings.norm = finite_or(tanhf(settings.drive),1.f);
            settings.gain = db_to_gain(tp.hf_gain_db * (0.6f + 0.4f * sat_amount));
          }
        }
        if (sat_mode == SAT_DRIVE) {
          x_l = saturate_drive(x_l, settings, &tp, &p->sat_pre_l, &p->sat_deemph_l);
          x_r = saturate_drive(x_r, settings, &tp, &p->sat_pre_r, &p->sat_deemph_r);
        } else {
          x_l = saturate_tube(x_l, settings, &tp, &p->sat_pre_l, &p->sat_deemph_l);
          x_r = saturate_tube(x_r, settings, &tp, &p->sat_pre_r, &p->sat_deemph_r);
        }
      }

      // Stage 5: movement (buffer always runs for click-free re-enable).
      p->mov_buf_l[p->mov_write] = x_l;
      p->mov_buf_r[p->mov_write] = x_r;
      float mov_mod = 0.0f;
      if (mov_enabled) {
        if (mov_mode == MOV_WOW_FLUTTER) {
          const float wow_rate = 0.55f + mov_amount * 1.0f;
          const float flutter_rate = 6.0f + mov_amount * 8.0f;
          p->wow_phase = wrap_phase01(p->wow_phase + wow_rate / sr);
          p->flutter_phase = wrap_phase01(p->flutter_phase + flutter_rate / sr);
          mov_mod = sinf(kTwoPi * p->wow_phase) * 0.78f + sinf(kTwoPi * p->flutter_phase) * 0.22f;
        } else {
          p->rand_lp_state += (rand_bi(&p->rng_mov) - p->rand_lp_state) * p->rand_lp_alpha;
          mov_mod = p->rand_lp_state;
        }
      } else {
        // Keep modulators alive during bypass.
        p->wow_phase = wrap_phase01(p->wow_phase + 0.8f / sr);
        p->flutter_phase = wrap_phase01(p->flutter_phase + 10.0f / sr);
        p->rand_lp_state += (rand_bi(&p->rng_mov) - p->rand_lp_state) * p->rand_lp_alpha;
      }

      const float base_d = 0.005f * sr;
      const float depth_d = mov_amount * 0.0045f * sr;
      const float d_l = clamp(base_d + mov_mod * depth_d, 1.0f, static_cast<float>(kMovBufSize - 3u));
      const float d_r = clamp(base_d + mov_mod * 1.03f * depth_d, 1.0f, static_cast<float>(kMovBufSize - 3u));
      if (mov_enabled) {
        x_l = read_hermite(p->mov_buf_l, kMovBufMask, p->mov_write, d_l);
        x_r = read_hermite(p->mov_buf_r, kMovBufMask, p->mov_write, d_r);
      }
      p->mov_write = (p->mov_write + 1u) & kMovBufMask;

      // Stage 6: chorus (buffer always runs for click-free re-enable).
      p->chorus_buf_l[p->chorus_write] = x_l;
      p->chorus_buf_r[p->chorus_write] = x_r;

      const float rate = (chorus_mode == CHORUS_FAST) ? 0.82f : 0.50f;
      const float target_depth=chorus_mode==CHORUS_FAST ? .007f : .005f;
      p->chorus_depth+=(target_depth-p->chorus_depth)*smooth_step;
      const float depth=p->chorus_depth*sr;
      p->chorus_phase+=(double)rate/sr;
      if (p->chorus_phase>=1.) p->chorus_phase-=1.;
      const float lfo_l=sinf(kTwoPi*(float)p->chorus_phase);
      const float lfo_r=cosf(kTwoPi*(float)p->chorus_phase);
      // Leave at least two source samples for the cubic reader even at low rates.
      const float ch_base=fmaxf(.008f*sr,.007f*sr+2.f);
      const float ch_d_l=ch_base+depth*lfo_l;
      const float ch_d_r=ch_base+depth*lfo_r;
      float wet_l = read_hermite(p->chorus_buf_l, kChorusBufMask, p->chorus_write, ch_d_l);
      float wet_r = read_hermite(p->chorus_buf_r, kChorusBufMask, p->chorus_write, ch_d_r);
      p->chorus_write = (p->chorus_write + 1u) & kChorusBufMask;

      p->bbd_lp_l += (wet_l - p->bbd_lp_l) * bbd_a;
      p->bbd_lp_r += (wet_r - p->bbd_lp_r) * bbd_a;
      wet_l = p->bbd_lp_l;
      wet_r = p->bbd_lp_r;

      const float mix=chorus_enabled ? chorus_amount*.60f : 0.f;
      p->chorus_mix+=(mix-p->chorus_mix)*smooth_step;
      if (fabsf(mix-p->chorus_mix)<1.e-6f) p->chorus_mix=mix;
      x_l+=p->chorus_mix*(wet_l-x_l);
      x_r+=p->chorus_mix*(wet_r-x_r);

      x_l = soft_clip(x_l);
      x_r = soft_clip(x_r);
      p->out_l[i] = clamp(zap(x_l), -1.0f, 1.0f);
      p->out_r[i] = clamp(zap(x_r), -1.0f, 1.0f);
    }
    base+=count;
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
