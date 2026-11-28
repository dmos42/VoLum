/*
 ==============================================================================

 volum-linux: a minimal headless VST3 host, used to check the Linux port of VoLum.

 It answers the two questions a real DAW would otherwise have to answer:
   1. does the module load, enumerate its classes and instantiate cleanly?
   2. does audio actually come out of it, and does an editor window appear?

 The host plumbing (handler, frame, X11 window, module loading) lives in
 host-support.h, shared with volum-live.

 Usage
   volum-vst3-probe <path>/VoLum.vst3/Contents/x86_64-linux/<module>.so
                    [--seconds N]      audio run length (default 2)
                    [--rate R]         sample rate (default 48000)
                    [--param IDX:VAL]  set a normalized parameter before running
                    [--out-file F.wav] record the plug-in's output during the run, so the
                                       level over time can be looked at afterwards
                    [--ui]             also open the editor inside a probe window
                    [--uiseconds N]    how long to keep the editor open (default 6)
                    [--resize SEC:WxH] resize the editor from the host side after SEC seconds,
                                       repeat the option to try several sizes, one per step
                    [--click SEC:X:Y]  press and release the mouse at X:Y inside the
                                       editor window after SEC seconds, no real mouse
                                       involved
                    [--midi SEC:XX:..] hand raw MIDI bytes to the plug-in SEC seconds
                                       into the audio run - what a connected controller
                                       would arrive as. The plug-in's answer is read
                                       from its diagnostic log, not from here
                    [--ump SEC:HEX]    hand a UMP packet (MIDI 2) to the plug-in SEC
                                       seconds into the audio run, as the kDataEvent a
                                       host that speaks MIDI 2 uses - 20:B0:66:07 is
                                       CC #102 value 7 as a 32-bit UMP. Repeatable;
                                       well-formed and truncated packets both ride,
                                       and the plug-in must at worst drop them clean
                    [--ui-only]        skip the audio run

 --two-instances     load the module once and instantiate it twice - what a DAW session
                    with a clean, a crunch and a lead VoLum holds - and run both editors
                    side by side. --param/--resize/--click/--midi/--out-file address the
                    first instance, --param2/--resize2/--click2/--midi2/--out-file2 the
                    second. Each instance must keep its own parameters, its own editor
                    and its own sound; the teardown order is editor A, editor B, instance
                    B, instance A (issue #19).
 --preset-recall     play a host's preset save/restore against the restore gate
                    (VoLumHostRestoreGate.h): set a parameter, save the state the way a
                    host does (component and controller getState), change the parameter,
                    then setState on the host's thread and require the saved value back
                    (issue #19).

 Exit codes: 0 ok, 2 cannot load, 3 no factory/class, 4 could not instantiate,
 5 processing failed, 6 output stayed silent, 7 the editor window did not survive a resize,
 8 the two-instance run lost an instance, 9 the host restore did not restore.

 ==============================================================================
*/

#include "engine-support.h"
#include "host-support.h"
#include "wav-support.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace volumlinux;

namespace
{

/** One thing the host does inside the editor window, SEC seconds after it opened: a
 *  size change (--resize) or a press-and-release (--click). One list because they
 *  share a timeline, and the order is part of the test - a DAW clicks in the window
 *  it has just sized, and a click into an unsized window is a different situation.
 *  `a`/`b` are a width and a height for a resize, an x and a y for a click, in the
 *  plug-in window's own coordinates. */
struct UIStep
{
  double at = 0.0;
  bool resize = false;
  int a = 0;
  int b = 0;
  int instance = 0; // which editor the step addresses (the two-instance mode has two)
};

struct Options
{
  std::string path;
  double seconds = 2.0;
  double rate = 48000.0;
  bool audio = true;
  bool ui = false;
  int uiSeconds = 6;
  std::vector<UIStep> steps; // sizes and clicks the host sends, in the order asked for
  int maxParams = 250;
  std::string outFile; // write the plug-in output while the tone runs, to look at it afterwards
  std::vector<std::pair<int, double>> params; // parameter index -> normalized value
  // --midi SEC:XX:XX:XX - raw MIDI bytes handed to the plug-in SEC seconds into the
  // audio run, the way a host would (the block's event list). What the plug-in does
  // with them is read from its own diagnostic log afterwards, not from here.
  std::vector<std::pair<double, std::vector<uint8_t>>> midi;
  // --ump SEC:HEX - one UMP packet per option (MIDI 2), handed over as the kDataEvent
  // a host that speaks MIDI 2 uses. Nothing in iPlug 2's MIDI-in path translates UMP
  // today, so the answer these expect is a clean drop, and a truncated packet rides
  // exactly the same: never a crash, never a corrupted stream (issue #20).
  std::vector<std::pair<double, std::vector<uint8_t>>> ump;
  // The 2-suffixed options address the second instance of --two-instances.
  std::vector<std::pair<int, double>> params2;
  std::vector<std::pair<double, std::vector<uint8_t>>> midi2;
  std::string outFile2;
  bool twoInstances = false;
  bool presetRecall = false;
};

bool parseArgs(int argc, char** argv, Options& opt)
{
  for (int i = 1; i < argc; ++i)
  {
    std::string arg = argv[i];

    if (arg.rfind("--", 0) != 0)
    {
      opt.path = arg;
      continue;
    }

    if (arg == "--ui")
      opt.ui = true;
    else if (arg == "--ui-only")
    {
      opt.ui = true;
      opt.audio = false;
    }
    else if (const char* v = optionValue(arg, "--seconds", i, argc, argv))
      opt.seconds = std::atof(v);
    else if (const char* v = optionValue(arg, "--rate", i, argc, argv))
      opt.rate = std::atof(v);
    else if (const char* v = optionValue(arg, "--uiseconds", i, argc, argv))
      opt.uiSeconds = std::atoi(v);
    else if (const char* v = optionValue(arg, "--resize", i, argc, argv))
    {
      // SEC:WxH, repeatable. A DAW walks the editor through several sizes while the user drags
      // the container, and each one is a chance for the plug-in to touch OpenGL at a bad time.
      const char* colon = std::strchr(v, ':');
      const char* cross = colon ? std::strchr(colon, 'x') : nullptr;

      if (!colon || !cross)
      {
        fprintf(stderr, "--resize attend SECONDES:LARGEURxHAUTEUR\n");
        return false;
      }

      opt.steps.push_back({std::atof(v), true, std::atoi(colon + 1), std::atoi(cross + 1)});
    }
    else if (const char* v = optionValue(arg, "--resize2", i, argc, argv))
    {
      // Same as --resize, for the second instance's editor.
      const char* colon = std::strchr(v, ':');
      const char* cross = colon ? std::strchr(colon, 'x') : nullptr;

      if (!colon || !cross)
      {
        fprintf(stderr, "--resize2 attend SECONDES:LARGEURxHAUTEUR\n");
        return false;
      }

      opt.steps.push_back({std::atof(v), true, std::atoi(colon + 1), std::atoi(cross + 1), 1});
    }
    else if (const char* v = optionValue(arg, "--click", i, argc, argv))
    {
      // SEC:X:Y, repeatable. No mouse is involved: the host posts the press and the release
      // to the plug-in's window, which reads them off its own connection like any other
      // event. This is how a button that opens a file chooser can be pressed by a script.
      const char* first = std::strchr(v, ':');
      const char* second = first ? std::strchr(first + 1, ':') : nullptr;

      if (!first || !second)
      {
        fprintf(stderr, "--click attend SECONDES:X:Y\n");
        return false;
      }

      opt.steps.push_back({std::atof(v), false, std::atoi(first + 1), std::atoi(second + 1)});
    }
    else if (const char* v = optionValue(arg, "--click2", i, argc, argv))
    {
      // Same as --click, for the second instance's editor.
      const char* first = std::strchr(v, ':');
      const char* second = first ? std::strchr(first + 1, ':') : nullptr;

      if (!first || !second)
      {
        fprintf(stderr, "--click2 attend SECONDES:X:Y\n");
        return false;
      }

      opt.steps.push_back({std::atof(v), false, std::atoi(first + 1), std::atoi(second + 1), 1});
    }
    else if (const char* v = optionValue(arg, "--midi", i, argc, argv))
    {
      // SEC:XX:XX:XX, repeatable. The bytes are what a cable would carry, so a
      // scripted foot controller is two hex bytes away: B0:66:07 is CC #102, value 7 -
      // the recall CC, slot 7.
      const char* colon = std::strchr(v, ':');

      if (!colon)
      {
        fprintf(stderr, "--midi attend SECONDES:XX:XX...\n");
        return false;
      }

      std::vector<uint8_t> bytes;
      const char* p = colon + 1;

      while (*p)
      {
        char hex[3] = { p[0], p[1], 0 };

        if (!hex[1] || !std::isxdigit(hex[0]) || !std::isxdigit(hex[1]))
        {
          fprintf(stderr, "--midi attend des octets hexadecimaux separes par ':'\n");
          return false;
        }

        bytes.push_back(static_cast<uint8_t>(std::strtoul(hex, nullptr, 16)));
        p += 2;

        if (*p == ':')
          ++p;
      }

      if (bytes.empty())
      {
        fprintf(stderr, "--midi attend au moins un octet\n");
        return false;
      }

      opt.midi.emplace_back(std::atof(v), std::move(bytes));
    }
    else if (const char* v = optionValue(arg, "--ump", i, argc, argv))
    {
      // SEC:HEX:HEX..., repeatable, one packet per option. The hex pairs are the UMP
      // words back to back: 20:B0:66:07 is the recall CC as a well-formed 32-bit UMP
      // packet, 40:81:70:70:60:20:00:00 the first half of a 128-bit note-on, that is
      // a truncated packet a sloppy host could still put on the wire.
      const char* colon = std::strchr(v, ':');

      if (!colon)
      {
        fprintf(stderr, "--ump attend SECONDES:HEX:HEX...\n");
        return false;
      }

      std::vector<uint8_t> bytes;
      const char* p = colon + 1;

      while (*p)
      {
        char hex[3] = { p[0], p[1], 0 };

        if (!hex[1] || !std::isxdigit(hex[0]) || !std::isxdigit(hex[1]))
        {
          fprintf(stderr, "--ump attend des octets hexadecimaux separes par ':'\n");
          return false;
        }

        bytes.push_back(static_cast<uint8_t>(std::strtoul(hex, nullptr, 16)));
        p += 2;

        if (*p == ':')
          ++p;
      }

      if (bytes.empty() || bytes.size() > 16)
      {
        fprintf(stderr, "--ump attend entre 1 et 16 octets (un paquet UMP en tient 4, 8, 12 ou 16)\n");
        return false;
      }

      opt.ump.emplace_back(std::atof(v), std::move(bytes));
    }
    else if (const char* v = optionValue(arg, "--midi2", i, argc, argv))
    {
      // Same as --midi, handed to the second instance's event list.
      const char* colon = std::strchr(v, ':');

      if (!colon)
      {
        fprintf(stderr, "--midi2 attend SECONDES:XX:XX...\n");
        return false;
      }

      std::vector<uint8_t> bytes;
      const char* p = colon + 1;

      while (*p)
      {
        char hex[3] = { p[0], p[1], 0 };

        if (!hex[1] || !std::isxdigit(hex[0]) || !std::isxdigit(hex[1]))
        {
          fprintf(stderr, "--midi2 attend des octets hexadecimaux separes par ':'\n");
          return false;
        }

        bytes.push_back(static_cast<uint8_t>(std::strtoul(hex, nullptr, 16)));
        p += 2;

        if (*p == ':')
          ++p;
      }

      if (bytes.empty())
      {
        fprintf(stderr, "--midi2 attend au moins un octet\n");
        return false;
      }

      opt.midi2.emplace_back(std::atof(v), std::move(bytes));
    }
    else if (const char* v = optionValue(arg, "--out-file", i, argc, argv))
      opt.outFile = v;
    else if (const char* v = optionValue(arg, "--out-file2", i, argc, argv))
      opt.outFile2 = v;
    else if (arg == "--two-instances")
      opt.twoInstances = true;
    else if (arg == "--preset-recall")
      opt.presetRecall = true;
    else if (const char* v = optionValue(arg, "--param", i, argc, argv))
    {
      const int idx = std::atoi(v);
      const char* colon = std::strchr(v, ':');

      if (!colon)
      {
        fprintf(stderr, "--param attend IDX:VAL\n");
        return false;
      }

      opt.params.emplace_back(idx, std::atof(colon + 1));
    }
    else if (const char* v = optionValue(arg, "--param2", i, argc, argv))
    {
      const int idx = std::atoi(v);
      const char* colon = std::strchr(v, ':');

      if (!colon)
      {
        fprintf(stderr, "--param2 attend IDX:VAL\n");
        return false;
      }

      opt.params2.emplace_back(idx, std::atof(colon + 1));
    }
    else
    {
      fprintf(stderr, "option inconnue : %s\n", arg.c_str());
      return false;
    }
  }

  if (opt.path.empty())
  {
    fprintf(stderr, "usage : %s <module .so> [--seconds N] [--rate R] [--param IDX:VAL] [--ui]\n", argv[0]);
    return false;
  }

  return true;
}

/** An IBStream over a memory block: the carrier of a saved state, the way a DAW keeps a
 *  preset in memory or in its session file. The SDK's IBStream is refcounted, and
 *  getState/setState only borrow it, so this one deletes itself at zero references. */
class MemStream final : public sdk::IBStream
{
public:
  std::vector<uint8_t> bytes;
  int64_t position = 0;

  sdk::tresult PLUGIN_API queryInterface(const Steinberg::TUID iid, void** obj) override
  {
    if (!obj)
      return sdk::kInvalidArgument;

    *obj = nullptr;

    if (sdk::FUnknownPrivate::iidEqual(iid, sdk::IBStream::iid)
        || sdk::FUnknownPrivate::iidEqual(iid, sdk::FUnknown::iid))
      *obj = static_cast<sdk::IBStream*>(this);
    else
      return sdk::kNoInterface;

    addRef();
    return sdk::kResultOk;
  }

  sdk::uint32 PLUGIN_API addRef() override { return ++mRefs; }

  sdk::uint32 PLUGIN_API release() override
  {
    const sdk::uint32 refs = --mRefs;

    if (refs == 0)
      delete this;

    return refs;
  }

  sdk::tresult PLUGIN_API read(void* buffer, sdk::int32 numBytes, sdk::int32* numRead) override
  {
    if (numBytes < 0)
      return sdk::kInvalidArgument;

    const int64_t available = static_cast<int64_t>(bytes.size()) - position;
    const int64_t count = std::min<int64_t>(numBytes, available > 0 ? available : 0);

    if (count > 0)
    {
      std::memcpy(buffer, bytes.data() + position, static_cast<size_t>(count));
      position += count;
    }

    if (numRead)
      *numRead = static_cast<sdk::int32>(count);

    // kResultTrue tant que des octets sont sortis : le contrat VST3 distingue la reussite
    // (kResultTrue) de la fin de flux (kResultFalse, qui vaut 0 comme kResultOk), et
    // IPlugVST3State::SetState coupe sa lecture par blocs des qu'une reponse n'est pas
    // kResultTrue - en repondant kResultOk, ce flux n'a jamais rendu que son premier
    // bloc de 128 octets, et toute restauration etait tronquee.
    return count > 0 ? sdk::kResultTrue : sdk::kResultOk;
  }

  sdk::tresult PLUGIN_API write(void* buffer, sdk::int32 numBytes, sdk::int32* numWritten) override
  {
    if (numBytes < 0)
      return sdk::kInvalidArgument;

    if (static_cast<int64_t>(bytes.size()) < position + numBytes)
      bytes.resize(static_cast<size_t>(position + numBytes));

    if (numBytes > 0)
    {
      std::memcpy(bytes.data() + position, buffer, static_cast<size_t>(numBytes));
      position += numBytes;
    }

    if (numWritten)
      *numWritten = numBytes;

    return sdk::kResultOk;
  }

  sdk::tresult PLUGIN_API seek(sdk::int64 amount, sdk::int32 mode, sdk::int64* result) override
  {
    int64_t next = position;

    if (mode == sdk::IBStream::kIBSeekSet)
      next = amount;
    else if (mode == sdk::IBStream::kIBSeekCur)
      next += amount;
    else if (mode == sdk::IBStream::kIBSeekEnd)
      next = static_cast<int64_t>(bytes.size()) + amount;

    position = next < 0 ? 0 : next;

    if (result)
      *result = position;

    return sdk::kResultOk;
  }

  sdk::tresult PLUGIN_API tell(sdk::int64* pos) override
  {
    if (!pos)
      return sdk::kInvalidArgument;

    *pos = position;
    return sdk::kResultOk;
  }

private:
  sdk::uint32 mRefs = 1;
};

/** --preset-recall: the sequence a host's preset browser runs. Set a parameter, save the
 *  state (component and controller, the two getState calls a DAW makes), change the
 *  parameter, then restore on this thread - the thread a host's setState runs on, the
 *  one the restore gate (VoLumHostRestoreGate.h) exists for - and require the saved
 *  value back. Returns 0 or 9. */
int runPresetRecall(Loaded& L, const Options& opt)
{
  if (!L.controller || !L.component)
  {
    printf("[recall] pas de controller ou de component : rien a sauvegarder\n");
    return 9;
  }

  // Un parametre continu (le defaut est Input, l'indice 1) : sur un parametre binaire
  // comme Bypass, 0.25 ne veut rien dire et la relecture ne peut jamais retomber sur la
  // valeur sauvegardee.
  const int paramIdx = opt.params.empty() ? 1 : opt.params.front().first;
  const double saved = opt.params.empty() ? 0.25 : opt.params.front().second;
  const double changed = 0.95;

  vst::ParameterInfo info;

  if (L.controller->getParameterInfo(paramIdx, info) != sdk::kResultOk)
  {
    printf("[recall] parametre %d inconnu\n", paramIdx);
    return 9;
  }

  L.controller->setParamNormalized(info.id, saved);
  const double before = L.controller->getParamNormalized(info.id);
  printf("[recall] param %d (\"%s\") fixe a %.6f\n", paramIdx, volumlinux::toAscii(info.title).c_str(), before);

  // L'etat que l'hote sauvegarde est celui du component. Le controller d'iPlug 2
  // n'ecrit rien lui-meme : VoLum est un SingleComponentEffect, component et controller
  // sont le meme objet, et tout l'etat part de IComponent::getState - un etat de
  // controller vide est l'attendu, pas une erreur (kResultFalse vaut 0 comme kResultOk,
  // alors le seul signal fiable est la taille lue).
  MemStream savedState;
  const sdk::tresult gotComponent = L.component->getState(&savedState);
  printf("[recall] etat sauvegarde : component %zu octets (%d)\n", savedState.bytes.size(), int(gotComponent));

  if (savedState.bytes.empty())
  {
    printf("[recall] ECHEC : l'etat n'a pas pu etre lu\n");
    return 9;
  }

  L.controller->setParamNormalized(info.id, changed);
  const double after = L.controller->getParamNormalized(info.id);
  printf("[recall] param %d (\"%s\") : %.6f -> %.6f\n", paramIdx, volumlinux::toAscii(info.title).c_str(),
         before, after);

  // Le chargement de projet tel qu'un hote le joue contre un effect a composant unique :
  // setState cote component, puis setComponentState cote controller, qui est ici le
  // meme objet et rejoue donc la restauration une deuxieme fois - c'est le chemin
  // reel, pas un raccourci de sonde.
  MemStream componentIn;
  componentIn.bytes = savedState.bytes;
  const sdk::tresult setComponent = L.component->setState(&componentIn);
  MemStream controllerIn;
  controllerIn.bytes = savedState.bytes;
  const sdk::tresult setController = L.controller->setComponentState(&controllerIn);
  const double restored = L.controller->getParamNormalized(info.id);
  printf("[recall] restore : component -> %d, controller -> %d, param relu %.6f\n", int(setComponent),
         int(setController), restored);

  const bool ok = std::fabs(before - saved) < 1e-6 && std::fabs(restored - saved) < 1e-6;

  printf("[recall] %s\n", ok ? "restauration conforme" : "ECHEC : la restauration n'a pas remis la valeur sauvegardee");

  return ok ? 0 : 9;
}

/** Audio metrics of one instance's run. */
struct AudioRun
{
  double peakIn = 0.0;
  double peakOut = 0.0;
  long resultErrors = 0;
  bool audible() const { return peakOut >= 1e-6; }
};

/** Run one instance's audio for a while, recording the output, and hand the MIDI steps
 *  through the block's event list like a DAW would. The compact cousin of the single-
 *  instance loop in main(): one tone, one amplitude, the same pacing. The dual mode
 *  calls it for each instance back to back - the two instances share the process, the
 *  module and its statics either way, which is what the teardown and the editors below
 *  put under strain. */
AudioRun runInstanceAudio(Loaded& L, double rate, double seconds,
                          const std::vector<std::pair<double, std::vector<uint8_t>>>& midi,
                          const std::string& outFile)
{
  AudioRun run;
  const int blockLength = 512;

  if (!startProcessing(L, rate, blockLength, true))
  {
    run.resultErrors = -1;
    return run;
  }

  const int blocks = static_cast<int>(seconds * rate / blockLength) + 1;

  std::vector<float> inStorage(static_cast<size_t>(L.inChannels) * blockLength, 0.f);
  std::vector<float> outStorage(static_cast<size_t>(L.outChannels) * blockLength, 0.f);
  std::vector<vst::Sample32*> inPointers(static_cast<size_t>(L.inChannels), nullptr);
  std::vector<vst::Sample32*> outPointers(static_cast<size_t>(L.outChannels), nullptr);

  for (int c = 0; c < L.inChannels; ++c)
    inPointers[c] = inStorage.data() + static_cast<size_t>(c) * blockLength;

  for (int c = 0; c < L.outChannels; ++c)
    outPointers[c] = outStorage.data() + static_cast<size_t>(c) * blockLength;

  vst::AudioBusBuffers inputs;
  inputs.numChannels = L.inChannels;
  inputs.silenceFlags = 0;
  inputs.channelBuffers32 = inPointers.data();

  vst::AudioBusBuffers outputs;
  outputs.numChannels = L.outChannels;
  outputs.silenceFlags = 0;
  outputs.channelBuffers32 = outPointers.data();

  vst::ProcessData data;
  data.processMode = vst::kRealtime;
  data.symbolicSampleSize = vst::kSample32;
  data.numSamples = blockLength;
  data.numInputs = 1;
  data.numOutputs = 1;
  data.inputs = &inputs;
  data.outputs = &outputs;

  vst::EventList midiEvents;
  data.inputEvents = &midiEvents;
  size_t nextMidi = 0;

  volumlinux::WavWriter writer;

  if (!outFile.empty() && !writer.open(outFile, static_cast<unsigned int>(L.outChannels),
                                       static_cast<unsigned int>(rate)))
    fprintf(stderr, "impossible d'ecrire \"%s\"\n", outFile.c_str());

  const auto runStart = std::chrono::steady_clock::now();
  double phase = 0.0;
  const double twoPi = 2.0 * 3.14159265358979312;
  const double phaseInc = twoPi * 440.0 / rate;

  for (int b = 0; b < blocks; ++b)
  {
    for (int i = 0; i < blockLength; ++i)
    {
      phase += phaseInc;

      if (phase > twoPi)
        phase -= twoPi;

      const double tone = std::sin(phase) * 0.2;

      for (int c = 0; c < L.inChannels; ++c)
        inPointers[c][i] = static_cast<float>(c == 0 ? tone : 0.0);
    }

    while (nextMidi < midi.size()
           && midi[nextMidi].first <= std::chrono::duration<double>(std::chrono::steady_clock::now() - runStart).count())
    {
      vst::Event ev;

      if (MidiBytesToEvent(midi[nextMidi].second.data(), midi[nextMidi].second.size(), 0, ev))
        midiEvents.addEvent(ev);

      ++nextMidi;
    }

    const sdk::tresult r = L.processor->process(data);
    midiEvents.clear();

    if (writer.isOpen())
      writer.block(outPointers, blockLength);

    if (r != sdk::kResultOk)
      ++run.resultErrors;

    for (int i = 0; i < blockLength; ++i)
    {
      if (b == 0) // the first block carries model loading and ramps
        continue;

      run.peakIn = run.peakIn > std::abs(inPointers[0][i]) ? run.peakIn : std::abs(inPointers[0][i]);
      run.peakOut = run.peakOut > std::abs(outPointers[0][i]) ? run.peakOut : std::abs(outPointers[0][i]);
    }

    const auto due = runStart
                     + std::chrono::microseconds(
                       static_cast<long long>((static_cast<double>(b + 1) * blockLength * 1e6) / rate));

    if (const auto now = std::chrono::steady_clock::now(); now < due)
      std::this_thread::sleep_until(due);
  }

  writer.close();

  L.processor->setProcessing(0);
  L.component->setActive(0);

  return run;
}

/** --two-instances: two live instances of the module in this process, both with their own
 *  parameters, their own editor and their own sound, torn down one after the other.
 *  Returns 0, or 8 with the reason on stdout. */
int runTwoInstances(Loaded& first, Options& opt)
{
  Loaded second;
  const int loadStatus = instantiateAnother(first, second);

  if (loadStatus)
  {
    printf("[instances] la deuxieme instance n'a pas pu etre creee (code %d)\n", loadStatus);
    unloadPlugin(first);
    return 8;
  }

  printf("[instances] deux instances de \"%s\" vivent dans ce processus\n", second.className.c_str());

  applyParams(first, opt.params);
  applyParams(second, opt.params2);

  int exitCode = 0;

  // Each instance must keep its own parameters: a static parameter store, or one
  // instance's set reaching the other's controller, shows up right here.
  for (const auto& set : opt.params)
  {
    vst::ParameterInfo info;

    if (first.controller->getParameterInfo(set.first, info) == sdk::kResultOk)
    {
      const double back = first.controller->getParamNormalized(info.id);

      if (std::fabs(back - set.second) > 1e-6)
      {
        printf("[instances] ECHEC : instance A param %d relu %.6f, pose %.6f\n", set.first, back, set.second);
        exitCode = 8;
      }
    }
  }

  for (const auto& set : opt.params2)
  {
    vst::ParameterInfo info;

    if (second.controller->getParameterInfo(set.first, info) == sdk::kResultOk)
    {
      const double back = second.controller->getParamNormalized(info.id);

      if (std::fabs(back - set.second) > 1e-6)
      {
        printf("[instances] ECHEC : instance B param %d relu %.6f, pose %.6f\n", set.first, back, set.second);
        exitCode = 8;
      }
    }
  }

  if (exitCode == 0)
    printf("[instances] chaque instance garde ses propres parametres\n");

  if (opt.audio)
  {
    const AudioRun runA = runInstanceAudio(first, opt.rate, opt.seconds, opt.midi, opt.outFile);
    const AudioRun runB = runInstanceAudio(second, opt.rate, opt.seconds, opt.midi2, opt.outFile2);

    printf("[instances] A : crete=%.4f erreurs=%ld | B : crete=%.4f erreurs=%ld\n", runA.peakOut,
           runA.resultErrors, runB.peakOut, runB.resultErrors);

    if (runA.resultErrors || runB.resultErrors)
      exitCode = 5;

    if (!runA.audible() || !runB.audible())
    {
      printf("[instances] ECHEC : %s\n", !runA.audible() ? "l'instance A est muette"
                                        : "l'instance B est muette");
      exitCode = exitCode ? exitCode : 6;
    }
    else
      printf("[instances] les deux instances sortent du son\n");
  }

  if (opt.ui)
  {
    EditorSession editorA;
    EditorSession editorB;
    const int statusA = editorA.open(first, "VoLum probe - instance A");
    const int statusB = editorB.open(second, "VoLum probe - instance B");

    if (statusA || statusB)
    {
      printf("[instances] ECHEC : editeur %s%s pas ouvert (codes %d / %d)\n", statusA ? "A " : "",
             statusB ? "B" : "", statusA, statusB);
      exitCode = exitCode ? exitCode : 8;
    }
    else
    {
      std::stable_sort(opt.steps.begin(), opt.steps.end(), [](const UIStep& one, const UIStep& other) {
        return one.at < other.at;
      });

      double clock = 0.0;

      for (const UIStep& step : opt.steps)
      {
        EditorSession& editor = step.instance ? editorB : editorA;

        if (editor.closed())
          continue;

        editor.pump(step.at > clock ? step.at - clock : 0.0);
        clock = step.at;

        if (step.resize)
        {
          if (!editor.resizeEmbedded(static_cast<unsigned>(step.a), static_cast<unsigned>(step.b)))
            printf("[hote] pas de fenetre de plugin a redimensionner a %.1f s (instance %s)\n", step.at,
                   step.instance ? "B" : "A");
          else
            printf("[hote] editeur %s toujours present apres %d x %d\n", step.instance ? "B" : "A", step.a, step.b);
        }
        else
        {
          editor.clickEmbedded(step.a, step.b);
          editor.pump(0.25);
        }

        if (editor.closed() && exitCode == 0)
          exitCode = 7;
      }

      // Closing one editor must not take the other down with it: both run on the same
      // dlopen()ed module, and this is where a static teardown order bites.
      editorA.close();
      editorB.pump(0.5);

      if (editorB.closed())
      {
        printf("[instances] ECHEC : fermer l'editeur A a emporte l'editeur B\n");
        exitCode = exitCode ? exitCode : 8;
      }
      else
        printf("[instances] l'editeur B survit a la fermeture de l'editeur A\n");

      editorB.close();
    }
  }

  // The teardown order a DAW's close-all walks: one instance, then the other, then the
  // module's last reference. Anything static in the plug-in that one instance's teardown
  // corrupts for the other surfaces here, or under the sanitizer job's run of this mode.
  printf("[instances] teardown : instance B puis instance A\n");
  unloadPlugin(second);
  unloadPlugin(first);

  printf("[instances] %s\n", exitCode ? "ECHEC" : "deux instances, une seule decharge, sortie propre");

  return exitCode;
}

} // namespace

int main(int argc, char** argv)
{
  Options opt;

  if (!parseArgs(argc, argv, opt))
    return 2;

  printf("=== volum-vst3-probe : %s ===\n", opt.path.c_str());

  Loaded plugin;
  LoadOptions loadOpts;
  loadOpts.listParams = opt.maxParams;

  const int loadStatus = loadPlugin(opt.path, plugin, loadOpts);
  int exitCode = loadStatus;

  if (exitCode)
  {
    unloadPlugin(plugin);
    printf("=== probe termine (code %d) ===\n", exitCode);
    return exitCode;
  }

  if (opt.presetRecall)
  {
    const int recallStatus = runPresetRecall(plugin, opt);
    unloadPlugin(plugin);
    printf("=== probe termine (code %d) ===\n", recallStatus);
    return recallStatus;
  }

  if (opt.twoInstances)
  {
    // The dual path owns both instances and their teardown.
    const int dualStatus = runTwoInstances(plugin, opt);
    printf("=== probe termine (code %d) ===\n", dualStatus);
    return dualStatus;
  }

  applyParams(plugin, opt.params);

  // MARK: audio
  if (opt.audio && plugin.processor)
  {
    const int blockLength = 512;

    if (!startProcessing(plugin, opt.rate, blockLength))
      exitCode = 5;

    const int blocks = static_cast<int>(opt.seconds * opt.rate / blockLength) + 1;

    std::vector<float> inStorage(static_cast<size_t>(plugin.inChannels) * blockLength, 0.f);
    std::vector<float> outStorage(static_cast<size_t>(plugin.outChannels) * blockLength, 0.f);
    std::vector<Steinberg::Vst::Sample32*> inPointers(static_cast<size_t>(plugin.inChannels), nullptr);
    std::vector<Steinberg::Vst::Sample32*> outPointers(static_cast<size_t>(plugin.outChannels), nullptr);

    for (int c = 0; c < plugin.inChannels; ++c)
      inPointers[c] = inStorage.data() + static_cast<size_t>(c) * blockLength;

    for (int c = 0; c < plugin.outChannels; ++c)
      outPointers[c] = outStorage.data() + static_cast<size_t>(c) * blockLength;

    Steinberg::Vst::AudioBusBuffers inputs;
    inputs.numChannels = plugin.inChannels;
    inputs.silenceFlags = 0;
    inputs.channelBuffers32 = inPointers.data();

    Steinberg::Vst::AudioBusBuffers outputs;
    outputs.numChannels = plugin.outChannels;
    outputs.silenceFlags = 0;
    outputs.channelBuffers32 = outPointers.data();

    Steinberg::Vst::ProcessData data;
    data.processMode = Steinberg::Vst::kRealtime;
    data.symbolicSampleSize = Steinberg::Vst::kSample32;
    data.numSamples = blockLength;
    data.numInputs = 1;
    data.numOutputs = 1;
    data.inputs = &inputs;
    data.outputs = &outputs;

    // --midi steps ride the same event list a DAW fills: the bytes are decoded to
    // VST3 events once, the block that is due carries them, process() clears the
    // list so nothing is delivered twice.
    Steinberg::Vst::EventList midiEvents;
    data.inputEvents = &midiEvents;
    size_t nextMidi = 0;
    size_t nextUmp = 0;

    double peakIn = 0.0, peakOut = 0.0, sumOut = 0.0, sumIn = 0.0;
    long countedSamples = 0;
    // Recorded as it runs, not reconstructed afterwards: what matters here is the level
    // per second, which is how an amp that feeds on itself shows up (a quiet input coming
    // out as loud as a loud one) and no number printed at the end can tell that.
    volumlinux::WavWriter writer;

    if (!opt.outFile.empty()
        && !writer.open(
          opt.outFile, static_cast<unsigned int>(plugin.outChannels), static_cast<unsigned int>(opt.rate)))
    {
      fprintf(stderr, "impossible d'ecrire \"%s\"\n", opt.outFile.c_str());
      return 2;
    }
    long resultErrors = 0;
    double phase = 0.0;
    const double twoPi = 2.0 * 3.14159265358979312;
    const double phaseInc = twoPi * 440.0 / opt.rate;
    const int halfBlocks = blocks / 2 > 0 ? blocks / 2 : 1;
    // A real host feeds blocks as the audio device needs them. Without pacing the whole
    // run finishes in a few tens of milliseconds and the plug-in's 20 ms idle timer -
    // OnIdle(), where VoLum stages its amp model - never gets a single tick.
    const auto runStart = std::chrono::steady_clock::now();

    for (int b = 0; b < blocks; ++b)
    {
      // A 440 Hz test tone: loud for half the run, quiet for the other half, so the
      // difference between "pass-through" and "modelled / compressed" is visible.
      const double amp = b < halfBlocks ? 0.2 : 0.05;

      for (int i = 0; i < blockLength; ++i)
      {
        phase += phaseInc;

        if (phase > twoPi)
          phase -= twoPi;

        const double tone = std::sin(phase) * amp;

        for (int c = 0; c < plugin.inChannels; ++c)
          inPointers[c][i] = static_cast<float>(c == 0 ? tone : 0.0);
      }

      while (nextMidi < opt.midi.size()
             && opt.midi[nextMidi].first <= std::chrono::duration<double>(std::chrono::steady_clock::now() - runStart)
                                              .count())
      {
        Steinberg::Vst::Event ev;

        if (MidiBytesToEvent(opt.midi[nextMidi].second.data(), opt.midi[nextMidi].second.size(), 0, ev))
          midiEvents.addEvent(ev);

        ++nextMidi;
      }

      while (nextUmp < opt.ump.size()
             && opt.ump[nextUmp].first <= std::chrono::duration<double>(std::chrono::steady_clock::now() - runStart)
                                              .count())
      {
        // A host that speaks MIDI 2 has one generic container for UMP, the kDataEvent;
        // iPlug 2 turns it into ProcessSysEx, which VoLum has no use for - the answer
        // to expect is a clean drop, and what must never happen is a crash or a
        // corrupted block, well-formed packet or not (issue #20).
        Steinberg::Vst::Event ev;
        ev = Steinberg::Vst::Event{};
        ev.busIndex = 0;
        ev.sampleOffset = 0;
        ev.type = Steinberg::Vst::Event::kDataEvent;
        ev.data.type = Steinberg::Vst::DataEvent::kMidiSysEx;
        ev.data.bytes = opt.ump[nextUmp].second.data();
        ev.data.size = static_cast<Steinberg::uint32>(opt.ump[nextUmp].second.size());
        midiEvents.addEvent(ev);
        printf("[ump] %zu octets (type 0x%X) remis au module en evenement kDataEvent\n",
               opt.ump[nextUmp].second.size(), opt.ump[nextUmp].second[0] >> 4);
        ++nextUmp;
      }

      const Steinberg::tresult r = plugin.processor->process(data);
      midiEvents.clear();

      if (writer.isOpen())
        writer.block(outPointers, blockLength);

      if (r != Steinberg::kResultOk)
        ++resultErrors;

      for (int i = 0; i < blockLength; ++i)
      {
        const double inSample = inPointers[0][i];
        const double outSample = outPointers[0][i];

        if (b > 0) // skip the very first block: model loading and ramps land there
        {
          peakIn = peakIn > std::abs(inSample) ? peakIn : std::abs(inSample);
          peakOut = peakOut > std::abs(outSample) ? peakOut : std::abs(outSample);
          sumIn += inSample * inSample;
          sumOut += outSample * outSample;
          ++countedSamples;
        }
      }

      const auto due = runStart
                       + std::chrono::microseconds(
                         static_cast<long long>((static_cast<double>(b + 1) * blockLength * 1e6) / opt.rate));

      if (const auto now = std::chrono::steady_clock::now(); now < due)
        std::this_thread::sleep_until(due);
    }

    const double rmsIn = countedSamples ? std::sqrt(sumIn / countedSamples) : 0.0;
    const double rmsOut = countedSamples ? std::sqrt(sumOut / countedSamples) : 0.0;

    // Patched before the numbers are printed: a WAV whose sizes are still zero plays in a
    // streaming player and is refused by anything that reads the header first, which is
    // exactly what the file is recorded for.
    writer.close();

    printf("traitement : %d blocs de %d, erreurs=%ld\n", blocks, blockLength, resultErrors);
    printf("entree : crete=%.4f rms=%.4f | sortie : crete=%.4f rms=%.4f\n", peakIn, rmsIn, peakOut, rmsOut);

    if (resultErrors)
      exitCode = 5;

    if (peakOut < 1e-6)
    {
      printf("verdict : SILENCE en sortie\n");
      exitCode = exitCode ? exitCode : 6;
    }
    else
      printf("verdict : sortie sonore\n");

    plugin.processor->setProcessing(0);
    plugin.component->setActive(0);
  }
  else if (opt.audio)
  {
    printf("pas de traitement audio : la classe n'implemente pas IAudioProcessor\n");
    exitCode = 5;
  }

  // MARK: editor
  if (opt.ui)
  {
    EditorSession editor;
    const int editorStatus = editor.open(plugin, "VoLum Linux probe host");

    if (editorStatus == 1)
      printf("pas d'editeur : la classe n'expose pas IEditController\n");
    else if (editorStatus == 3)
      printf("impossible d'ouvrir une fenetre X11 pour l'editeur\n");
    else if (editorStatus == 0)
    {
      // A DAW sizes the editor inside its own container, between two of the plug-in's frames:
      // the plug-in only ever sees a ConfigureNotify for a window whose size it does not own.
      // Walk the window through the sizes given on the command line, and check it is still
      // there afterwards - a resize is where a plug-in reaches for OpenGL while its window
      // thread has no context current. Clicks ride the same clock: they are what gets a
      // plug-in to open a dialog, a folder chooser, a preset load.
      std::stable_sort(
        opt.steps.begin(), opt.steps.end(), [](const UIStep& one, const UIStep& other) { return one.at < other.at; });

      double clock = 0.0;

      for (const UIStep& step : opt.steps)
      {
        editor.pump(step.at > clock ? step.at - clock : 0.0);
        clock = step.at;

        if (step.resize)
        {
          if (!editor.resizeEmbedded(static_cast<unsigned>(step.a), static_cast<unsigned>(step.b)))
            printf("[hote] pas de fenetre de plugin a redimensionner a %.1f s\n", step.at);
          else if (editor.closed())
            printf("[hote] editeur abandonne au redimensionnement a %.1f s\n", step.at);
          else
            printf("[hote] editeur toujours present apres %d x %d\n", step.a, step.b);
        }
        else
        {
          if (!editor.clickEmbedded(step.a, step.b))
            printf("[hote] pas de fenetre de plugin pour un clic a %.1f s\n", step.at);

          // Whatever the click was for, the editor has to still be there when it is over:
          // a plug-in that takes a SIGSEGV inside a file dialog never comes back to report it.
          editor.pump(0.25);
        }

        if (!editor.closed())
          continue;

        if (exitCode == kLoadOk)
          exitCode = 7;

        break;
      }

      if (!editor.closed())
        editor.pump(opt.uiSeconds > clock ? opt.uiSeconds - clock : 0.0);

      editor.sizeReport(opt.uiSeconds);
      editor.close();
    }

    if (exitCode == kLoadOk && editorStatus)
      exitCode = 6;
  }

  unloadPlugin(plugin);

  printf("=== probe termine (code %d) ===\n", exitCode);
  return exitCode;
}
