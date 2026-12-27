#include "VoLumLinuxGlPolicy.h"

#include "third_party/doctest.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

// Mesa's llvmpipe software rasterizer defaults LP_NUM_THREADS to every CPU core,
// and a 60 Hz repaint then saturates the machine and starves the SCHED_FIFO audio
// thread. The standalone answers with a process-wide constructor that caps the
// thread count to one before GLX starts - unless the caller configured the
// variable itself. Hardware drivers ignore the variable, so the cap is a no-op
// there. Upstream shipped the same policy with 1.4.0; the port keeps it wired
// into volum-app only, never into the plugin a DAW loads.

TEST_CASE("Linux GL policy: the llvmpipe default applies only to an unset LP_NUM_THREADS")
{
  CHECK(std::string(volum::linux_gl::kLlvmpipeThreadsEnvVar) == "LP_NUM_THREADS");
  CHECK(std::string(volum::linux_gl::kDefaultLlvmpipeThreads) == "1");
  CHECK(volum::linux_gl::ShouldSetDefaultLlvmpipeThreads(nullptr));
  CHECK(volum::linux_gl::ShouldSetDefaultLlvmpipeThreads(""));
  CHECK_FALSE(volum::linux_gl::ShouldSetDefaultLlvmpipeThreads("1"));
  CHECK_FALSE(volum::linux_gl::ShouldSetDefaultLlvmpipeThreads("2"));
  CHECK_FALSE(volum::linux_gl::ShouldSetDefaultLlvmpipeThreads("4"));
  CHECK_FALSE(volum::linux_gl::ShouldSetDefaultLlvmpipeThreads("0"));
}

namespace
{
std::string ReadRepoText(const char* relPath)
{
  const auto root = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
  std::ifstream in(root / relPath, std::ios::binary);
  REQUIRE(in.good());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}
} // namespace

TEST_CASE("Linux GL policy: the standalone sets it before main, the VST3 never does")
{
  // The constructor runs before main() and before GLX starts, so the screen
  // creation observes the cap.
  const std::string initCpp = ReadRepoText("NeuralAmpModeler/projects/linux/VoLumLinuxAppInit.cpp");
  CHECK(initCpp.find("__attribute__((constructor))") != std::string::npos);
  CHECK(initCpp.find("ShouldSetDefaultLlvmpipeThreads(std::getenv(volum::linux_gl::kLlvmpipeThreadsEnvVar))")
        != std::string::npos);
  CHECK(initCpp.find("::setenv(volum::linux_gl::kLlvmpipeThreadsEnvVar, volum::linux_gl::kDefaultLlvmpipeThreads, 1)")
        != std::string::npos);

  // The fork's build wires the init into volum-app alone: exactly one mention in
  // the CMake, inside the app section, after the app target exists - and the
  // plugin sources list (what volum-vst3 compiles) stays clean of a process-wide
  // env mutation a host DAW never asked for.
  const std::string cmake = ReadRepoText("NeuralAmpModeler/linux/CMakeLists.txt");
  const auto appLine = cmake.find("VoLumLinuxAppInit.cpp");
  REQUIRE(appLine != std::string::npos);
  CHECK(cmake.find("VoLumLinuxAppInit.cpp", appLine + 1) == std::string::npos);
  const auto appConfigure = cmake.find("volum_configure_alsa_host(volum-app");
  REQUIRE(appConfigure != std::string::npos);
  CHECK(appLine > appConfigure);

  const auto pluginSources = cmake.find("set(VOLUM_PLUGIN_SOURCES");
  REQUIRE(pluginSources != std::string::npos);
  CHECK(appLine > pluginSources);
}
