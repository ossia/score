// An LV2 plug-in older than state:freePath free()s the paths lilv's
// map_path returns. lilv is linked into the score executable, so it must
// allocate those strings with the C library's allocator, not the
// executable's (SCORE_ALLOCATOR=snmalloc).
#include <catch2/catch_test_macros.hpp>

#include <lilv/lilv.h>
#include <lv2/state/state.h>
#include <lv2/urid/urid.h>

#include <dlfcn.h>

#include <cstdlib>
#include <string>
#include <vector>

extern "C" bool score_alloc_owns(const void* p) noexcept;

namespace
{
struct urid_table
{
  std::vector<std::string> uris;
  static LV2_URID map(LV2_URID_Map_Handle h, const char* uri)
  {
    auto& self = *static_cast<urid_table*>(h);
    for(std::size_t i = 0; i < self.uris.size(); i++)
      if(self.uris[i] == uri)
        return LV2_URID(i + 1);
    self.uris.emplace_back(uri);
    return LV2_URID(self.uris.size());
  }
  static const char* unmap(LV2_URID_Unmap_Handle h, LV2_URID urid)
  {
    auto& self = *static_cast<urid_table*>(h);
    return urid && urid <= self.uris.size() ? self.uris[urid - 1].c_str() : nullptr;
  }
};
}

TEST_CASE("a pre-freePath LV2 plug-in can free() the paths lilv maps")
{
  urid_table urids;
  LV2_URID_Map map{&urids, &urid_table::map};
  LV2_URID_Unmap unmap{&urids, &urid_table::unmap};
  LilvWorld* world = lilv_world_new();
  REQUIRE(world);
  const std::string bundle = std::string{SCORE_TEST_LV2_BUNDLE} + "/";
  LilvNode* bundle_uri = lilv_new_file_uri(world, nullptr, bundle.c_str());
  lilv_world_load_bundle(world, bundle_uri);

  LilvNode* uri = lilv_new_uri(world, "urn:ossia:test:old-state-free");
  const LilvPlugin* plugin
      = lilv_plugins_get_by_uri(lilv_world_get_all_plugins(world), uri);
  REQUIRE(plugin);
  LilvInstance* instance = lilv_plugin_instantiate(plugin, 48000., nullptr);
  REQUIRE(instance);

  const char* dir = std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp";
  const std::string scratch = std::string{dir} + "/ossia-lv2-old-state-free";

  // The plug-in's save() maps two paths and free()s them.
  LilvState* state = lilv_state_new_from_instance(
      plugin, instance, &map, scratch.c_str(), scratch.c_str(), scratch.c_str(),
      scratch.c_str(), nullptr, nullptr, LV2_STATE_IS_POD, nullptr);
  REQUIRE(state);

  // restore() maps one back and free()s it.
  lilv_state_restore(state, instance, nullptr, nullptr, 0, nullptr);
  (void)unmap;

  // Each path the plug-in received and free()d came from the C library.
  void* lib = dlopen(SCORE_TEST_LV2_BUNDLE "/old-state-free.so", RTLD_NOW | RTLD_NOLOAD);
  REQUIRE(lib);
  auto received = reinterpret_cast<int (*)(const void* const**)>(
      dlsym(lib, "old_state_free_received"));
  REQUIRE(received);
  const void* const* paths{};
  const int n = received(&paths);
  CHECK(n == 3);
  for(int i = 0; i < n; i++)
    CHECK_FALSE(score_alloc_owns(paths[i]));
  dlclose(lib);

  lilv_state_free(state);
  lilv_instance_free(instance);
  lilv_node_free(uri);
  lilv_node_free(bundle_uri);
  lilv_world_free(world);
}
