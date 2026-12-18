#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "doctest.h"

namespace
{
std::string ReadRepoFile(const char* relPath)
{
  const auto root = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
  std::ifstream in(root / relPath, std::ios::binary);
  REQUIRE(in.good());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void RequireContains(const std::string& text, const char* needle)
{
  CAPTURE(needle);
  REQUIRE(text.find(needle) != std::string::npos);
}

void RequireDoesNotContain(const std::string& text, const char* needle)
{
  CAPTURE(needle);
  REQUIRE(text.find(needle) == std::string::npos);
}
}

TEST_CASE("Linux wrappers locate the versioned VST3 bundle and respect activation order")
{
  const std::string wrapper = ReadRepoFile("NeuralAmpModeler/linux/tools/wrapper-support.h");
  const std::string host = ReadRepoFile("NeuralAmpModeler/linux/tools/host-support.h");

  RequireContains(wrapper, "constexpr const char* kPluginBundleName = \"VoLum.vst3\";");
  RequireContains(wrapper, "fs::path(home) / \".vst3\" / kPluginBundleName");
  RequireContains(wrapper, "here / kPluginBundleName");
  RequireContains(wrapper, "maxFrames > static_cast<unsigned int>(std::numeric_limits<int>::max())");
  RequireContains(host, "!std::isfinite(rate)");

  const auto setup = host.find("if (setupResult != sdk::kResultOk)");
  const auto active = host.find("L.component->setActive(1)", setup);
  const auto processing = host.find("L.processor->setProcessing(1)", active);
  REQUIRE(setup != std::string::npos);
  REQUIRE(active != std::string::npos);
  REQUIRE(processing != std::string::npos);
  CHECK(setup < active);
  CHECK(active < processing);

  const auto stop = host.find("inline bool stopProcessing(Loaded& L)");
  const auto stopEnd = host.find("/** The editor", stop);
  REQUIRE(stop != std::string::npos);
  REQUIRE(stopEnd != std::string::npos);
  const std::string stopBody = host.substr(stop, stopEnd - stop);
  const auto stopProcessing = stopBody.find("L.processor->setProcessing(0)");
  const auto stopActive = stopBody.find("L.component->setActive(0)");
  REQUIRE(stopProcessing != std::string::npos);
  REQUIRE(stopActive != std::string::npos);
  CHECK(stopProcessing < stopActive);
}

TEST_CASE("CLAP owns its plugin object and validates process buffers and events")
{
  const std::string source = ReadRepoFile("NeuralAmpModeler/linux/tools/volum-clap.cpp");

  RequireContains(source, "delete self;\n  delete plugin;");
  RequireContains(source, "!self->active || !self->processing");
  RequireContains(source, "!process->audio_inputs[0].data32[0]");
  RequireContains(source, "!process->audio_inputs[0].data32[1]");
  RequireContains(source, "!process->audio_outputs[0].data32[0]");
  RequireContains(source, "!process->audio_outputs[0].data32[1]");
  RequireContains(source, "header->space_id != CLAP_CORE_EVENT_SPACE_ID");
  RequireContains(source, "header->size < sizeof(clap_event_param_value_t)");
  RequireContains(source, "header->size < sizeof(clap_event_note_t)");
  RequireContains(source, "header->size < sizeof(clap_event_midi_t)");
  RequireContains(source, "if (blockFrames == 0)");
  RequireContains(source, "std::call_once(once");
  RequireDoesNotContain(source, "self->engine.process(0)");
}

TEST_CASE("CLAP state and parameter boundaries reject invalid input without exceptions escaping")
{
  const std::string source = ReadRepoFile("NeuralAmpModeler/linux/tools/volum-clap.cpp");

  RequireContains(source, "got < 0 || uint64_t(got) > sizeof(buf)");
  RequireContains(source, "!self->engine.saveState(state) || state.empty()");
  RequireContains(source, "size > uint64_t(INT64_MAX)");
  RequireContains(source, "errno == ERANGE || !std::isfinite(value)");
  RequireContains(source, "controller->setParamNormalized");
  RequireContains(source, "catch (...)");
}

TEST_CASE("LV2 requires one complete URID map and silences missing or invalid audio ports")
{
  const std::string source = ReadRepoFile("NeuralAmpModeler/linux/tools/volum-lv2.cpp");

  RequireContains(source, "if (atomSequence && atomChunk && midiEvent && stateProperty)");
  RequireContains(source, "f && *f && !self->haveUridMap");
  RequireContains(source, "!self->audioIn[0] || !self->audioIn[1]");
  RequireContains(source, "!self->audioOut[0] || !self->audioOut[1]");
  RequireContains(source, "if (!std::isfinite(value))");
  RequireContains(source, "self->controlPorts[p] ? *self->controlPorts[p] : float(we.params[p].defaultValue)");
  RequireContains(source, "std::clamp(value, 0.f, 1.f)");
  RequireContains(source, "self->midiIn->atom.type == self->atomSequence");
  RequireContains(source, "if (eventSize > sequenceSize - cursor)");
  RequireContains(source, "lv2ClearOutputs(*self, frames, offset)");
  RequireContains(source, "LV2_STATE_IS_POD)");
  RequireDoesNotContain(source, "LV2_STATE_IS_PORTABLE");
  RequireContains(source, "std::call_once(once");
}

TEST_CASE("Wrapper memory streams guard empty buffers and position overflow")
{
  const std::string source = ReadRepoFile("NeuralAmpModeler/linux/tools/wrapper-support.h");

  RequireContains(source, "if (data && size != 0)");
  RequireContains(source, "(!buffer && numBytes != 0)");
  RequireContains(source, "if (n == 0)");
  RequireContains(source, "n > std::numeric_limits<size_t>::max() - position");
  RequireContains(source, "uint64_t(target) > std::numeric_limits<size_t>::max()");
  RequireContains(source, "uint64_t(position) > uint64_t(std::numeric_limits<sdk::int64>::max())");
  RequireContains(source, "std::numeric_limits<sdk::int64>::min() - offset");
  RequireContains(source, "if (count <= 0)");
  RequireContains(source, "paramChanges.clearQueue();");
  RequireContains(source, "err = \"allocation du bloc audio impossible\"");
  RequireContains(source, "catch (...)");
}
