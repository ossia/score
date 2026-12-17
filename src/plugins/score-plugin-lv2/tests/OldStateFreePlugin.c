// An LV2 plug-in written before state:freePath existed: it frees the paths
// the host's map_path hands it with free(), as lv2/state.h then said to.
#include <lv2/core/lv2.h>
#include <lv2/state/state.h>

#include <stdlib.h>
#include <string.h>

#define OLD_STATE_FREE_URI "urn:ossia:test:old-state-free"

// The paths received, for the test to check who allocated them.
static const void* received[8];
static int n_received;

LV2_SYMBOL_EXPORT int old_state_free_received(const void* const** out)
{
  *out = received;
  return n_received;
}

static void release(char* path)
{
  if(n_received < 8)
    received[n_received++] = path;
  free(path);
}

static LV2_Handle instantiate(
    const LV2_Descriptor* d, double rate, const char* bundle,
    const LV2_Feature* const* features)
{
  (void)d; (void)rate; (void)bundle; (void)features;
  return calloc(1, 16);
}

static void connect_port(LV2_Handle h, uint32_t port, void* data)
{
  (void)h; (void)port; (void)data;
}

static void run(LV2_Handle h, uint32_t n)
{
  (void)h; (void)n;
}

static void cleanup(LV2_Handle h)
{
  free(h);
}

static const LV2_State_Map_Path* map_path(const LV2_Feature* const* features)
{
  for(int i = 0; features && features[i]; i++)
    if(!strcmp(features[i]->URI, LV2_STATE__mapPath))
      return (const LV2_State_Map_Path*)features[i]->data;
  return NULL;
}

static LV2_State_Status save(
    LV2_Handle h, LV2_State_Store_Function store, LV2_State_Handle sh,
    uint32_t flags, const LV2_Feature* const* features)
{
  (void)h; (void)store; (void)sh; (void)flags;
  const LV2_State_Map_Path* mp = map_path(features);
  if(!mp)
    return LV2_STATE_ERR_NO_FEATURE;
  release(mp->abstract_path(mp->handle, "/tmp/ossia-old-state-free.wav"));
  release(mp->absolute_path(mp->handle, "ossia-old-state-free.wav"));
  return LV2_STATE_SUCCESS;
}

static LV2_State_Status restore(
    LV2_Handle h, LV2_State_Retrieve_Function retrieve, LV2_State_Handle sh,
    uint32_t flags, const LV2_Feature* const* features)
{
  (void)h; (void)retrieve; (void)sh; (void)flags;
  const LV2_State_Map_Path* mp = map_path(features);
  if(!mp)
    return LV2_STATE_ERR_NO_FEATURE;
  release(mp->absolute_path(mp->handle, "ossia-old-state-free.wav"));
  return LV2_STATE_SUCCESS;
}

static const void* extension_data(const char* uri)
{
  static const LV2_State_Interface state = {save, restore};
  return !strcmp(uri, LV2_STATE__interface) ? &state : NULL;
}

static const LV2_Descriptor descriptor
    = {OLD_STATE_FREE_URI, instantiate, connect_port, NULL, run, NULL, cleanup,
       extension_data};

LV2_SYMBOL_EXPORT const LV2_Descriptor* lv2_descriptor(uint32_t index)
{
  return index == 0 ? &descriptor : NULL;
}
