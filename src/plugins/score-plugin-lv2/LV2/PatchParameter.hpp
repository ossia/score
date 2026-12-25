#pragma once
#include <lv2/lv2plug.in/ns/ext/atom/atom.h>
#include <lv2/lv2plug.in/ns/ext/urid/urid.h>

#include <ossia/network/value/value.hpp>

#include <QString>

#include <lilv/lilv.h>

#include <score_plugin_lv2_export.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace LV2
{
struct HostContext;
//! What the value of a parameter is, from its rdfs:range
enum class patch_type : uint8_t
{
  Path,
  String,
  Float,
  Double,
  Int,
  Long,
  Bool
};

//! A parameter the plug-in declares patch:writable or patch:readable: it is no
//! port, the host sets it, or the plug-in tells it, with a patch:Set message.
struct PatchParameter
{
  std::string uri;
  QString name;
  //! mod:fileTypes: "nam,json", "audioloop,audiotrack"
  QString file_types;
  std::string init_text;
  std::optional<double> minimum, maximum, init;
  LV2_URID key{};
  LV2_URID atom_type{};
  patch_type type{};
  bool not_on_gui{};
};

//! The value of a parameter in the type it has in score: a string for
//! Path and String, a bool, an int or a float. None when `v` cannot be one.
std::optional<ossia::value> patchValue(patch_type t, const ossia::value& v);

//! The same from the body of an atom of the type of the parameter
SCORE_PLUGIN_LV2_TEST_EXPORT
std::optional<ossia::value> patchValue(patch_type t, const void* body, uint32_t size);

//! [main thread] f(index, value) for each parameter that `state` holds under
//! its own URI, as plug-ins save them; the paths as the plug-in gets them.
SCORE_PLUGIN_LV2_TEST_EXPORT
void readStateParameters(
    const LilvState* state, const HostContext& host,
    const std::vector<PatchParameter>& params,
    const std::function<void(std::size_t, ossia::value)>& f);
}
