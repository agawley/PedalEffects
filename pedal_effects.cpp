// PedalEffects - Multi-effect pedal: Delay -> Reverb
// for the Hothouse DIY DSP Platform
// Copyright (c) 2026 Alex Gawley
//
// Clouds reverb DSP engine from pichenettes/eurorack.
//
// MIT License - see LICENSE file for details.

#include "daisysp.h"
#include "hothouse.h"
#include "clouds/dsp/frame.h"
#include "clouds/dsp/fx/reverb.h"

using clevelandmusicco::Hothouse;
using daisy::AudioHandle;
using daisy::Led;
using daisy::SaiHandle;

// ---------------------------------------------------------------------------
// Effect mode: each toggle switch maps to one of these per effect
// ---------------------------------------------------------------------------
enum EffectMode { MODE_OFF, MODE_ON, MODE_EDIT };

// ---------------------------------------------------------------------------
// Hardware
// ---------------------------------------------------------------------------
Hothouse hw;

// ---------------------------------------------------------------------------
// Delay — stereo delay lines in SDRAM
// ---------------------------------------------------------------------------
static constexpr size_t kDelayMaxSamples = 48000; // 1 s at 48 kHz
daisysp::DelayLine<float, kDelayMaxSamples> DSY_SDRAM_BSS delay_line_l;
daisysp::DelayLine<float, kDelayMaxSamples> DSY_SDRAM_BSS delay_line_r;
daisysp::OnePole tone_filt_l, tone_filt_r;
struct {
  float time     = 0.3f;
  float feedback = 0.4f;
  float tone     = 0.7f;
  float mix      = 0.4f;
} delay_params;

// ---------------------------------------------------------------------------
// Reverb — clouds stereo plate (existing)
// ---------------------------------------------------------------------------
clouds::Reverb reverb_l;
clouds::Reverb reverb_r;
uint16_t reverb_buffer_l[16384];
uint16_t reverb_buffer_r[16384];
struct {
  float time      = 0.5f;
  float damping   = 0.7f;
  float diffusion = 0.625f;
  float amount    = 0.5f;
} reverb_params;

// ---------------------------------------------------------------------------
// Output stage — Abbey Road filter (600Hz HPF + 10kHz LPF)
// ---------------------------------------------------------------------------
daisysp::OnePole abbey_hpf_l, abbey_hpf_r;
daisysp::OnePole abbey_lpf_l, abbey_lpf_r;
static constexpr float kAbbeyHpfFreq = 600.0f / 48000.0f;   // normalized
static constexpr float kAbbeyLpfFreq = 10000.0f / 48000.0f;  // normalized

// Soft clip: tanh saturation, unity gain for small signals
static inline float SoftClip(float x) {
  return tanhf(x);
}

// ---------------------------------------------------------------------------
// Knob pick-up: knobs only take effect after passing through stored value
// ---------------------------------------------------------------------------
static constexpr int NUM_KNOBS = 6;
static constexpr float kPickupThresh = 0.01f;  // ~1% dead zone for catch
bool knob_caught[NUM_KNOBS];
float knob_prev[NUM_KNOBS];

// Returns the stored param value that a knob maps to (in raw 0–1 knob space)
// so we can compare knob position to stored value in the same domain.
static float GetKnobTarget(int knob, int edit_target) {
  // edit_target: 0=none, 1=delay, 2=reverb
  if (edit_target == 1) {  // delay
    switch (knob) {
      case 0: return delay_params.time;
      case 1: return delay_params.feedback / 0.95f;
      case 2: return delay_params.tone;
      case 5: return delay_params.mix;
      default: return 0.0f;
    }
  } else if (edit_target == 2) {  // reverb
    switch (knob) {
      case 0: return reverb_params.time;
      case 1: return reverb_params.damping;
      case 2: return reverb_params.diffusion / 0.95f;
      case 5: return reverb_params.amount;
      default: return 0.0f;
    }
  }
  return 0.0f;
}

// ---------------------------------------------------------------------------
// Bypass / LEDs
// ---------------------------------------------------------------------------
Led led_bypass, led_edit;
bool bypass = true;
bool effect_tail = false;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static EffectMode ReadToggle(Hothouse::Toggleswitch tsw) {
  auto pos = hw.GetToggleswitchPosition(tsw);
  switch (pos) {
    case Hothouse::TOGGLESWITCH_UP:     return MODE_ON;
    case Hothouse::TOGGLESWITCH_DOWN:   return MODE_EDIT;
    default:                            return MODE_OFF;
  }
}

// ---------------------------------------------------------------------------
// Audio callback
// ---------------------------------------------------------------------------
void AudioCallback(AudioHandle::InputBuffer in, AudioHandle::OutputBuffer out,
                   size_t size) {
  hw.ProcessAllControls();

  // --- Master bypass (footswitch 2) ---
  if (hw.switches[Hothouse::FOOTSWITCH_2].RisingEdge()) {
    bypass = !bypass;
    if (bypass)
      effect_tail = true;
  }

  // --- Read toggle switches (SW1 unused, SW2=Delay, SW3=Reverb) ---
  EffectMode delay_mode  = ReadToggle(Hothouse::TOGGLESWITCH_2);
  EffectMode reverb_mode = ReadToggle(Hothouse::TOGGLESWITCH_3);

  // --- Determine edit target (lowest index wins) ---
  // Encoded as int for pick-up tracking: 0=none, 1=delay, 2=reverb
  static int prev_edit_target = 0;
  int edit_target = 0;
  if (delay_mode == MODE_EDIT)
    edit_target = 1;
  else if (reverb_mode == MODE_EDIT)
    edit_target = 2;

  // Reset pick-up state when edit target changes
  if (edit_target != prev_edit_target) {
    for (int i = 0; i < NUM_KNOBS; i++)
      knob_caught[i] = false;
    prev_edit_target = edit_target;
  }

  // --- Read knobs with pick-up behavior ---
  float knobs[NUM_KNOBS];
  knobs[0] = hw.GetKnobValue(Hothouse::KNOB_1);
  knobs[1] = hw.GetKnobValue(Hothouse::KNOB_2);
  knobs[2] = hw.GetKnobValue(Hothouse::KNOB_3);
  knobs[3] = hw.GetKnobValue(Hothouse::KNOB_4);
  knobs[4] = hw.GetKnobValue(Hothouse::KNOB_5);
  knobs[5] = hw.GetKnobValue(Hothouse::KNOB_6);

  // For each knob, check if it has caught up to the stored param value.
  // A knob catches when it crosses or lands within threshold of the target.
  if (edit_target != 0) {
    for (int i = 0; i < NUM_KNOBS; i++) {
      if (!knob_caught[i]) {
        float target = GetKnobTarget(i, edit_target);
        float diff = knobs[i] - target;
        float prev_diff = knob_prev[i] - target;
        // Caught if: within threshold, or crossed target since last read
        if ((diff > 0) != (prev_diff > 0) ||
            (diff > -kPickupThresh && diff < kPickupThresh)) {
          knob_caught[i] = true;
        }
      }
      knob_prev[i] = knobs[i];
    }
  }

  // --- Route caught knobs to edit target's param struct ---
  // Knob 6 is always mix for the active edit target
  if (edit_target == 1) {  // Delay
    if (knob_caught[0]) delay_params.time     = knobs[0];
    if (knob_caught[1]) delay_params.feedback = knobs[1] * 0.95f;
    if (knob_caught[2]) delay_params.tone     = knobs[2];
    if (knob_caught[5]) delay_params.mix      = knobs[5];
  } else if (edit_target == 2) {  // Reverb
    if (knob_caught[0]) reverb_params.time       = knobs[0];
    if (knob_caught[1]) reverb_params.damping    = knobs[1];
    if (knob_caught[2]) reverb_params.diffusion  = knobs[2] * 0.95f;
    if (knob_caught[5]) reverb_params.amount     = knobs[5];
  }

  // --- Apply all stored params to DSP objects (always) ---
  // Delay
  float delay_samples = 96.0f + delay_params.time * (kDelayMaxSamples - 97.0f);
  delay_line_l.SetDelay(delay_samples);
  delay_line_r.SetDelay(delay_samples);
  // Map tone 0-1 → OnePole frequency 0.001–0.497
  tone_filt_l.SetFrequency(0.001f + delay_params.tone * 0.496f);
  tone_filt_r.SetFrequency(0.001f + delay_params.tone * 0.496f);

  // Reverb
  reverb_l.set_time(reverb_params.time);
  reverb_r.set_time(reverb_params.time);
  reverb_l.set_lp(reverb_params.damping);
  reverb_r.set_lp(reverb_params.damping);
  reverb_l.set_diffusion(reverb_params.diffusion);
  reverb_r.set_diffusion(reverb_params.diffusion);
  reverb_l.set_amount(reverb_params.amount);
  reverb_r.set_amount(reverb_params.amount);
  reverb_l.set_input_gain(1.f);
  reverb_r.set_input_gain(1.0f);

  // --- Determine which effects are active ---
  bool delay_active  = (delay_mode  == MODE_ON || delay_mode  == MODE_EDIT);
  bool reverb_active = (reverb_mode == MODE_ON || reverb_mode == MODE_EDIT);

  // --- Process audio ---
  if (!bypass) {
    for (size_t i = 0; i < size; i++) {
      float l = in[0][i];
      float r = in[1][i];

      // --- Delay ---
      if (delay_active) {
        float del_l = delay_line_l.Read();
        float del_r = delay_line_r.Read();
        float fb_l = SoftClip(tone_filt_l.Process(del_l) * delay_params.feedback);
        float fb_r = SoftClip(tone_filt_r.Process(del_r) * delay_params.feedback);
        delay_line_l.Write(SoftClip(l + fb_l));
        delay_line_r.Write(SoftClip(r + fb_r));
        float mix = delay_params.mix;
        l = l * (1.0f - mix) + del_l * mix;
        r = r * (1.0f - mix) + del_r * mix;
      }

      out[0][i] = l;
      out[1][i] = r;
    }

    // --- Reverb (block-based) ---
    if (reverb_active) {
      clouds::FloatFrame frames_l[32];
      clouds::FloatFrame frames_r[32];
      for (size_t i = 0; i < size; i++) {
        frames_l[i].l = out[0][i];
        frames_l[i].r = 0.0f;
        frames_r[i].l = out[1][i];
        frames_r[i].r = 0.0f;
      }
      reverb_l.Process(frames_l, size);
      reverb_r.Process(frames_r, size);
      for (size_t i = 0; i < size; i++) {
        out[0][i] = frames_l[i].l;
        out[1][i] = frames_r[i].l;
      }
    }

    // --- Output stage: Abbey Road filter + soft clip ---
    for (size_t i = 0; i < size; i++) {
      out[0][i] = SoftClip(abbey_lpf_l.Process(abbey_hpf_l.Process(out[0][i])));
      out[1][i] = SoftClip(abbey_lpf_r.Process(abbey_hpf_r.Process(out[1][i])));
    }
  } else if (effect_tail) {
    // --- Tail ring-out: feed zeros through delay & reverb, mix with dry ---
    float peak = 0.0f;

    // Delay tail
    for (size_t i = 0; i < size; i++) {
      float del_l = delay_line_l.Read();
      float del_r = delay_line_r.Read();
      float fb_l = SoftClip(tone_filt_l.Process(del_l) * delay_params.feedback);
      float fb_r = SoftClip(tone_filt_r.Process(del_r) * delay_params.feedback);
      delay_line_l.Write(fb_l);  // no new input
      delay_line_r.Write(fb_r);
      out[0][i] = in[0][i] + del_l * delay_params.mix;
      out[1][i] = in[1][i] + del_r * delay_params.mix;
      float abs_l = del_l > 0.0f ? del_l : -del_l;
      float abs_r = del_r > 0.0f ? del_r : -del_r;
      if (abs_l > peak) peak = abs_l;
      if (abs_r > peak) peak = abs_r;
    }

    // Reverb tail
    clouds::FloatFrame frames_l[32];
    clouds::FloatFrame frames_r[32];
    for (size_t i = 0; i < size; i++) {
      frames_l[i].l = 0.0f;
      frames_l[i].r = 0.0f;
      frames_r[i].l = 0.0f;
      frames_r[i].r = 0.0f;
    }
    reverb_l.Process(frames_l, size);
    reverb_r.Process(frames_r, size);
    for (size_t i = 0; i < size; i++) {
      out[0][i] += frames_l[i].l;
      out[1][i] += frames_r[i].l;
      float abs_l = frames_l[i].l > 0.0f ? frames_l[i].l : -frames_l[i].l;
      float abs_r = frames_r[i].l > 0.0f ? frames_r[i].l : -frames_r[i].l;
      if (abs_l > peak) peak = abs_l;
      if (abs_r > peak) peak = abs_r;
    }

    // --- Output stage: Abbey Road filter + soft clip (on tails too) ---
    for (size_t i = 0; i < size; i++) {
      out[0][i] = SoftClip(abbey_lpf_l.Process(abbey_hpf_l.Process(out[0][i])));
      out[1][i] = SoftClip(abbey_lpf_r.Process(abbey_hpf_r.Process(out[1][i])));
    }

    if (peak < 1e-5f)
      effect_tail = false;
  } else {
    // Fully bypassed — dry pass through
    for (size_t i = 0; i < size; i++) {
      out[0][i] = in[0][i];
      out[1][i] = in[1][i];
    }
  }
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------
int main() {
  hw.Init();
  hw.SetAudioBlockSize(32);
  hw.SetAudioSampleRate(SaiHandle::Config::SampleRate::SAI_48KHZ);

  // Delay
  delay_line_l.Init();
  delay_line_r.Init();
  tone_filt_l.Init();
  tone_filt_r.Init();
  tone_filt_l.SetFilterMode(daisysp::OnePole::FILTER_MODE_LOW_PASS);
  tone_filt_r.SetFilterMode(daisysp::OnePole::FILTER_MODE_LOW_PASS);

  // Reverb
  reverb_l.Init(reverb_buffer_l);
  reverb_r.Init(reverb_buffer_r);

  // Abbey Road output filters
  abbey_hpf_l.Init(); abbey_hpf_r.Init();
  abbey_lpf_l.Init(); abbey_lpf_r.Init();
  abbey_hpf_l.SetFilterMode(daisysp::OnePole::FILTER_MODE_HIGH_PASS);
  abbey_hpf_r.SetFilterMode(daisysp::OnePole::FILTER_MODE_HIGH_PASS);
  abbey_hpf_l.SetFrequency(kAbbeyHpfFreq);
  abbey_hpf_r.SetFrequency(kAbbeyHpfFreq);
  abbey_lpf_l.SetFrequency(kAbbeyLpfFreq);
  abbey_lpf_r.SetFrequency(kAbbeyLpfFreq);

  // LEDs
  led_bypass.Init(hw.seed.GetPin(Hothouse::LED_2), false);
  led_edit.Init(hw.seed.GetPin(Hothouse::LED_1), false);

  hw.StartAdc();
  hw.StartAudio(AudioCallback);

  while (true) {
    hw.DelayMs(10);

    // LED 2: master bypass
    led_bypass.Set(bypass ? 0.0f : 1.0f);
    led_bypass.Update();

    // LED 1: edit mode indicator
    bool any_edit =
        (hw.GetToggleswitchPosition(Hothouse::TOGGLESWITCH_2) == Hothouse::TOGGLESWITCH_DOWN) ||
        (hw.GetToggleswitchPosition(Hothouse::TOGGLESWITCH_3) == Hothouse::TOGGLESWITCH_DOWN);
    led_edit.Set(any_edit ? 1.0f : 0.0f);
    led_edit.Update();

    hw.CheckResetToBootloader();
  }
  return 0;
}
