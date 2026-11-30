#pragma once

// VoLum MIDI Learn: bind incoming MIDI CCs (0-119) onto continuous plugin
// parameters. Like VoLumMidi.h this header deliberately knows nothing about
// the content store, filesystem, or UI so ProcessMidiMsg can stay a bounded
// RT path.
//
// The one-to-one rule ("one CC maps to at most one parameter, one parameter to
// at most one CC") is what makes the map a fixed pair of tables instead of a
// growing list: the RT reader asks "which parameter does this CC move" with a
// single byte-sized atomic load, and the learn UI asks the reverse with the
// same cost. Bindings are written only on the main thread (learn UI, settings
// restore); the audio thread only reads, so the atomics exist to make every
// read a torn-read-free single byte, not to synchronise writers.
//
// The Sound-recall CC (VoLumMidi.h) is never bindable and never learned: it
// already means "recall the Sound in slot n" on the same wire. A binding whose
// CC collides with the recall CC after a recall-CC change simply lies dormant
// until the recall CC moves elsewhere (ProcessMidiMsg skips the recall CC
// before looking at the learn map).

#include "VoLumMidi.h"
#include "VoLumParams.h"

#include <array>
#include <atomic>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#if __has_include(<nlohmann/json.hpp>)
  #include <nlohmann/json.hpp>
#elif __has_include(<json.hpp>)
  #include <json.hpp>
#else
  #error "nlohmann json header not found (expected iPlug Dependencies/Extras layout)"
#endif

namespace volum
{

// CC 0-119; 120-127 are channel-mode messages and hosts consume them, exactly
// as for the Sound-recall CC.
inline constexpr int kMidiLearnCcCount = 120;

// A CC sweep is only meaningful on a continuous knob. Switches, mode pickers,
// steppers and capture/amp selectors are deliberately refused: sweeping
// "DelayMode" across Digital/Analog/Reverse while a host writes the value back
// is a fight, and a wrongly-learned selector is a one-way trip for a standalone
// player with no host undo.
inline bool VoLumParamIsMidiLearnable(int paramIdx)
{
  switch (paramIdx)
  {
    // MAIN lane: input / gate / tone (incl. the #42 variable mid EQ) / output.
    case kInputLevel:
    case kNoiseGateThreshold:
    case kToneBass:
    case kToneMid:
    case kToneMidFreq:
    case kToneMidQ:
    case kToneTreble:
    case kOutputLevel:
    // POST Delay.
    case kDelayTime:
    case kDelayFeedback:
    case kDelayMix:
    case kDelayTone:
    case kDelayAge:
    // POST Reverb.
    case kReverbMix:
    case kReverbDecay:
    case kReverbTone:
    case kReverbPreDelay:
    case kReverbShimmer:
    // POST Tremolo.
    case kTremoloRate:
    case kTremoloDepth:
    case kTremoloShape:
    case kTremoloMix:
    case kTremoloCrossover:
    // POST Chorus (all seven voices share these five knobs).
    case kChorusRate:
    case kChorusDepth:
    case kChorusTone:
    case kChorusWidth:
    case kChorusMix:
    // PRE compressor.
    case kPreCompAmount:
    case kPreCompRatio:
    case kPreCompAttack:
    case kPreCompRelease:
    case kPreCompMix:
    case kPreCompLevel:
    // PRE Pitch (Semitones rides like a whammy; the character/mode pickers stay out).
    case kPrePitchSemitones:
    case kPrePitchMix:
    case kPrePitchOctDown:
    case kPrePitchOctUp:
    case kPrePitchDry:
    case kPrePitchLevel:
    // PRE NAM captures (the capture selector itself is a stepper, not a knob).
    case kPreNam1Gain:
    case kPreNam1Bass:
    case kPreNam1Mid:
    case kPreNam1MidFreq:
    case kPreNam1Treble:
    case kPreNam1Level:
    case kPreNam2Gain:
    case kPreNam2Bass:
    case kPreNam2Mid:
    case kPreNam2MidFreq:
    case kPreNam2Treble:
    case kPreNam2Level:
    // SUPPORT lane + dual-amp pans.
    case kMainAmpPan:
    case kSupportAmpPan:
    case kSupportInputLevel:
    case kSupportNoiseGateThreshold:
    case kSupportToneBass:
    case kSupportToneMid:
    case kSupportToneMidFreq:
    case kSupportToneMidQ:
    case kSupportToneTreble:
    case kSupportOutputLevel:
      return true;
    default:
      return false;
  }
}

// The fixed CC->parameter table. Both directions are maintained together by
// Bind/Unbind so neither reader can ever observe a half-binding: a CC either
// resolves to a parameter that also points back at it, or to nothing.
class MidiLearnMap
{
public:
  MidiLearnMap()
  {
    for (auto& entry : mCcToParam)
      entry.store(kUnbound, std::memory_order_relaxed);
    for (auto& entry : mParamToCc)
      entry.store(kUnbound, std::memory_order_relaxed);
  }

  MidiLearnMap(const MidiLearnMap&) = delete;
  MidiLearnMap& operator=(const MidiLearnMap&) = delete;

  // Binds cc -> param. Refuses (leaving the table untouched) when either side
  // is out of range, the parameter is not learnable, the CC is taken, or the
  // parameter is already bound — re-learning a parameter must UnbindParam (or
  // go through the plugin's arm path, which clears it first) so a stray
  // "bind over" can never silently orphan the CC side of the old pair.
  bool Bind(int cc, int paramIdx)
  {
    if (cc < 0 || cc >= kMidiLearnCcCount || paramIdx < 0 || paramIdx >= kNumParams)
      return false;
    if (!VoLumParamIsMidiLearnable(paramIdx))
      return false;
    if (mCcToParam[cc].load(std::memory_order_relaxed) != kUnbound)
      return false;
    if (mParamToCc[paramIdx].load(std::memory_order_relaxed) != kUnbound)
      return false;
    mCcToParam[cc].store(static_cast<signed char>(paramIdx), std::memory_order_relaxed);
    mParamToCc[paramIdx].store(static_cast<signed char>(cc), std::memory_order_relaxed);
    return true;
  }

  void UnbindCc(int cc)
  {
    if (cc < 0 || cc >= kMidiLearnCcCount)
      return;
    const int paramIdx = mCcToParam[cc].exchange(kUnbound, std::memory_order_relaxed);
    if (paramIdx >= 0)
      mParamToCc[paramIdx].store(kUnbound, std::memory_order_relaxed);
  }

  void UnbindParam(int paramIdx)
  {
    if (paramIdx < 0 || paramIdx >= kNumParams)
      return;
    const int cc = mParamToCc[paramIdx].exchange(kUnbound, std::memory_order_relaxed);
    if (cc >= 0)
      mCcToParam[cc].store(kUnbound, std::memory_order_relaxed);
  }

  void Clear()
  {
    for (auto& entry : mCcToParam)
      entry.store(kUnbound, std::memory_order_relaxed);
    for (auto& entry : mParamToCc)
      entry.store(kUnbound, std::memory_order_relaxed);
  }

  int ParamForCc(int cc) const
  {
    if (cc < 0 || cc >= kMidiLearnCcCount)
      return -1;
    return mCcToParam[cc].load(std::memory_order_relaxed);
  }

  int CcForParam(int paramIdx) const
  {
    if (paramIdx < 0 || paramIdx >= kNumParams)
      return -1;
    return mParamToCc[paramIdx].load(std::memory_order_relaxed);
  }

  // (cc, param) pairs ordered by CC, so a persisted map is byte-stable across
  // save/load cycles and diffs stay readable.
  std::vector<std::pair<int, int>> Entries() const
  {
    std::vector<std::pair<int, int>> entries;
    for (int cc = 0; cc < kMidiLearnCcCount; ++cc)
    {
      const int paramIdx = mCcToParam[cc].load(std::memory_order_relaxed);
      if (paramIdx >= 0)
        entries.emplace_back(cc, paramIdx);
    }
    return entries;
  }

  bool Empty() const { return Entries().empty(); }

private:
  static constexpr signed char kUnbound = -1;
  static_assert(kNumParams <= 127, "MIDI-learn param indices travel in one signed byte");

  std::array<std::atomic<signed char>, kMidiLearnCcCount> mCcToParam{};
  std::array<std::atomic<signed char>, kNumParams> mParamToCc{};
};

// Knob -> plugin handoff for the right-click learn menu, wired at layout-build
// time. Three functions instead of a plugin pointer so knob classes stay free
// of the plugin type; the plugin serves one identical set to every knob.
struct VoLumKnobMidiLearnFns
{
  std::function<void(int)> arm;
  std::function<bool(int)> clear;
  std::function<int(int)> ccForParam;
};

// Channel-filtered CC decode, mirroring DecodeMidiSoundRecall: only Control
// Change messages on the saved channel (0 = Omni, 1..16) decode, and only CCs
// 0-119 (120-127 are channel-mode and never reach the plugin whole anyway).
// Program Change and the recall CC are the Sound-recall path's business and are
// simply not learnable here.
inline std::optional<int> DecodeMidiLearnCc(const iplug::IMidiMsg& msg, int savedChannel)
{
  if (savedChannel < kMidiOmniChannel || savedChannel > kMidiChannelCount)
    return std::nullopt;
  if (savedChannel != kMidiOmniChannel && msg.Channel() != savedChannel - 1)
    return std::nullopt;
  if (msg.StatusMsg() != iplug::IMidiMsg::kControlChange)
    return std::nullopt;
  const int cc = static_cast<int>(msg.ControlChangeIdx());
  if (cc < kMidiRecallCcMin || cc > kMidiRecallCcMax)
    return std::nullopt;
  return cc;
}

// Persisted shape: an array of {cc, param} objects under the "learn" id-tail
// key / the standalone "midiLearn" machine-settings key. The reader is
// tolerant like every id-tail reader: a non-array, a malformed entry, an
// out-of-range value, or a conflicting pair is skipped, never thrown.
inline nlohmann::json MidiLearnEntriesToJson(const std::vector<std::pair<int, int>>& entries)
{
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& [cc, paramIdx] : entries)
    arr.push_back({{"cc", cc}, {"param", paramIdx}});
  return arr;
}

inline nlohmann::json MidiLearnToJson(const MidiLearnMap& map)
{
  return MidiLearnEntriesToJson(map.Entries());
}

// Tolerant read: a non-array yields an empty vector; a malformed, out-of-range,
// or conflicting entry is dropped. Conflicts are resolved per pair against the
// already-accepted ones, so a duplicated CC loads as its first occurrence.
inline std::vector<std::pair<int, int>> MidiLearnEntriesFromJson(const nlohmann::json& j)
{
  std::vector<std::pair<int, int>> entries;
  if (!j.is_array())
    return entries;
  for (const auto& entry : j)
  {
    if (!entry.is_object())
      continue;
    const auto ccIt = entry.find("cc");
    const auto paramIt = entry.find("param");
    if (ccIt == entry.end() || paramIt == entry.end())
      continue;
    if (!ccIt->is_number_integer() || !paramIt->is_number_integer())
      continue;
    const int cc = ccIt->get<int>();
    const int paramIdx = paramIt->get<int>();
    if (cc < 0 || cc >= kMidiLearnCcCount || paramIdx < 0 || paramIdx >= kNumParams)
      continue;
    if (!VoLumParamIsMidiLearnable(paramIdx))
      continue;
    // One-to-one, enforced here too so a hand-edited or duplicated array
    // cannot smuggle a second role for a CC or parameter the earlier entries
    // already claimed.
    bool conflict = false;
    for (const auto& [usedCc, usedParam] : entries)
    {
      if (usedCc == cc || usedParam == paramIdx)
      {
        conflict = true;
        break;
      }
    }
    if (conflict)
      continue;
    entries.emplace_back(cc, paramIdx);
  }
  return entries;
}

// Fills `map` from `j`, replacing whatever it held. Bind's refusal rules make
// a partially-garbage array load as "the pairs that made sense" instead of a
// half-cleared table.
inline void MidiLearnFromJson(const nlohmann::json& j, MidiLearnMap& map)
{
  map.Clear();
  for (const auto& [cc, paramIdx] : MidiLearnEntriesFromJson(j))
    map.Bind(cc, paramIdx);
}

} // namespace volum
