// A VST 2 shell, as lsp-plugins.so: several plug-ins in one file. Its
// VSTPluginMain asks the host, before there is any effect, which plug-in to
// create (audioMasterCurrentId with a null effect). 0 creates the shell, which
// lists its plug-ins through effShellGetNextPlugin; one of their IDs creates
// that plug-in.
//
// Built with SCORE_TEST_VST_NOT_A_SHELL, it asks for its ID in the same way
// but is a plain effect when the host answers 0.

#include <Vst/vst-compat.hpp>

#include <cstring>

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

intptr_t effect_dispatcher(AEffect* e, int32_t op, int32_t, intptr_t, void* ptr, float)
{
  switch(op)
  {
    case effGetPlugCategory:
      return kPlugCategEffect;
    case effGetProductString:
      std::strcpy(static_cast<char*>(ptr), "Shell One");
      return 1;
    case effClose:
      delete e;
      return 0;
  }
  return 0;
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

  auto* e = new AEffect{};
  e->magic = kEffectMagic;
  e->dispatcher = effect_dispatcher;
  e->processReplacing = process;
  e->numInputs = 2;
  e->numOutputs = 2;
  e->flags = effFlagsCanReplacing;
  e->uniqueID = id;
  return e;
}
