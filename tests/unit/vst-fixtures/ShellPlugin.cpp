// A VST 2 shell, as lsp-plugins.so or WaveShell: several plug-ins in one file.
// Its VSTPluginMain asks the host, before there is any effect, which plug-in
// to create (audioMasterCurrentId with a null effect). 0 creates the shell,
// which lists its plug-ins through effShellGetNextPlugin; one of their IDs
// creates that plug-in.
//
// Its plug-ins differ, so that a host that creates the wrong one is seen:
//  - "Shell One" (sSh1), an effect with 1 parameter, at 0.25;
//  - "Shell Two" (sSh2), an instrument with 3 parameters, at 0.5, that takes
//    MIDI events.
// Each one keeps the values it is set to, and returns them.
//
// Built with SCORE_TEST_VST_NOT_A_SHELL, it asks for its ID in the same way
// but is "Shell One" as a plain effect when the host answers 0.
//
// SCORE_TEST_VST_LOAD_MS in the environment is how long its VSTPluginMain takes,
// in milliseconds.

#include <Vst/vst-compat.hpp>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <thread>

namespace
{
constexpr int32_t first_id = "sSh1"_4c;
constexpr int32_t second_id = "sSh2"_4c;

struct shell
{
  AEffect effect{};
  int next{};
};

intptr_t shell_dispatcher(AEffect* e, int32_t op, int32_t, intptr_t, void* ptr, float)
{
  auto& self = *static_cast<shell*>(e->object);
  switch(op)
  {
    case effGetPlugCategory:
      return kPlugCategShell;
    case effShellGetNextPlugin: {
      const int32_t ids[] = {first_id, second_id};
      if(self.next >= 2)
        return 0;
      std::strcpy(static_cast<char*>(ptr), self.next == 0 ? "Shell One" : "Shell Two");
      return ids[self.next++];
    }
    case effClose:
      delete &self;
      return 0;
  }
  return 0;
}

struct plugin
{
  AEffect effect{};
  float params[3]{};
};

plugin& self(AEffect* e)
{
  return *static_cast<plugin*>(e->object);
}

intptr_t effect_dispatcher(AEffect* e, int32_t op, int32_t, intptr_t, void* ptr, float)
{
  const bool second = e->uniqueID == second_id;
  switch(op)
  {
    case effGetPlugCategory:
      return second ? kPlugCategSynth : kPlugCategEffect;
    case effGetProductString:
      std::strcpy(static_cast<char*>(ptr), second ? "Shell Two" : "Shell One");
      return 1;
    case effGetVendorString:
      std::strcpy(static_cast<char*>(ptr), "score tests");
      return 1;
    case effCanDo:
      return second && ptr
                     && std::string_view{static_cast<const char*>(ptr)}
                            == "receiveVstMidiEvent"
                 ? 1
                 : 0;
    case effClose:
      delete &self(e);
      return 0;
  }
  return 0;
}

void set_parameter(AEffect* e, int32_t i, float v)
{
  if(i >= 0 && i < e->numParams)
    self(e).params[i] = v;
}
float get_parameter(AEffect* e, int32_t i)
{
  return i >= 0 && i < e->numParams ? self(e).params[i] : 0.f;
}

void process(AEffect*, float**, float**, int32_t) { }
}

#if defined(_WIN32)
#define SCORE_TEST_VST_EXPORT __declspec(dllexport)
#else
#define SCORE_TEST_VST_EXPORT __attribute__((visibility("default")))
#endif

extern "C" SCORE_TEST_VST_EXPORT AEffect* VSTPluginMain(audioMasterCallback master)
{
  if(!master(nullptr, audioMasterVersion, 0, 0, nullptr, 0.f))
    return nullptr;

  if(const char* ms = std::getenv("SCORE_TEST_VST_LOAD_MS"))
    std::this_thread::sleep_for(std::chrono::milliseconds{std::atoi(ms)});

  auto id = static_cast<int32_t>(master(nullptr, audioMasterCurrentId, 0, 0, nullptr, 0.f));
#if defined(SCORE_TEST_VST_NOT_A_SHELL)
  if(id == 0)
    id = first_id;
#endif
  if(id == 0)
  {
    auto* s = new shell;
    s->effect.magic = kEffectMagic;
    s->effect.dispatcher = shell_dispatcher;
    s->effect.object = s;
    return &s->effect;
  }
  if(id != first_id && id != second_id)
    return nullptr;

  const bool second = id == second_id;
  auto* p = new plugin;
  auto* e = &p->effect;
  e->object = p;
  e->magic = kEffectMagic;
  e->dispatcher = effect_dispatcher;
  e->processReplacing = process;
  e->setParameter = set_parameter;
  e->getParameter = get_parameter;
  e->numInputs = second ? 0 : 2;
  e->numOutputs = 2;
  e->numParams = second ? 3 : 1;
  e->flags = effFlagsCanReplacing | (second ? effFlagsIsSynth : 0);
  e->uniqueID = id;
  for(auto& v : p->params)
    v = second ? 0.5f : 0.25f;
  return e;
}
