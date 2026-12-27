/*
 ==============================================================================

 The LV2 surface (issue #9). The format's C API in front of the engine the port
 already shares (wrapper-support.h): two audio in, two audio out, one control
 input port per VST3 parameter - the same 233, in the same index order the TTL
 generator declared them - and one atom port for MIDI in, the way a DAW hands
 notes and control changes over.

 The wrapper owns no DSP and no second plug-in implementation: run() walks the
 host's frames in block-sized chunks, points the engine's buses straight at the
 host's buffers, queues the control ports that moved as parameter changes and
 the atom events as MIDI, and calls the engine's process() - the same call the
 hosts make, so the audio that comes out is the audio the port already tested.

 Not here (deliberately, for now): the editor - an LV2 UI is a second shared
 object with its own X11 embedding, issue #12's platform question.

 ==============================================================================
*/

#include "wrapper-support.h"

#include "lv2/atom/atom.h"
#include "lv2/atom/util.h"
#include "lv2/core/lv2.h"
#include "lv2/midi/midi.h"
#include "lv2/state/state.h"
#include "lv2/urid/urid.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <new>
#include <vector>

namespace
{

using namespace volumlinux;

/** The block the engine is set up for. A host asking for more gets it in
 *  chunks of this; a host asking for less gets smaller blocks, which the VST3
 *  setup allows (numSamples never goes above maxSamplesPerBlock). */
constexpr unsigned int kMaxBlockFrames = 512;

struct Lv2Instance
{
  WrapperEngine engine;
  double sampleRate = 48000.0;
  bool active = false;

  // Ports, in the index order the TTL declares.
  float* audioIn[2] = {nullptr, nullptr};
  float* audioOut[2] = {nullptr, nullptr};
  std::vector<float*> controlPorts;
  std::vector<float> controlSent; // last value queued per port, so a static port costs nothing
  const LV2_Atom_Sequence* midiIn = nullptr;

  // URIDs, mapped once the host hands over its map.
  LV2_URID atomSequence = 0;
  LV2_URID atomChunk = 0;
  LV2_URID midiEvent = 0;
  LV2_URID stateProperty = 0; // the one property the state carries: the whole state as an atom:Chunk
  bool haveUridMap = false;
};

LV2_URID mapUrid(LV2_URID_Map* map, const char* uri)
{
  return map && map->map ? map->map(map->handle, uri) : 0;
}

LV2_Handle lv2Instantiate(const LV2_Descriptor*, double rate, const char*, const LV2_Feature* const* features)
{
  Lv2Instance* self = nullptr;
  try
  {
    self = new (std::nothrow) Lv2Instance();
    if (!self)
      return nullptr;

    if (!std::isfinite(rate) || !(rate > 0.0))
    {
      delete self;
      return nullptr;
    }
    self->sampleRate = rate;
    for (const LV2_Feature* const* f = features; f && *f && !self->haveUridMap; ++f)
    {
      if (!(*f)->URI || std::strcmp((*f)->URI, LV2_URID__map) != 0)
        continue;

      auto* map = static_cast<LV2_URID_Map*>((*f)->data);
      const LV2_URID atomSequence = mapUrid(map, LV2_ATOM__Sequence);
      const LV2_URID atomChunk = mapUrid(map, LV2_ATOM__Chunk);
      const LV2_URID midiEvent = mapUrid(map, LV2_MIDI__MidiEvent);
      const LV2_URID stateProperty = mapUrid(map, kStatePropertyUri.c_str());
      if (atomSequence && atomChunk && midiEvent && stateProperty)
      {
        self->atomSequence = atomSequence;
        self->atomChunk = atomChunk;
        self->midiEvent = midiEvent;
        self->stateProperty = stateProperty;
        self->haveUridMap = true;
      }
    }

    if (!self->haveUridMap)
    {
      fprintf(stderr, "VoLum.lv2 : la map URID complete est requise\n");
      delete self;
      return nullptr;
    }

    std::string err;
    const int status = self->engine.open(self->sampleRate, kMaxBlockFrames, err, false);
    if (status != kLoadOk)
    {
      fprintf(stderr, "VoLum.lv2 : %s\n", err.c_str());
      delete self;
      return nullptr;
    }

    const size_t paramCount = self->engine.params.size();
    self->controlPorts.assign(paramCount, nullptr);
    self->controlSent.reserve(paramCount);
    for (const WrapperParam& p : self->engine.params)
      self->controlSent.push_back(float(p.defaultValue));
    return self;
  }
  catch (...)
  {
    if (self)
    {
      self->engine.close();
      delete self;
    }
    fprintf(stderr, "VoLum.lv2 : echec de l'initialisation\n");
    return nullptr;
  }
}

void lv2ConnectPort(LV2_Handle handle, uint32_t port, void* data)
{
  auto* self = static_cast<Lv2Instance*>(handle);

  if (!self)
    return;

  if (port == 0)
    self->audioIn[0] = static_cast<float*>(data);
  else if (port == 1)
    self->audioIn[1] = static_cast<float*>(data);
  else if (port == 2)
    self->audioOut[0] = static_cast<float*>(data);
  else if (port == 3)
    self->audioOut[1] = static_cast<float*>(data);
  else if (port < 4 + self->controlPorts.size())
    self->controlPorts[port - 4] = static_cast<float*>(data);
  else if (port == 4 + self->controlPorts.size())
    self->midiIn = static_cast<const LV2_Atom_Sequence*>(data);
  // Anything else is a host/port mismatch: leave the slot alone rather than
  // quietly treating the stranger as the MIDI port.
}

void lv2Activate(LV2_Handle handle)
{
  auto* self = static_cast<Lv2Instance*>(handle);
  if (!self || self->active)
    return;

  if (!startProcessing(self->engine.loaded, self->sampleRate, kMaxBlockFrames, true))
  {
    fprintf(stderr, "VoLum.lv2 : activation refusee par le module VST3\n");
    return;
  }
  try
  {
    self->engine.eng.setup(self->engine.loaded, kMaxBlockFrames);
    self->active = true;
  }
  catch (...)
  {
    stopProcessing(self->engine.loaded);
    fprintf(stderr, "VoLum.lv2 : allocation du bloc audio impossible\n");
  }
}

void lv2ClearOutputs(Lv2Instance& self, uint32_t nframes, uint32_t offset = 0)
{
  for (int c = 0; c < 2; ++c)
    if (self.audioOut[c])
      std::memset(self.audioOut[c] + offset, 0, size_t(nframes) * sizeof(float));
}

void lv2Run(LV2_Handle handle, uint32_t nframes)
{
  auto* self = static_cast<Lv2Instance*>(handle);
  if (!self)
    return;

  try
  {
    if (!self->active || !self->engine.loaded.processor || !self->audioIn[0] || !self->audioIn[1]
        || !self->audioOut[0] || !self->audioOut[1])
    {
      lv2ClearOutputs(*self, nframes);
      return;
    }

    WrapperEngine& we = self->engine;
    const unsigned int blockFrames = we.eng.blockFrames;
    if (blockFrames == 0)
    {
      lv2ClearOutputs(*self, nframes);
      return;
    }

    for (unsigned int offset = 0; offset < nframes; offset += blockFrames)
    {
      const unsigned int frames = std::min(blockFrames, nframes - offset);
      we.connectAudio(self->audioIn, self->audioOut, offset);

      for (size_t p = 0; p < we.params.size(); ++p)
      {
        const float value = self->controlPorts[p] ? *self->controlPorts[p] : float(we.params[p].defaultValue);
        if (!std::isfinite(value))
          continue;
        const float normalized = std::clamp(value, 0.f, 1.f);

        if (self->controlSent[p] != normalized)
        {
          we.queueParamChange(we.params[p].id, normalized, 0);
          self->controlSent[p] = normalized;
        }
      }

      if (self->haveUridMap && self->midiIn && self->midiIn->atom.type == self->atomSequence
          && self->midiIn->atom.size >= sizeof(LV2_Atom_Sequence_Body))
      {
        const auto* sequenceBytes = reinterpret_cast<const uint8_t*>(&self->midiIn->body);
        const size_t sequenceSize = self->midiIn->atom.size;
        size_t cursor = 0;
        while (cursor < sequenceSize)
        {
          if (sequenceSize - cursor < sizeof(LV2_Atom_Event))
            break;
          const auto* ev = reinterpret_cast<const LV2_Atom_Event*>(sequenceBytes + cursor);
          const uint64_t paddedBody = (uint64_t(ev->body.size) + 7u) & ~uint64_t(7u);
          const uint64_t eventSize = uint64_t(sizeof(LV2_Atom_Event)) + paddedBody;
          if (eventSize > sequenceSize - cursor)
            break;

          if (ev->time.frames >= offset && ev->time.frames < offset + frames && ev->body.type == self->midiEvent
              && ev->body.size >= 1 && ev->body.size <= 4)
          {
            const auto* bytes = static_cast<const uint8_t*>(LV2_ATOM_BODY_CONST(&ev->body));
            we.eng.queueMidi(bytes, ev->body.size, int(ev->time.frames - offset));
          }
          cursor += size_t(eventSize);
        }
      }

      if (!we.process(frames))
        lv2ClearOutputs(*self, frames, offset);
    }
  }
  catch (...)
  {
    lv2ClearOutputs(*self, nframes);
  }
}

void lv2Deactivate(LV2_Handle handle)
{
  auto* self = static_cast<Lv2Instance*>(handle);
  if (!self || !self->active)
    return;
  self->active = false;
  if (!stopProcessing(self->engine.loaded))
    fprintf(stderr, "VoLum.lv2 : erreur pendant la desactivation\n");
}

// MARK: the state (issue #15)

/** The whole state as one atom:Chunk property - the bytes a VST3 host writes
 *  into a session, so an LV2 session and a VST3 session carry the same thing. */
LV2_State_Status lv2Save(LV2_Handle handle, LV2_State_Store_Function store, LV2_State_Handle h,
                         uint32_t flags, const LV2_Feature* const* features)
{
  (void)flags;
  (void)features;

  auto* self = static_cast<Lv2Instance*>(handle);

  if (!self || !store || !self->stateProperty || !self->atomChunk)
    return LV2_STATE_ERR_UNKNOWN;

  try
  {
    std::vector<uint8_t> state;

    if (!self->engine.saveState(state) || state.empty())
      return LV2_STATE_ERR_UNKNOWN;

    return store(h, self->stateProperty, state.data(), state.size(), self->atomChunk, LV2_STATE_IS_POD);
  }
  catch (...)
  {
    return LV2_STATE_ERR_UNKNOWN;
  }
}

/** Nothing stored (a host resetting with an empty map) is not an error: the
 *  plug-in stays where its defaults put it. */
LV2_State_Status lv2Restore(LV2_Handle handle, LV2_State_Retrieve_Function retrieve, LV2_State_Handle h,
                            uint32_t flags, const LV2_Feature* const* features)
{
  (void)flags;
  (void)features;

  auto* self = static_cast<Lv2Instance*>(handle);

  if (!self || !retrieve || !self->stateProperty)
    return LV2_STATE_ERR_UNKNOWN;

  size_t size = 0;
  uint32_t type = 0, valueFlags = 0;
  const void* value = retrieve(h, self->stateProperty, &size, &type, &valueFlags);

  if (!value || size == 0)
    return LV2_STATE_SUCCESS;

  if (type != self->atomChunk)
    return LV2_STATE_ERR_BAD_TYPE;

  try
  {
    return self->engine.loadState(value, size) ? LV2_STATE_SUCCESS : LV2_STATE_ERR_UNKNOWN;
  }
  catch (...)
  {
    return LV2_STATE_ERR_UNKNOWN;
  }
}

LV2_State_Interface gLv2StateInterface = {lv2Save, lv2Restore};

void lv2Cleanup(LV2_Handle handle)
{
  auto* self = static_cast<Lv2Instance*>(handle);

  if (!self)
    return;

  self->engine.close();
  delete self;
}

const void* lv2ExtensionData(const char* uri)
{
  if (uri && std::strcmp(uri, LV2_STATE__interface) == 0)
    return &gLv2StateInterface;

  return nullptr;
}

constexpr unsigned int kAudioPorts = 4; // 2 in, 2 out
constexpr unsigned int kMidiPort = 1;

/** The port count the TTL declares: audio, then one control port per parameter,
 *  then the MIDI atom port. The wrapper and the TTL generator derive this from
 *  the same enumeration, so they cannot disagree. */
unsigned int lv2PortCount(size_t paramCount) { return kAudioPorts + unsigned(paramCount) + kMidiPort; }

LV2_Descriptor gDescriptor = {};

} // namespace

extern "C" LV2_SYMBOL_EXPORT
const LV2_Descriptor* lv2_descriptor(uint32_t index)
{
  if (index != 0)
    return nullptr;

  static std::once_flag once;
  try
  {
    std::call_once(once, []() {
      gDescriptor.URI = kPluginUri;
      gDescriptor.instantiate = lv2Instantiate;
      gDescriptor.connect_port = lv2ConnectPort;
      gDescriptor.activate = lv2Activate;
      gDescriptor.run = lv2Run;
      gDescriptor.deactivate = lv2Deactivate;
      gDescriptor.cleanup = lv2Cleanup;
      gDescriptor.extension_data = lv2ExtensionData;
    });
  }
  catch (...)
  {
    return nullptr;
  }

  return &gDescriptor;
}

/** What the TTL generator and the check tool need without instantiating: the
 *  port count for a given parameter count, agreed here so no caller guesses. */
extern "C" LV2_SYMBOL_EXPORT
unsigned int volum_lv2_port_count(unsigned int paramCount)
{
  return lv2PortCount(paramCount);
}
