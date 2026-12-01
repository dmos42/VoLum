#pragma once

#include <string>
#include "../AudioDSPTools/dsp/dsp.h"
#include "../AudioDSPTools/dsp/RecursiveLinearFilter.h"
#include "VoLumAmpeteCatalog.h"

namespace dsp
{
namespace tone_stack
{
class AbstractToneStack
{
public:
  AbstractToneStack() = default;
  virtual ~AbstractToneStack() = default;
  // Compute in the real-time loop
  virtual DSP_SAMPLE** Process(DSP_SAMPLE** inputs, const int numChannels, const int numFrames) = 0;
  // Any preparation. Call from Reset() in the plugin
  virtual void Reset(const double sampleRate, const int maxBlockSize)
  {
    mSampleRate = sampleRate;
    mMaxBlockSize = maxBlockSize;
  };
  // VoLum: size every output buffer for numFrames up front (off the audio thread), so Process()
  // calls up to that size never allocate. numChannels must be the count Process() will use.
  virtual void Reserve(const int /*numChannels*/, const int /*numFrames*/) {}
  // Set the various parameters of your tone stack by name.
  // Call this during OnParamChange()
  virtual void SetParam(const std::string name, const double val) = 0;

protected:
  double GetSampleRate() const { return mSampleRate; };
  double mSampleRate = 0.0;
  int mMaxBlockSize = 0;
};

class BasicNamToneStack : public AbstractToneStack
{
public:
  BasicNamToneStack()
  {
    SetParam("bass", 5.0);
    SetParam("middle", 5.0);
    SetParam("treble", 5.0);
  };
  ~BasicNamToneStack() = default;

  DSP_SAMPLE** Process(DSP_SAMPLE** inputs, const int numChannels, const int numFrames) override;
  void Reset(const double sampleRate, const int maxBlockSize) override;
  void Reserve(const int numChannels, const int numFrames) override;
  // :param val: Assumed to be between 0 and 10, 5 is "noon"
  void SetParam(const std::string name, const double val) override;

protected:
  void ApplyMidParams();

  recursive_linear_filter::LowShelf mToneBass;
  recursive_linear_filter::Peaking mToneMid;
  recursive_linear_filter::HighShelf mToneTreble;

  // The knob values live beside the filters so Reset() can rebuild the
  // coefficients without the plugin re-sending every parameter.
  double mBassVal = 5.0;
  double mMiddleVal = 5.0;
  double mTrebleVal = 5.0;
  // VoLum: variable-Q mid voice. The Q knob is the boost-law anchor; cut
  // narrows by the legacy 1.5/0.7 ratio so the shipped defaults reproduce the
  // historical fixed-Q filter bit for bit.
  double mMiddleFreqVal = volum::kVoLumToneMidFreqDefault;
  double mMidQVal = volum::kVoLumToneMidQDefault;
};
}; // namespace tone_stack
}; // namespace dsp
