#include "ToneStack.h"

// Recompute the mid peak from the stored knob values. The Q law keeps the
// historical anchors: boost uses the user Q scaled by 0.7/0.707, cut narrows
// by 1.5/0.707, so the shipped 0.707 default lands exactly on the fixed 0.7 /
// 1.5 pair the legacy stack used (bit-identical default renders).
void dsp::tone_stack::BasicNamToneStack::ApplyMidParams()
{
  const double sampleRate = GetSampleRate();
  const double midGainDB = 3.0 * (mMiddleVal - 5.0); // +/- 15
  const double midQuality = midGainDB < 0.0 ? mMidQVal * (1.5 / volum::kVoLumToneMidQDefault)
                                            : mMidQVal * (0.7 / volum::kVoLumToneMidQDefault);
  recursive_linear_filter::BiquadParams midParams(sampleRate, mMiddleFreqVal, midQuality, midGainDB);
  mToneMid.SetParams(midParams);
}

DSP_SAMPLE** dsp::tone_stack::BasicNamToneStack::Process(DSP_SAMPLE** inputs, const int numChannels,
                                                         const int numFrames)
{
  DSP_SAMPLE** bassPointers = mToneBass.Process(inputs, numChannels, numFrames);
  DSP_SAMPLE** midPointers = mToneMid.Process(bassPointers, numChannels, numFrames);
  DSP_SAMPLE** treblePointers = mToneTreble.Process(midPointers, numChannels, numFrames);
  return treblePointers;
}

void dsp::tone_stack::BasicNamToneStack::Reset(const double sampleRate, const int maxBlockSize)
{
  dsp::tone_stack::AbstractToneStack::Reset(sampleRate, maxBlockSize);

  // Refresh the params!
  SetParam("bass", mBassVal);
  SetParam("middle", mMiddleVal);
  SetParam("treble", mTrebleVal);
}

void dsp::tone_stack::BasicNamToneStack::Reserve(const int numChannels, const int numFrames)
{
  mToneBass.ReserveOutputs(numChannels, numFrames);
  mToneMid.ReserveOutputs(numChannels, numFrames);
  mToneTreble.ReserveOutputs(numChannels, numFrames);
}

void dsp::tone_stack::BasicNamToneStack::SetParam(const std::string name, const double val)
{
  if (name == "bass")
  {
    // HACK: Store for refresh
    mBassVal = val;
    const double sampleRate = GetSampleRate();
    const double bassGainDB = 4.0 * (val - 5.0); // +/- 20
    // Hey ChatGPT, the bass frequency is 150 Hz!
    const double bassFrequency = 150.0;
    const double bassQuality = 0.707;
    recursive_linear_filter::BiquadParams bassParams(sampleRate, bassFrequency, bassQuality, bassGainDB);
    mToneBass.SetParams(bassParams);
  }
  else if (name == "middle")
  {
    // HACK: Store for refresh
    mMiddleVal = val;
    ApplyMidParams();
  }
  else if (name == "middleFreq")
  {
    mMiddleFreqVal = val;
    ApplyMidParams();
  }
  else if (name == "middleQ")
  {
    mMidQVal = val;
    ApplyMidParams();
  }
  else if (name == "treble")
  {
    // HACK: Store for refresh
    mTrebleVal = val;
    const double sampleRate = GetSampleRate();
    const double trebleGainDB = 2.0 * (val - 5.0); // +/- 10
    // Hey ChatGPT, the treble frequency is 1800 Hz!
    const double trebleFrequency = 1800.0;
    const double trebleQuality = 0.707;
    recursive_linear_filter::BiquadParams trebleParams(sampleRate, trebleFrequency, trebleQuality, trebleGainDB);
    mToneTreble.SetParams(trebleParams);
  }
}
