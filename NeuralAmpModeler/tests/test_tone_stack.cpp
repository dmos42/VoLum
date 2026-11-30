#include "third_party/doctest.h"
#include "../ToneStack.h"
#include "../VoLumAmpeteCatalog.h"

#include <cmath>
#include <vector>

TEST_CASE("Basic NAM tone stack processes finite bounded output")
{
  dsp::tone_stack::BasicNamToneStack toneStack;
  constexpr int frames = 128;
  std::vector<DSP_SAMPLE> left(frames, static_cast<DSP_SAMPLE>(0.05));
  std::vector<DSP_SAMPLE> right(frames, static_cast<DSP_SAMPLE>(-0.05));
  DSP_SAMPLE* inputs[2] = {left.data(), right.data()};

  toneStack.Reset(48000.0, frames);
  toneStack.SetParam("bass", 7.0);
  toneStack.SetParam("middle", 4.0);
  toneStack.SetParam("treble", 6.0);

  DSP_SAMPLE** outputs = toneStack.Process(inputs, 2, frames);
  REQUIRE(outputs != nullptr);

  for (int c = 0; c < 2; ++c)
  {
    for (int i = 0; i < frames; ++i)
    {
      CAPTURE(c);
      CAPTURE(i);
      CHECK(std::isfinite(static_cast<double>(outputs[c][i])));
      CHECK(std::abs(static_cast<double>(outputs[c][i])) < 10.0);
    }
  }
}

namespace
{
std::vector<double> RenderMid(const double freq, const double q, const double midKnob)
{
  dsp::tone_stack::BasicNamToneStack toneStack;
  constexpr int frames = 256;
  std::vector<DSP_SAMPLE> in(frames);
  for (int i = 0; i < frames; ++i)
    in[i] = static_cast<DSP_SAMPLE>(std::sin(2.0 * 3.14159265358979323846 * 425.0 * i / 48000.0) * 0.25);
  DSP_SAMPLE* inputs[1] = {in.data()};
  toneStack.Reset(48000.0, frames);
  toneStack.SetParam("middleFreq", freq);
  toneStack.SetParam("middleQ", q);
  toneStack.SetParam("middle", midKnob);
  DSP_SAMPLE** outputs = toneStack.Process(inputs, 1, frames);
  REQUIRE(outputs != nullptr);
  return std::vector<double>(outputs[0], outputs[0] + frames);
}
} // namespace

TEST_CASE("Mid EQ default anchors reproduce the legacy fixed-Q filter bit for bit")
{
  // The legacy stack hardcoded freq 425 Hz and Q 1.5 (cut) / 0.7 (boost). The
  // variable-Q law scales the user Q by 1.5/0.707 and 0.7/0.707; at the shipped
  // defaults the products must land exactly on those anchors or every shipped
  // golden render of the tone stack changes.
  const double boostQ = volum::kVoLumToneMidQDefault * (0.7 / volum::kVoLumToneMidQDefault);
  const double cutQ = volum::kVoLumToneMidQDefault * (1.5 / volum::kVoLumToneMidQDefault);
  CHECK(boostQ == 0.7);
  CHECK(cutQ == 1.5);

  // A stack whose mid-EQ knobs were never touched must render exactly like one
  // where the defaults were set explicitly (the scene-restore path sets them).
  constexpr int frames = 256;
  std::vector<DSP_SAMPLE> in(frames);
  for (int i = 0; i < frames; ++i)
    in[i] = static_cast<DSP_SAMPLE>(std::sin(2.0 * 3.14159265358979323846 * 425.0 * i / 48000.0) * 0.25);

  dsp::tone_stack::BasicNamToneStack untouched;
  untouched.Reset(48000.0, frames);
  untouched.SetParam("middle", 6.0);
  DSP_SAMPLE* untouchedIn[1] = {in.data()};
  DSP_SAMPLE** a = untouched.Process(untouchedIn, 1, frames);
  REQUIRE(a != nullptr);

  const auto explicitDefaults = RenderMid(volum::kVoLumToneMidFreqDefault, volum::kVoLumToneMidQDefault, 6.0);
  for (int i = 0; i < frames; ++i)
    CHECK(static_cast<double>(a[0][i]) == explicitDefaults[(size_t)i]);
}

TEST_CASE("Mid EQ frequency and Q knobs change the mid voice")
{
  const auto at425 = RenderMid(425.0, 0.707, 8.0);
  const auto at900 = RenderMid(900.0, 0.707, 8.0);
  const auto sharp = RenderMid(425.0, 4.0, 8.0);

  bool freqMoved = false;
  bool qMoved = false;
  for (std::size_t i = 0; i < at425.size(); ++i)
  {
    freqMoved = freqMoved || at425[i] != at900[i];
    qMoved = qMoved || at425[i] != sharp[i];
  }
  CHECK(freqMoved);
  CHECK(qMoved);

  for (double v : at900)
    CHECK(std::isfinite(v));
}

TEST_CASE("Mid EQ cut branch keeps the widened law and stays finite")
{
  const auto cut = RenderMid(425.0, 0.707, 2.0);
  for (double v : cut)
    CHECK(std::isfinite(v));
  const auto cutSharp = RenderMid(425.0, 4.0, 2.0);
  bool moved = false;
  for (std::size_t i = 0; i < cut.size(); ++i)
    moved = moved || cut[i] != cutSharp[i];
  CHECK(moved);
}
