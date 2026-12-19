#include <Vst/Loader.hpp>

#include <score/tools/PuppetClient.hpp>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <set>

#if defined(_MSC_VER)
#include <boost/asio/impl/src.hpp>
#endif

// https://svn.boost.org/trac10/ticket/3605
#if defined(_MSC_VER)
#include <boost/asio/detail/winsock_init.hpp>
#pragma warning(push)
#pragma warning(disable : 4073)
#pragma init_seg(lib)
boost::asio::detail::winsock_init<2, 2>::manual manual_winsock_init;
#pragma warning(pop)
#elif defined(_WIN32)
#include <boost/asio/detail/winsock_init.hpp>
#endif

#if !defined(__cpp_exceptions)
#include <boost/throw_exception.hpp>
namespace boost
{
void throw_exception(std::exception const& e)
{
  std::terminate();
}
void throw_exception(std::exception const& e, boost::source_location const& loc)
{
  std::terminate();
}
}
#endif

intptr_t vst_host_callback(
    AEffect* effect, int32_t opcode, int32_t index, intptr_t value, void* ptr, float opt)
{
  intptr_t result = 0;

  switch(opcode)
  {
    case audioMasterGetTime: {
      static VstTimeInfo time;
      time.samplePos = 0.;
      time.sampleRate = 44100.;
      time.nanoSeconds = 0.;
      time.ppqPos = 0.;
      time.tempo = 120.;
      time.barStartPos = 0.;
      time.cycleStartPos = 0.;
      time.cycleEndPos = 0.;
      time.timeSigNumerator = 4;
      time.timeSigDenominator = 4;
      time.smpteOffset = 0;
      time.smpteFrameRate = 0;
      time.samplesToNextClock = 512;
      time.flags = kVstNanosValid | kVstPpqPosValid | kVstTempoValid | kVstBarsValid
                   | kVstTimeSigValid | kVstClockValid;
      result = reinterpret_cast<intptr_t>(&time);
      break;
    }
    case audioMasterSizeWindow:
      result = 1;
      break;
    case audioMasterNeedIdle:
      break;
    case audioMasterIdle:
      break;
    case audioMasterCurrentId:
      // A shell (lsp-plugins) asks it from VSTPluginMain, before there is an
      // effect, to know which of its plug-ins to create: 0 is the shell itself
      if(auto id = vst::requestedShellPlugin())
        result = id;
      else
        result = effect ? effect->uniqueID : 0;
      break;
    case audioMasterUpdateDisplay:
      break;
    case audioMasterAutomate:
      break;
    case audioMasterProcessEvents:
      break;
    case audioMasterIOChanged:
      break;
    case audioMasterGetInputLatency:
      break;
    case audioMasterGetOutputLatency:
      break;
    case audioMasterVersion:
      result = kVstVersion;
      break;
    case audioMasterGetSampleRate:
      result = 44100;
      break;
    case audioMasterGetBlockSize:
      result = 512;
      break;
    case audioMasterGetCurrentProcessLevel:
      result = kVstProcessLevelUser;
      break;
    case audioMasterGetAutomationState:
      result = kVstAutomationUnsupported;
      break;
    case audioMasterGetLanguage:
      result = kVstLangEnglish;
      break;
    case audioMasterGetVendorVersion:
      result = 1;
      break;
    case audioMasterGetVendorString:
      std::copy_n("ossia", 6, static_cast<char*>(ptr));
      result = 1;
      break;
    case audioMasterGetProductString:
      std::copy_n("score", 6, static_cast<char*>(ptr));
      result = 1;
      break;
    case audioMasterBeginEdit:
      break;
    case audioMasterEndEdit:
      break;
    case audioMasterOpenFileSelector:
      break;
    case audioMasterCloseFileSelector:
      break;
    case audioMasterCanDo: {
      static const std::set<std::string_view> supported{
          HostCanDos::canDoSendVstEvents,
          HostCanDos::canDoSendVstMidiEvent,
          HostCanDos::canDoSendVstTimeInfo,
          HostCanDos::canDoSendVstMidiEventFlagIsRealtime,
          HostCanDos::canDoSizeWindow,
          HostCanDos::canDoHasCockosViewAsConfig};
      if(supported.find(static_cast<const char*>(ptr)) != supported.end())
        result = 1;
      break;
    }
  }
  return result;
}

static std::string getString(AEffect* fx, AEffectOpcodes op, int param)
{
  char paramName[512] = {0};
  fx->dispatcher(fx, op, param, 0, paramName, 0.f);
  return paramName;
}

//! What the library lists of a plug-in, as JSON members
static std::string describe(AEffect* p)
{
  using score::puppet::json_escape;
  return fmt::format(
      R"_("Controls":{},"Author":"{}","PrettyName":"{}","Version":"{}","Synth":{})_",
      p->numParams, json_escape(getString(p, effGetVendorString, 0)),
      json_escape(getString(p, effGetProductString, 0)),
      json_escape(getString(p, effGetVendorVersion, 0)), bool(p->flags & effFlagsIsSynth));
}

std::string load_vst(const std::string& path, int id, const std::string& token)
{
  using score::puppet::json_escape;
  auto error_json = [&](std::string err) {
    return fmt::format(
        R"_({{"Path":"{}","Request":{},"Token":"{}","Error":"{}"}})_",
        json_escape(path), id, json_escape(token), json_escape(err));
  };

  try
  {
#if defined(_WIN32)
    const bool isFile = std::filesystem::exists(score::utf8_to_path(path));
#else
    const bool isFile = std::filesystem::exists(path);
#endif
    if(!isFile)
    {
      std::cerr << "Invalid path: " << path << std::endl;
      return error_json("Invalid path");
    }

    vst::Module plugin{path};

    auto main = plugin.getMain();
    if(!main)
      return error_json("No VST entry point");

    auto p = vst::instantiate(main, vst_host_callback);
    if(!p)
      return error_json("No VST entry point");

    if(p->dispatcher(p, effGetPlugCategory, 0, 0, nullptr, 0.f) != kPlugCategShell)
    {
      auto str = fmt::format(
          R"_({{
"UniqueID":{},
{},
"Path":"{}",
"Request":{},
"Token":"{}"
}})_",
          p->uniqueID, describe(p), json_escape(path), id, json_escape(token));

      p->dispatcher(p, AEffectOpcodes::effClose, 0, 0, nullptr, 0.f);
      return str;
    }

    // A shell: several plug-ins in one file, each created by asking for its ID
    const auto plugins = vst::listShellPlugins(*p);
    p->dispatcher(p, AEffectOpcodes::effClose, 0, 0, nullptr, 0.f);
    if(plugins.empty())
      return error_json("VST 2 shell without plug-ins");

    // Each one is created to know what it is. A shell of hundreds of heavy
    // plug-ins may take longer than the scan may: past this, the others are
    // listed by name only, and are known once created.
    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + std::chrono::seconds(15);

    std::string list;
    list.reserve(plugins.size() * 160);
    for(const auto& [sub_id, sub_name] : plugins)
    {
      std::string desc;
      if(clock::now() < deadline)
      {
        if(auto sub = vst::instantiate(main, vst_host_callback, sub_id))
        {
          desc = describe(sub);
          sub->dispatcher(sub, AEffectOpcodes::effClose, 0, 0, nullptr, 0.f);
        }
        else
        {
          // Listed but cannot be created: not offered
          continue;
        }
      }
      else
      {
        desc = fmt::format(
            R"_("Controls":0,"Author":"","PrettyName":"{}","Version":"","Synth":false)_",
            json_escape(sub_name));
      }

      if(!list.empty())
        list += ",\n";
      list += fmt::format(
          R"_({{"UniqueID":{},"ShellName":"{}",{}}})_", sub_id, json_escape(sub_name),
          desc);
    }

    return fmt::format(
        R"_({{
"UniqueID":{},
"Shell":[
{}
],
"Path":"{}",
"Request":{},
"Token":"{}"
}})_",
        0, list, json_escape(path), id, json_escape(token));
  }
  catch(const std::runtime_error& e)
  {
    std::cerr << e.what() << std::endl;
    return error_json(e.what());
  }
  catch(...)
  {
    return error_json("Unknown exception");
  }
}

void init_invisible_window();
int main(int argc, char** argv)
{
  init_invisible_window();

  return score::puppet::puppet_main(
      argc, argv, 37587, "vstpuppet", true, 30, true,
      [](const std::string& path, int id, const std::string& token) {
    return load_vst(path, id, token);
      });
}

#include <score/tools/WinMainToMain.hpp>
