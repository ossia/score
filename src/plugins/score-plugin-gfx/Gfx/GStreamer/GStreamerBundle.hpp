#pragma once
#include <score/tools/DynamicLibrary.hpp>

#include <score_plugin_gfx_export.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * A GStreamer shipped inside the application, used instead of the system's.
 *
 * A package can carry a whole GStreamer prefix (bin/, lib/, libexec/) at a
 * fixed place next to the executable:
 *
 *   Linux    <bin>/../lib/gstreamer        e.g. usr/lib/gstreamer in an AppImage
 *   macOS    Contents/Resources/GStreamer
 *   Windows  <bin>/gstreamer
 *
 * When it is there, the loader opens its libraries by their full path and
 * points GStreamer at its plug-ins, plug-in scanner, GIO modules and a
 * registry of its own, so that nothing from a GStreamer installed on the
 * computer gets mixed in. SCORE_SYSTEM_GSTREAMER=1 ignores the bundle.
 */
namespace Gfx::GStreamer
{
enum class BundlePlatform
{
  Linux,
  MacOS,
  Windows
};

struct Bundle
{
  //! The prefix: bin/, lib/, libexec/
  std::string prefix;
  //! The directory of libgstreamer: bin on Windows, lib elsewhere
  std::string libraryDir;
  //! Linux: GStreamer runs on the system's GLib, newer than the bundle's
  bool systemGLib{};
};

struct EnvironmentChange
{
  std::string name;
  //! nullopt: unset the variable
  std::optional<std::string> value;

  bool operator==(const EnvironmentChange&) const = default;
};

//! The prefix of the GStreamer bundled with an application whose executable
//! is in @p applicationDir, whether or not there is one.
SCORE_PLUGIN_GFX_EXPORT
Bundle bundleLayout(std::string_view applicationDir, BundlePlatform platform);

//! The file name of the library @p name ("gstreamer", "app", "video" for
//! GStreamer's, "glib", "gobject" for GLib's) in a bundle.
SCORE_PLUGIN_GFX_EXPORT
std::string bundleLibraryFile(std::string_view name, BundlePlatform platform);

//! What the environment needs so that GStreamer only loads the bundle's
//! plug-ins and keeps their registry in @p registryFile. @p currentPath is
//! the PATH, which Windows searches for the libraries' own dependencies.
//! GIO's modules are the bundle's, unless bundle.systemGLib.
SCORE_PLUGIN_GFX_EXPORT
std::vector<EnvironmentChange> bundleEnvironment(
    const Bundle& bundle, std::string_view registryFile, BundlePlatform platform,
    std::string_view currentPath);

//! The minor version of the GLib in a file named like libglib-2.0.so.0.8200.4
//! (2.82.4: libtool's current is minor * 100 + micro - interface age), or -1.
SCORE_PLUGIN_GFX_EXPORT
int glibMinorVersion(std::string_view fileName);

//! Linux: which GLib GStreamer runs on. A process can have one only, and the
//! system's libraries (HarfBuzz, GTK...) load it too: the newer one serves
//! everybody, since GLib keeps its older interface. -1: the system has none.
SCORE_PLUGIN_GFX_EXPORT
bool useSystemGLib(int bundleMinor, int systemMinor);

//! The GStreamer bundled with this application, its environment already set:
//! nullopt when there is none, or when SCORE_SYSTEM_GSTREAMER is set.
//! Looked up once; the environment is set before any GStreamer library loads.
SCORE_PLUGIN_GFX_EXPORT
const std::optional<Bundle>& applicationBundle();

//! Opens @p name, as for bundleLibraryFile(), from the application's bundle
SCORE_PLUGIN_GFX_EXPORT
std::optional<ossia::dylib_loader> loadBundledLibrary(std::string_view name);
}
