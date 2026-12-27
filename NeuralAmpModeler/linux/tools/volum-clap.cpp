/*
 ==============================================================================

 The CLAP surface (issue #9). The same engine as the LV2 wrapper, behind the
 format's C API: the entry point, a one-plug-in factory, and the process loop
 that walks the host's frames in block-sized chunks - two audio in, two audio
 out, the events the host hands over decoded to VST3 events and parameter
 changes, nothing more.

 The parameter ids a host sees are the VST3 ids themselves (the ones the
 block's inputParameterChanges carry), so CLAP_EVENT_PARAM_VALUE needs no
 translation: the id goes straight into queueParamChange. Normalized 0..1
 everywhere, like the LV2 control ports.

 Not here: the GUI (CLAP has no GUI on Linux in iPlug2's tree, issue #12's
 platform question).

 ==============================================================================
*/

#include "wrapper-support.h"

#include "clap/clap.h"
#include "clap/ext/state.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>

namespace volumlinux
{
void initClapSurfaces();
}

namespace
{

using namespace volumlinux;

/** The block the engine is set up for, the same chunking rule as the LV2 run(). */
constexpr unsigned int kMaxBlockFrames = 512;

struct ClapInstance
{
  WrapperEngine engine;
  bool active = false;
  bool processing = false;
};

ClapInstance* selfOf(const clap_plugin_t* plugin)
{
  return plugin && plugin->plugin_data ? static_cast<ClapInstance*>(plugin->plugin_data) : nullptr;
}

// MARK: the plug-in

bool clapInit(const clap_plugin* plugin)
{
  auto* self = selfOf(plugin);

  if (!self)
    return false;

  try
  {
    std::string err;
    const int status = self->engine.open(48000.0, kMaxBlockFrames, err, false);
    if (status != kLoadOk)
    {
      fprintf(stderr, "VoLum.clap : %s\n", err.c_str());
      return false;
    }
    return true;
  }
  catch (...)
  {
    self->engine.close();
    fprintf(stderr, "VoLum.clap : echec de l'initialisation\n");
    return false;
  }
}

void clapDestroy(const clap_plugin* plugin)
{
  if (!plugin)
    return;

  auto* self = selfOf(plugin);
  try
  {
    if (self)
      self->engine.close();
  }
  catch (...)
  {
    fprintf(stderr, "VoLum.clap : erreur pendant la destruction\n");
  }
  delete self;
  delete plugin;
}

bool clapActivate(const clap_plugin* plugin, double rate, uint32_t minFrames, uint32_t maxFrames)
{
  auto* self = selfOf(plugin);
  if (!self || self->active || !(rate > 0.0) || maxFrames == 0)
    return false;

  (void)minFrames;
  const unsigned int frames = std::min(uint32_t(kMaxBlockFrames), maxFrames);
  if (!startProcessing(self->engine.loaded, rate, int(frames), true, false))
    return false;

  try
  {
    self->engine.eng.setup(self->engine.loaded, frames);
    self->engine.eng.data.inputParameterChanges = &self->engine.paramChanges;
    self->active = true;
    return true;
  }
  catch (...)
  {
    stopProcessing(self->engine.loaded);
    return false;
  }
}

void clapStopProcessing(const clap_plugin* plugin);

void clapDeactivate(const clap_plugin* plugin)
{
  auto* self = selfOf(plugin);
  if (!self)
    return;

  clapStopProcessing(plugin);
  if (!self->active)
    return;
  self->active = false;
  if (self->engine.loaded.component
      && self->engine.loaded.component->setActive(0) != sdk::kResultOk)
    fprintf(stderr, "VoLum.clap : erreur pendant la desactivation\n");
}

bool clapStartProcessing(const clap_plugin* plugin)
{
  auto* self = selfOf(plugin);
  if (!self || !self->active || !self->engine.loaded.processor)
    return false;
  if (self->processing)
    return true;
  if (self->engine.loaded.processor->setProcessing(1) != sdk::kResultOk)
    return false;
  self->processing = true;
  return true;
}

void clapStopProcessing(const clap_plugin* plugin)
{
  auto* self = selfOf(plugin);
  if (!self || !self->processing)
    return;
  self->processing = false;
  if (self->engine.loaded.processor
      && self->engine.loaded.processor->setProcessing(0) != sdk::kResultOk)
    fprintf(stderr, "VoLum.clap : erreur pendant l'arret du traitement\n");
}

void clapReset(const clap_plugin*) {}

/** Walk the host's event list once per chunk, keeping what falls inside it: a
 *  parameter value goes into the block's parameter changes, a note or a MIDI
 *  message into the block's events - the same two paths the VST3 host uses. */
void clapQueueChunkEvents(ClapInstance& self, const clap_input_events_t* events, unsigned int offset,
                          unsigned int frames)
{
  WrapperEngine& we = self.engine;
  if (!events || !events->size || !events->get)
    return;
  const uint32_t count = events->size(events);

  for (uint32_t i = 0; i < count; ++i)
  {
    const auto* header = events->get(events, i);
    if (!header || header->space_id != CLAP_CORE_EVENT_SPACE_ID)
      continue;

    if (header->time < offset || header->time >= offset + frames)
      continue;

    const int eventOffset = int(header->time - offset);

    switch (header->type)
    {
      case CLAP_EVENT_PARAM_VALUE:
      {
        if (header->size < sizeof(clap_event_param_value_t))
          break;
        const auto* ev = reinterpret_cast<const clap_event_param_value_t*>(header);
        if (std::isfinite(ev->value) && ev->value >= 0.0 && ev->value <= 1.0)
          we.queueParamChange(vst::ParamID(ev->param_id), ev->value, eventOffset);
        break;
      }
      case CLAP_EVENT_NOTE_ON:
      {
        if (header->size < sizeof(clap_event_note_t))
          break;
        const auto* ev = reinterpret_cast<const clap_event_note_t*>(header);
        const uint8_t channel = ev->channel >= 0 && ev->channel <= 15 ? uint8_t(ev->channel) : 0;
        const uint8_t bytes[3] = {uint8_t(0x90 | channel), uint8_t(ev->key & 0x7f),
                                  uint8_t(std::min(1.0, std::max(0.0, ev->velocity)) * 127.0)};
        we.eng.queueMidi(bytes, 3, eventOffset);
        break;
      }
      case CLAP_EVENT_NOTE_OFF:
      {
        if (header->size < sizeof(clap_event_note_t))
          break;
        const auto* ev = reinterpret_cast<const clap_event_note_t*>(header);
        const uint8_t channel = ev->channel >= 0 && ev->channel <= 15 ? uint8_t(ev->channel) : 0;
        const uint8_t bytes[3] = {uint8_t(0x80 | channel), uint8_t(ev->key & 0x7f), 0};
        we.eng.queueMidi(bytes, 3, eventOffset);
        break;
      }
      case CLAP_EVENT_MIDI:
      {
        if (header->size < sizeof(clap_event_midi_t))
          break;
        const auto* ev = reinterpret_cast<const clap_event_midi_t*>(header);
        we.eng.queueMidi(ev->data, 3, eventOffset);
        break;
      }
      default:
        break;
    }
  }
}

clap_process_status clapProcess(const clap_plugin* plugin, const clap_process_t* process)
{
  auto* self = selfOf(plugin);

  try
  {
    if (!self || !self->active || !self->processing || !self->engine.loaded.processor || !process)
      return CLAP_PROCESS_ERROR;

    if (!process->audio_inputs || !process->audio_outputs || process->audio_inputs_count < 1
        || process->audio_outputs_count < 1 || !process->audio_inputs[0].data32
        || !process->audio_outputs[0].data32 || process->audio_inputs[0].channel_count < 2
        || process->audio_outputs[0].channel_count < 2 || !process->audio_inputs[0].data32[0]
        || !process->audio_inputs[0].data32[1] || !process->audio_outputs[0].data32[0]
        || !process->audio_outputs[0].data32[1])
      return CLAP_PROCESS_ERROR;

    WrapperEngine& we = self->engine;
    const unsigned int blockFrames = we.eng.blockFrames;
    if (blockFrames == 0)
      return CLAP_PROCESS_ERROR;

    for (unsigned int offset = 0; offset < process->frames_count; offset += blockFrames)
    {
      const unsigned int frames = std::min(blockFrames, process->frames_count - offset);
      we.connectAudio(process->audio_inputs[0].data32, process->audio_outputs[0].data32, offset);
      clapQueueChunkEvents(*self, process->in_events, offset, frames);
      if (!we.process(frames))
        return CLAP_PROCESS_ERROR;
    }

    return CLAP_PROCESS_CONTINUE;
  }
  catch (...)
  {
    return CLAP_PROCESS_ERROR;
  }
}

// MARK: the extensions a host asks for

clap_plugin_params_t gParamsExt = {};
clap_plugin_audio_ports_t gAudioPortsExt = {};

uint32_t clapParamCount(const clap_plugin* plugin)
{
  auto* self = selfOf(plugin);
  return self ? uint32_t(self->engine.params.size()) : 0;
}

bool clapParamGetInfo(const clap_plugin* plugin, uint32_t index, clap_param_info_t* info)
{
  auto* self = selfOf(plugin);

  if (!self || index >= self->engine.params.size() || !info)
    return false;

  const WrapperParam& p = self->engine.params[index];
  std::memset(info, 0, sizeof(*info));
  info->id = clap_id(p.id);
  info->flags = CLAP_PARAM_IS_AUTOMATABLE;
  info->cookie = nullptr;
  std::strncpy(info->name, p.name.c_str(), CLAP_NAME_SIZE - 1);
  info->min_value = 0.0;
  info->max_value = 1.0;
  info->default_value = p.defaultValue;
  return true;
}

bool clapParamGetValue(const clap_plugin* plugin, clap_id paramId, double* outValue)
{
  auto* self = selfOf(plugin);

  if (!self || !self->engine.loaded.controller || !outValue)
    return false;

  *outValue = self->engine.loaded.controller->getParamNormalized(vst::ParamID(paramId));
  return true;
}

bool clapParamValueToText(const clap_plugin*, clap_id, double value, char* buffer, uint32_t capacity)
{
  if (!buffer || capacity == 0 || !std::isfinite(value))
    return false;

  std::snprintf(buffer, capacity, "%.3f", value);
  return true;
}

bool clapParamTextToValue(const clap_plugin*, clap_id, const char* text, double* outValue)
{
  if (!text || !outValue)
    return false;

  char* end = nullptr;
  errno = 0;
  const double value = std::strtod(text, &end);
  if (end == text || !end || *end != '\0' || errno == ERANGE || !std::isfinite(value) || value < 0.0
      || value > 1.0)
    return false;
  *outValue = value;
  return true;
}

/** CLAP flushes parameter changes on the main thread while audio is stopped.
 *  Apply them directly to the controller; calling process(0) here would violate
 *  the VST3 processing state and would not deliver a real-time block. */
void clapParamFlush(const clap_plugin* plugin, const clap_input_events_t* in, const clap_output_events_t*)
{
  auto* self = selfOf(plugin);
  if (!self || !self->engine.loaded.controller || !in || !in->size || !in->get)
    return;

  const uint32_t count = in->size(in);
  for (uint32_t i = 0; i < count; ++i)
  {
    const auto* header = in->get(in, i);
    if (!header || header->space_id != CLAP_CORE_EVENT_SPACE_ID || header->type != CLAP_EVENT_PARAM_VALUE
        || header->size < sizeof(clap_event_param_value_t))
      continue;

    const auto* ev = reinterpret_cast<const clap_event_param_value_t*>(header);
    if (!std::isfinite(ev->value) || ev->value < 0.0 || ev->value > 1.0)
      continue;
    if (self->engine.loaded.controller->setParamNormalized(vst::ParamID(ev->param_id), ev->value) != sdk::kResultOk)
      fprintf(stderr, "VoLum.clap : changement de parametre refuse (id %u)\n", unsigned(ev->param_id));
  }
}

// MARK: the state (issue #15)

/** The whole state as one byte stream - the same bytes a VST3 host writes into
 *  a session, so a CLAP session and a VST3 session carry the same thing. */
int64_t clapStateWrite(const clap_ostream* stream, const void* buffer, uint64_t size)
{
  if (!stream || !stream->ctx || size > uint64_t(INT64_MAX) || (!buffer && size != 0))
    return -1;
  if (size == 0)
    return 0;

  try
  {
    auto* out = static_cast<std::vector<uint8_t>*>(stream->ctx);
    const auto* p = static_cast<const uint8_t*>(buffer);
    out->insert(out->end(), p, p + size);
    return int64_t(size);
  }
  catch (...)
  {
    return -1;
  }
}

bool clapStateSave(const clap_plugin* plugin, const clap_ostream* stream)
{
  auto* self = selfOf(plugin);

  if (!self || !stream || !stream->write)
    return false;

  try
  {
    std::vector<uint8_t> state;
    if (!self->engine.saveState(state) || state.empty() || state.size() > uint64_t(INT64_MAX))
      return false;

    return stream->write(stream, state.data(), state.size()) == int64_t(state.size());
  }
  catch (...)
  {
    return false;
  }
}

int64_t clapStateRead(const clap_istream* stream, void* buffer, uint64_t size)
{
  if (!stream || !stream->ctx || (!buffer && size != 0))
    return -1;
  if (size == 0)
    return 0;

  auto* ctx = static_cast<MemIBStream*>(stream->ctx);
  sdk::int32 got = 0;
  const sdk::int32 want = size > uint64_t(INT32_MAX) ? INT32_MAX : sdk::int32(size);
  ctx->read(buffer, want, &got);
  return int64_t(got);
}

bool clapStateLoad(const clap_plugin* plugin, const clap_istream* stream)
{
  auto* self = selfOf(plugin);

  if (!self || !stream || !stream->read)
    return false;

  try
  {
    MemIBStream state;
    uint8_t buf[4096];

    for (;;)
    {
      const int64_t got = stream->read(stream, buf, sizeof(buf));

      if (got < 0 || uint64_t(got) > sizeof(buf))
        return false;

      if (got == 0)
        break;

      state.bytes.insert(state.bytes.end(), buf, buf + got);
    }

    if (state.bytes.empty())
      return true;

    return self->engine.loadState(state.bytes.data(), state.bytes.size());
  }
  catch (...)
  {
    return false;
  }
}

clap_plugin_state_t gStateExt = {clapStateSave, clapStateLoad};

uint32_t clapAudioPortCount(const clap_plugin*, bool isInput)
{
  (void)isInput;
  return 1;
}

bool clapAudioPortGet(const clap_plugin*, uint32_t index, bool isInput, clap_audio_port_info_t* info)
{
  if (index != 0 || !info)
    return false;

  std::memset(info, 0, sizeof(*info));
  info->id = isInput ? 0 : 1;
  std::strncpy(info->name, isInput ? "Audio In" : "Audio Out", CLAP_NAME_SIZE - 1);
  info->flags = CLAP_AUDIO_PORT_IS_MAIN;
  info->channel_count = 2;
  info->port_type = CLAP_PORT_STEREO;
  info->in_place_pair = CLAP_INVALID_ID;
  return true;
}

const void* clapGetExtension(const clap_plugin*, const char* id)
{
  if (!id)
    return nullptr;

  if (std::strcmp(id, CLAP_EXT_PARAMS) == 0)
    return &gParamsExt;

  if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0)
    return &gAudioPortsExt;

  if (std::strcmp(id, CLAP_EXT_STATE) == 0)
    return &gStateExt;

  return nullptr;
}

clap_plugin_t gPluginTemplate = {};

constexpr const char* kFeatures[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_STEREO, nullptr};

clap_plugin_descriptor_t gDescriptor = {};

clap_plugin_factory_t gFactory = {};

const clap_plugin_t* clapCreatePlugin(const clap_plugin_factory*, const clap_host_t* host, const char* pluginId)
{
  if (!pluginId || std::strcmp(pluginId, kPluginUri) != 0)
    return nullptr;

  ClapInstance* self = nullptr;
  clap_plugin_t* plugin = nullptr;
  try
  {
    self = new (std::nothrow) ClapInstance();
    if (!self)
      return nullptr;
    plugin = new (std::nothrow) clap_plugin_t(gPluginTemplate);
    if (!plugin)
    {
      delete self;
      return nullptr;
    }
    plugin->plugin_data = self;
    (void)host;
    return plugin;
  }
  catch (...)
  {
    delete plugin;
    delete self;
    return nullptr;
  }
}

uint32_t clapPluginCount(const clap_plugin_factory*) { return 1; }

const clap_plugin_descriptor_t* clapPluginDescriptor(const clap_plugin_factory*, uint32_t index)
{
  return index == 0 ? &gDescriptor : nullptr;
}

} // namespace

extern "C" {

// MARK: the entry point

const void* clapGetFactory(const char* factoryId)
{
  if (!factoryId)
    return nullptr;

  // A host may scan without calling init first: the descriptor is filled on
  // the first factory request either way.
  try
  {
    volumlinux::initClapSurfaces();
  }
  catch (...)
  {
    return nullptr;
  }

  if (std::strcmp(factoryId, CLAP_PLUGIN_FACTORY_ID) == 0)
    return &gFactory;

  return nullptr;
}

bool clapEntryInit(const char*) { return true; }

void clapEntryDeinit() {}

// The symbol a host dlsym()s: the struct itself, not a pointer to it. extern
// because a const global would otherwise have internal linkage in C++, and a
// hidden symbol is one no host finds.
extern CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
  CLAP_VERSION_INIT, clapEntryInit, clapEntryDeinit, clapGetFactory,
};

} // extern "C"

namespace volumlinux
{

/** Filled once, on the first call: the descriptors are static, the parameter
 *  surface belongs to an instance. */
void initClapSurfaces()
{
  static std::once_flag once;
  std::call_once(once, []() {
    gDescriptor.clap_version = CLAP_VERSION_INIT;
    gDescriptor.id = kPluginUri;
    gDescriptor.name = kPluginName;
    gDescriptor.vendor = "Lum";
    gDescriptor.url = kPluginUri;
    gDescriptor.version = kPluginVersion;
    gDescriptor.features = kFeatures;

    gPluginTemplate.desc = &gDescriptor;
    gPluginTemplate.init = clapInit;
    gPluginTemplate.destroy = clapDestroy;
    gPluginTemplate.activate = clapActivate;
    gPluginTemplate.deactivate = clapDeactivate;
    gPluginTemplate.start_processing = clapStartProcessing;
    gPluginTemplate.stop_processing = clapStopProcessing;
    gPluginTemplate.reset = clapReset;
    gPluginTemplate.process = clapProcess;
    gPluginTemplate.get_extension = clapGetExtension;
    gPluginTemplate.on_main_thread = [](const clap_plugin*) {};

    gParamsExt.count = clapParamCount;
    gParamsExt.get_info = clapParamGetInfo;
    gParamsExt.get_value = clapParamGetValue;
    gParamsExt.value_to_text = clapParamValueToText;
    gParamsExt.text_to_value = clapParamTextToValue;
    gParamsExt.flush = clapParamFlush;

    gAudioPortsExt.count = clapAudioPortCount;
    gAudioPortsExt.get = clapAudioPortGet;

    gFactory.get_plugin_count = clapPluginCount;
    gFactory.get_plugin_descriptor = clapPluginDescriptor;
    gFactory.create_plugin = clapCreatePlugin;
  });
}

} // namespace volumlinux
