#pragma once
//  Taken and refactored from ofxVstHostPluginLoader.h
//  https://github.com/Meach/ofxVstHost

#include <Vst/vst-compat.hpp>

#include <string>
#include <vector>

namespace vst
{
using PluginEntryProc = AEffect* (*)(audioMasterCallback audioMaster);

struct Module
{
  std::string path;
  void* module{};

  Module(std::string fileName);
  ~Module();
  PluginEntryProc getMain();

  int use_count{};
};

/**
 * @brief Calls the entry point of a plug-in.
 *
 * A VST 2 shell holds several plug-ins in one file. Its entry point asks the
 * host for audioMasterCurrentId, before there is any effect, to know which one
 * to create: 0 creates the shell itself, which lists the others through
 * effShellGetNextPlugin, and the ID of one of them creates that one. While the
 * entry point runs, requestedShellPlugin() is the ID asked for here, which the
 * host callback answers with.
 */
AEffect* instantiate(
    PluginEntryProc main, audioMasterCallback callback, int32_t shellPlugin = 0);

//! The plug-in of a shell being created on this thread, 0 for none
int32_t requestedShellPlugin() noexcept;

//! The plug-ins of a shell, as effShellGetNextPlugin lists them
struct ShellPlugin
{
  int32_t id{};
  std::string name;
};
std::vector<ShellPlugin> listShellPlugins(AEffect& shell);

#if defined(__APPLE__)
static const constexpr auto default_filter = "*.vst *.dylib *.component";
#elif defined(__linux__)
static const constexpr auto default_filter = "*.so";
#elif defined(_WIN32)
static const constexpr auto default_filter = "*.dll";
#else
static const constexpr auto default_path = "";
static const constexpr auto default_filter = "";
#endif
}
