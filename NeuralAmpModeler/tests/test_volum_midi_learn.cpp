#include "third_party/doctest.h"

#include "../VoLumChunkIdTail.h"
#include "../VoLumMidiLearn.h"

#include <string>

TEST_CASE("MidiLearnMap: bind, unbind, and the one-to-one rule")
{
  volum::MidiLearnMap map;

  CHECK(map.Empty());
  CHECK(map.ParamForCc(7) == -1);
  CHECK(map.CcForParam(kOutputLevel) == -1);

  SUBCASE("a clean bind is visible from both directions")
  {
    CHECK(map.Bind(7, kOutputLevel));
    CHECK(map.ParamForCc(7) == kOutputLevel);
    CHECK(map.CcForParam(kOutputLevel) == 7);
    CHECK_FALSE(map.Empty());
    const auto entries = map.Entries();
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].first == 7);
    CHECK(entries[0].second == kOutputLevel);
  }

  SUBCASE("one CC carries one parameter")
  {
    CHECK(map.Bind(7, kOutputLevel));
    CHECK_FALSE(map.Bind(7, kInputLevel));
    CHECK(map.ParamForCc(7) == kOutputLevel);
    CHECK(map.CcForParam(kInputLevel) == -1);
  }

  SUBCASE("one parameter is carried by one CC")
  {
    CHECK(map.Bind(7, kOutputLevel));
    CHECK_FALSE(map.Bind(8, kOutputLevel));
    CHECK(map.CcForParam(kOutputLevel) == 7);
    CHECK(map.ParamForCc(8) == -1);
  }

  SUBCASE("unbind clears both directions, not just the queried one")
  {
    CHECK(map.Bind(7, kOutputLevel));
    map.UnbindCc(7);
    CHECK(map.ParamForCc(7) == -1);
    CHECK(map.CcForParam(kOutputLevel) == -1);
    // The freed pair can be re-bound.
    CHECK(map.Bind(7, kOutputLevel));
  }

  SUBCASE("out-of-range and non-learnable binds are refused untouched")
  {
    CHECK_FALSE(map.Bind(-1, kOutputLevel));
    CHECK_FALSE(map.Bind(volum::kMidiLearnCcCount, kOutputLevel));
    CHECK_FALSE(map.Bind(7, -1));
    CHECK_FALSE(map.Bind(7, kNumParams));
    // Switches and pickers are not knobs; a CC sweep over them is a fight.
    CHECK_FALSE(map.Bind(7, kDelayActive));
    CHECK_FALSE(map.Bind(7, kDelayMode));
    CHECK_FALSE(map.Bind(7, kChorusMode));
    CHECK_FALSE(map.Bind(7, kPreNam1Capture));
    CHECK_FALSE(map.Bind(7, kSupportAmpIdx));
    CHECK(map.Empty());
  }

  SUBCASE("UnbindParam and Clear reset every direction")
  {
    CHECK(map.Bind(7, kOutputLevel));
    CHECK(map.Bind(9, kInputLevel));
    map.UnbindParam(kOutputLevel);
    CHECK(map.ParamForCc(7) == -1);
    CHECK(map.CcForParam(kInputLevel) == 9);
    map.Clear();
    CHECK(map.Empty());
  }

  SUBCASE("entries come out ordered by CC regardless of bind order")
  {
    CHECK(map.Bind(40, kToneMid));
    CHECK(map.Bind(7, kOutputLevel));
    CHECK(map.Bind(100, kChorusMix));
    const auto entries = map.Entries();
    REQUIRE(entries.size() == 3);
    CHECK(entries[0].first == 7);
    CHECK(entries[1].first == 40);
    CHECK(entries[2].first == 100);
  }
}

TEST_CASE("DecodeMidiLearnCc: same channel filter as Sound recall, CC only")
{
  iplug::IMidiMsg msg;

  SUBCASE("control change inside 0-119 decodes")
  {
    msg.MakeControlChangeMsg(static_cast<iplug::IMidiMsg::EControlChangeMsg>(7), 0.5, 0);
    CHECK(volum::DecodeMidiLearnCc(msg, volum::kMidiOmniChannel) == std::optional<int>(7));
    msg.MakeControlChangeMsg(static_cast<iplug::IMidiMsg::EControlChangeMsg>(119), 1.0, 0);
    CHECK(volum::DecodeMidiLearnCc(msg, volum::kMidiOmniChannel) == std::optional<int>(119));
  }

  SUBCASE("channel-mode band never decodes")
  {
    msg.MakeControlChangeMsg(static_cast<iplug::IMidiMsg::EControlChangeMsg>(120), 0.0, 0);
    CHECK_FALSE(volum::DecodeMidiLearnCc(msg, volum::kMidiOmniChannel).has_value());
    msg.MakeControlChangeMsg(iplug::IMidiMsg::kAllNotesOff, 0.0, 0);
    CHECK_FALSE(volum::DecodeMidiLearnCc(msg, volum::kMidiOmniChannel).has_value());
  }

  SUBCASE("saved channel filters like DecodeMidiSoundRecall")
  {
    msg.MakeControlChangeMsg(static_cast<iplug::IMidiMsg::EControlChangeMsg>(7), 0.5, 2); // channel index 2 = saved channel 3
    CHECK(volum::DecodeMidiLearnCc(msg, 3) == std::optional<int>(7));
    CHECK_FALSE(volum::DecodeMidiLearnCc(msg, 4).has_value());
    CHECK(volum::DecodeMidiLearnCc(msg, volum::kMidiOmniChannel) == std::optional<int>(7));
  }

  SUBCASE("program change and notes are the Sound-recall path's business")
  {
    msg.MakeProgramChange(5, 0);
    CHECK_FALSE(volum::DecodeMidiLearnCc(msg, volum::kMidiOmniChannel).has_value());
    msg.MakeNoteOnMsg(60, 100, 0, 0);
    CHECK_FALSE(volum::DecodeMidiLearnCc(msg, volum::kMidiOmniChannel).has_value());
  }

  SUBCASE("an out-of-range saved channel decodes nothing, like Sound recall")
  {
    msg.MakeControlChangeMsg(static_cast<iplug::IMidiMsg::EControlChangeMsg>(7), 0.5, 0);
    CHECK_FALSE(volum::DecodeMidiLearnCc(msg, -1).has_value());
    CHECK_FALSE(volum::DecodeMidiLearnCc(msg, volum::kMidiChannelCount + 1).has_value());
  }
}

TEST_CASE("MIDI learn JSON: round-trip and tolerant reads")
{
  volum::MidiLearnMap map;
  CHECK(map.Bind(7, kOutputLevel));
  CHECK(map.Bind(40, kToneMid));

  const nlohmann::json j = volum::MidiLearnToJson(map);
  REQUIRE(j.is_array());
  CHECK(j.size() == 2);

  volum::MidiLearnMap restored;
  volum::MidiLearnFromJson(j, restored);
  CHECK(restored.ParamForCc(7) == kOutputLevel);
  CHECK(restored.ParamForCc(40) == kToneMid);
  CHECK(restored.CcForParam(kOutputLevel) == 7);
  CHECK(restored.Entries() == map.Entries());

  SUBCASE("a fresh map replaces whatever it held")
  {
    restored.Bind(9, kInputLevel);
    volum::MidiLearnFromJson(j, restored);
    CHECK_FALSE(restored.CcForParam(kInputLevel) >= 0);
    CHECK(restored.Entries() == map.Entries());
  }

  SUBCASE("non-array clears and leaves nothing")
  {
    volum::MidiLearnMap m;
    CHECK(m.Bind(7, kOutputLevel));
    volum::MidiLearnFromJson(nlohmann::json::object(), m);
    CHECK(m.Empty());
  }

  SUBCASE("malformed entries are skipped, sensible ones load")
  {
    nlohmann::json messy = nlohmann::json::array();
    messy.push_back(nlohmann::json::array({7, 5})); // not an object
    messy.push_back({{"cc", 8}});                   // missing param
    messy.push_back({{"param", kToneBass}});        // missing cc
    messy.push_back({{"cc", "seven"}, {"param", kToneBass}});
    messy.push_back({{"cc", -1}, {"param", kToneBass}});     // out of range
    messy.push_back({{"cc", 120}, {"param", kToneBass}});    // channel-mode band
    messy.push_back({{"cc", 12}, {"param", kDelayActive}});  // not learnable
    messy.push_back({{"cc", 15}, {"param", kToneBass}});
    messy.push_back({{"cc", 15}, {"param", kToneTreble}}); // duplicate CC
    messy.push_back({{"cc", 16}, {"param", kToneBass}});   // duplicate param
    volum::MidiLearnMap m;
    volum::MidiLearnFromJson(messy, m);
    const auto entries = m.Entries();
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].first == 15);
    CHECK(entries[0].second == kToneBass);
  }
}

TEST_CASE("MIDI learn learnability: continuous knobs only, every lane covered")
{
  // Switches, pickers, steppers, selectors and calibration stay out.
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kNoiseGateActive));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kEQActive));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kOutputMode));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kDelayMode));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kReverbMode));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kReverbSubMode));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kTremoloMode));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kTremoloSync));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kTremoloDivision));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kChorusActive));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kChorusMode));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kPreNam1Capture));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kPreNam2Capture));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kVoLumAmpeteRig));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kDualAmpActive));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kDualAmpRoute));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kSupportAmpIdx));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kSupportSpeakerIdx));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kSupportChannelIdx));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kCalibrateInput));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kInputCalibrationLevel));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(-1));
  CHECK_FALSE(volum::VoLumParamIsMidiLearnable(kNumParams));

  // Every knob row a player sees is reachable.
  CHECK(volum::VoLumParamIsMidiLearnable(kInputLevel));
  CHECK(volum::VoLumParamIsMidiLearnable(kNoiseGateThreshold));
  CHECK(volum::VoLumParamIsMidiLearnable(kToneBass));
  CHECK(volum::VoLumParamIsMidiLearnable(kToneMid));
  CHECK(volum::VoLumParamIsMidiLearnable(kToneMidFreq));
  CHECK(volum::VoLumParamIsMidiLearnable(kToneMidQ));
  CHECK(volum::VoLumParamIsMidiLearnable(kToneTreble));
  CHECK(volum::VoLumParamIsMidiLearnable(kOutputLevel));
  CHECK(volum::VoLumParamIsMidiLearnable(kDelayTime));
  CHECK(volum::VoLumParamIsMidiLearnable(kDelayFeedback));
  CHECK(volum::VoLumParamIsMidiLearnable(kDelayMix));
  CHECK(volum::VoLumParamIsMidiLearnable(kDelayTone));
  CHECK(volum::VoLumParamIsMidiLearnable(kDelayAge));
  CHECK(volum::VoLumParamIsMidiLearnable(kReverbMix));
  CHECK(volum::VoLumParamIsMidiLearnable(kReverbDecay));
  CHECK(volum::VoLumParamIsMidiLearnable(kReverbTone));
  CHECK(volum::VoLumParamIsMidiLearnable(kReverbPreDelay));
  CHECK(volum::VoLumParamIsMidiLearnable(kReverbShimmer));
  CHECK(volum::VoLumParamIsMidiLearnable(kTremoloRate));
  CHECK(volum::VoLumParamIsMidiLearnable(kTremoloDepth));
  CHECK(volum::VoLumParamIsMidiLearnable(kTremoloShape));
  CHECK(volum::VoLumParamIsMidiLearnable(kTremoloMix));
  CHECK(volum::VoLumParamIsMidiLearnable(kTremoloCrossover));
  CHECK(volum::VoLumParamIsMidiLearnable(kChorusRate));
  CHECK(volum::VoLumParamIsMidiLearnable(kChorusDepth));
  CHECK(volum::VoLumParamIsMidiLearnable(kChorusTone));
  CHECK(volum::VoLumParamIsMidiLearnable(kChorusWidth));
  CHECK(volum::VoLumParamIsMidiLearnable(kChorusMix));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreCompAmount));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreCompRatio));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreCompAttack));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreCompRelease));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreCompMix));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreCompLevel));
  CHECK(volum::VoLumParamIsMidiLearnable(kPrePitchSemitones));
  CHECK(volum::VoLumParamIsMidiLearnable(kPrePitchMix));
  CHECK(volum::VoLumParamIsMidiLearnable(kPrePitchOctDown));
  CHECK(volum::VoLumParamIsMidiLearnable(kPrePitchOctUp));
  CHECK(volum::VoLumParamIsMidiLearnable(kPrePitchDry));
  CHECK(volum::VoLumParamIsMidiLearnable(kPrePitchLevel));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam1Gain));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam1Bass));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam1Mid));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam1MidFreq));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam1Treble));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam1Level));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam2Gain));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam2Bass));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam2Mid));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam2MidFreq));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam2Treble));
  CHECK(volum::VoLumParamIsMidiLearnable(kPreNam2Level));
  CHECK(volum::VoLumParamIsMidiLearnable(kMainAmpPan));
  CHECK(volum::VoLumParamIsMidiLearnable(kSupportAmpPan));
  CHECK(volum::VoLumParamIsMidiLearnable(kSupportInputLevel));
  CHECK(volum::VoLumParamIsMidiLearnable(kSupportNoiseGateThreshold));
  CHECK(volum::VoLumParamIsMidiLearnable(kSupportToneBass));
  CHECK(volum::VoLumParamIsMidiLearnable(kSupportToneMid));
  CHECK(volum::VoLumParamIsMidiLearnable(kSupportToneMidFreq));
  CHECK(volum::VoLumParamIsMidiLearnable(kSupportToneMidQ));
  CHECK(volum::VoLumParamIsMidiLearnable(kSupportToneTreble));
  CHECK(volum::VoLumParamIsMidiLearnable(kSupportOutputLevel));
}

TEST_CASE("MIDI learn id tail: bindings travel in the 'learn' key")
{
  volum::ChunkIdTail t;
  t.midiLearn = {{7, kOutputLevel}, {40, kToneMid}};

  const nlohmann::json j = volum::IdTailToJson(t);
  REQUIRE(j.contains("learn"));
  REQUIRE(j["learn"].is_array());
  CHECK(j["learn"].size() == 2);

  const volum::ChunkIdTail back = volum::IdTailFromJson(j);
  REQUIRE(back.midiLearn.size() == 2);
  CHECK(back.midiLearn[0].first == 7);
  CHECK(back.midiLearn[0].second == kOutputLevel);
  CHECK(back.midiLearn[1].first == 40);
  CHECK(back.midiLearn[1].second == kToneMid);

  SUBCASE("an absent key loads empty and never throws")
  {
    nlohmann::json older = j;
    older.erase("learn");
    const volum::ChunkIdTail legacy = volum::IdTailFromJson(older);
    CHECK(legacy.midiLearn.empty());
  }

  SUBCASE("garbage under the key loads as the pairs that made sense")
  {
    nlohmann::json messy = j;
    messy["learn"] = nlohmann::json::array({nlohmann::json::array({7, 5}), {{"cc", 9}, {"param", kInputLevel}}});
    const volum::ChunkIdTail healed = volum::IdTailFromJson(messy);
    REQUIRE(healed.midiLearn.size() == 1);
    CHECK(healed.midiLearn[0].first == 9);
    CHECK(healed.midiLearn[0].second == kInputLevel);
  }

  SUBCASE("no bindings writes no key, like the other reference state")
  {
    volum::ChunkIdTail none;
    CHECK_FALSE(volum::IdTailToJson(none).contains("learn"));
  }
}
