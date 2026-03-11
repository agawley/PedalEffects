// PedalEffects for Hothouse DIY DSP Platform
// Copyright (C) 2024 Your Name <your@email>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.
//
// Clouds-based plate reverb using Mutable Instruments' Dattorro topology.
// DSP engine from pichenettes/eurorack (MIT license).

#include "daisysp.h"
#include "hothouse.h"
#include "clouds/dsp/frame.h"
#include "clouds/dsp/fx/reverb.h"

using clevelandmusicco::Hothouse;
using daisy::AudioHandle;
using daisy::Led;
using daisy::Parameter;
using daisy::SaiHandle;

Hothouse hw;
clouds::Reverb reverb;
uint16_t reverb_buffer[16384];

Parameter p_time, p_damping, p_diffusion, p_amount, p_input_gain;

Led led_bypass;
bool bypass = true;
bool effect_tail = false;

void AudioCallback(AudioHandle::InputBuffer in, AudioHandle::OutputBuffer out,
                   size_t size) {
  hw.ProcessAllControls();

  if (hw.switches[Hothouse::FOOTSWITCH_2].RisingEdge()) {
    bypass = !bypass;
    if (bypass)
      effect_tail = true;
  }
  // Update reverb parameters from knobs
  reverb.set_time(p_time.Process());
  reverb.set_lp(p_damping.Process());
  reverb.set_diffusion(p_diffusion.Process());
  reverb.set_amount(p_amount.Process());
  reverb.set_input_gain(p_input_gain.Process());

  clouds::FloatFrame frames[32];

  if (!bypass) {
    // Effect active — feed input into reverb
    for (size_t i = 0; i < size; i++)
      frames[i].l = frames[i].r = in[0][i];
    reverb.Process(frames, size);
    for (size_t i = 0; i < size; i++) {
      out[0][i] = frames[i].l;
      out[1][i] = frames[i].r;
    }
  } else if (effect_tail) {
    // Tail mode — no new input, let reverb ring out mixed with dry
    for (size_t i = 0; i < size; i++)
      frames[i].l = frames[i].r = 0.0f;
    reverb.Process(frames, size);
    float peak = 0.0f;
    for (size_t i = 0; i < size; i++) {
      float abs_l = frames[i].l > 0.0f ? frames[i].l : -frames[i].l;
      float abs_r = frames[i].r > 0.0f ? frames[i].r : -frames[i].r;
      if (abs_l > peak) peak = abs_l;
      if (abs_r > peak) peak = abs_r;
      out[0][i] = in[0][i] + frames[i].l;
      out[1][i] = in[0][i] + frames[i].r;
    }
    if (peak < 1e-5f)
      effect_tail = false;
  } else {
    // Fully bypassed — dry pass through
    for (size_t i = 0; i < size; i++)
      out[0][i] = out[1][i] = in[0][i];
  }
}

int main() {
  hw.Init();
  hw.SetAudioBlockSize(32);
  hw.SetAudioSampleRate(SaiHandle::Config::SampleRate::SAI_48KHZ);

  reverb.Init(reverb_buffer);

  p_time.Init(hw.knobs[Hothouse::KNOB_1], 0.0f, 1.0f, Parameter::LINEAR);
  p_damping.Init(hw.knobs[Hothouse::KNOB_2], 0.0f, 1.0f, Parameter::LINEAR);
  p_diffusion.Init(hw.knobs[Hothouse::KNOB_3], 0.0f, 0.95f, Parameter::LINEAR);
  p_amount.Init(hw.knobs[Hothouse::KNOB_4], 0.0f, 1.0f, Parameter::LINEAR);
  p_input_gain.Init(hw.knobs[Hothouse::KNOB_5], 0.0f, 0.5f, Parameter::LINEAR);

  led_bypass.Init(hw.seed.GetPin(Hothouse::LED_2), false);

  hw.StartAdc();
  hw.StartAudio(AudioCallback);

  while (true) {
    hw.DelayMs(10);
    led_bypass.Set(bypass ? 0.0f : 1.0f);
    led_bypass.Update();
    hw.CheckResetToBootloader();
  }
  return 0;
}
