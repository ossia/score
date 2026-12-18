// Where an application keeps the GStreamer it ships with, and how GStreamer
// is told to use it rather than a GStreamer installed on the computer.

#include <Gfx/GStreamer/GStreamerBundle.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using namespace Gfx::GStreamer;

namespace
{
std::optional<std::optional<std::string>>
find(const std::vector<EnvironmentChange>& env, std::string_view name)
{
  auto it = std::find_if(
      env.begin(), env.end(), [&](const auto& c) { return c.name == name; });
  if(it == env.end())
    return std::nullopt;
  return it->value;
}

// The change is there, and removes the variable
bool unsets(const std::vector<EnvironmentChange>& env, std::string_view name)
{
  auto change = find(env, name);
  return change && !*change;
}
}

TEST_CASE("The bundle sits next to the executable, per platform", "[gstreamer]")
{
  {
    auto b = bundleLayout("/tmp/.mount_X/usr/bin", BundlePlatform::Linux);
    CHECK(b.prefix == "/tmp/.mount_X/usr/bin/../lib/gstreamer");
    CHECK(b.libraryDir == "/tmp/.mount_X/usr/bin/../lib/gstreamer/lib");
  }
  {
    auto b = bundleLayout("/Applications/A.app/Contents/MacOS", BundlePlatform::MacOS);
    CHECK(b.prefix == "/Applications/A.app/Contents/MacOS/../Resources/GStreamer");
    CHECK(
        b.libraryDir == "/Applications/A.app/Contents/MacOS/../Resources/GStreamer/lib");
  }
  {
    // Qt gives the application directory with forward slashes
    auto b = bundleLayout("C:/Program Files/A", BundlePlatform::Windows);
    CHECK(b.prefix == "C:\\Program Files\\A\\gstreamer");
    CHECK(b.libraryDir == "C:\\Program Files\\A\\gstreamer\\bin");
  }
}

TEST_CASE("Bundled libraries are opened by their file names", "[gstreamer]")
{
  CHECK(
      bundleLibraryFile("gstreamer", BundlePlatform::Linux) == "libgstreamer-1.0.so.0");
  CHECK(bundleLibraryFile("app", BundlePlatform::Linux) == "libgstapp-1.0.so.0");
  CHECK(bundleLibraryFile("glib", BundlePlatform::Linux) == "libglib-2.0.so.0");
  CHECK(bundleLibraryFile("gio", BundlePlatform::Linux) == "libgio-2.0.so.0");
  CHECK(bundleLibraryFile("gmodule", BundlePlatform::Linux) == "libgmodule-2.0.so.0");

  CHECK(
      bundleLibraryFile("gstreamer", BundlePlatform::MacOS)
      == "libgstreamer-1.0.0.dylib");
  CHECK(bundleLibraryFile("video", BundlePlatform::MacOS) == "libgstvideo-1.0.0.dylib");
  CHECK(bundleLibraryFile("gobject", BundlePlatform::MacOS) == "libgobject-2.0.0.dylib");

  CHECK(
      bundleLibraryFile("gstreamer", BundlePlatform::Windows) == "gstreamer-1.0-0.dll");
  CHECK(bundleLibraryFile("app", BundlePlatform::Windows) == "gstapp-1.0-0.dll");
  CHECK(bundleLibraryFile("glib", BundlePlatform::Windows) == "glib-2.0-0.dll");
}

TEST_CASE("Only the bundle's plug-ins are loaded", "[gstreamer]")
{
  const auto b = bundleLayout("/app/usr/bin", BundlePlatform::Linux);
  const auto env = bundleEnvironment(
      b, "/home/u/.cache/A/gstreamer-registry.bin", BundlePlatform::Linux, "/usr/bin");

  CHECK(
      find(env, "GST_PLUGIN_SYSTEM_PATH_1_0")
      == std::optional<std::string>{"/app/usr/bin/../lib/gstreamer/lib/gstreamer-1.0"});
  // Both spellings of the user's plug-in path go: the _1_0 one first, then
  // GStreamer would fall back to the other
  CHECK(unsets(env, "GST_PLUGIN_PATH_1_0"));
  CHECK(unsets(env, "GST_PLUGIN_PATH"));
  CHECK(
      find(env, "GST_PLUGIN_SCANNER_1_0")
      == std::optional<std::string>{
          "/app/usr/bin/../lib/gstreamer/libexec/gstreamer-1.0/gst-plugin-scanner"});
  CHECK(
      find(env, "GST_REGISTRY_1_0")
      == std::optional<std::string>{"/home/u/.cache/A/gstreamer-registry.bin"});
  CHECK(
      find(env, "GIO_MODULE_DIR")
      == std::optional<std::string>{"/app/usr/bin/../lib/gstreamer/lib/gio/modules"});
  CHECK(unsets(env, "GIO_EXTRA_MODULES"));

  // The libraries find each other through their rpath
  CHECK(!find(env, "PATH"));
  CHECK(!find(env, "LD_LIBRARY_PATH"));
}

TEST_CASE("On Windows the bundle's DLLs come first on the PATH", "[gstreamer]")
{
  const auto b = bundleLayout("C:/A", BundlePlatform::Windows);
  {
    const auto env = bundleEnvironment(
        b, "C:/Users/u/AppData/Local/A/cache/gstreamer-registry.bin",
        BundlePlatform::Windows, "C:\\gstreamer\\1.0\\msvc_x86_64\\bin;C:\\Windows");
    CHECK(
        find(env, "PATH")
        == std::optional<std::string>{
            "C:\\A\\gstreamer\\bin;C:\\gstreamer\\1.0\\msvc_x86_64\\bin;C:\\Windows"});
    CHECK(
        find(env, "GST_PLUGIN_SCANNER_1_0")
        == std::optional<std::string>{
            "C:\\A\\gstreamer\\libexec\\gstreamer-1.0\\gst-plugin-scanner.exe"});
    CHECK(
        find(env, "GST_REGISTRY_1_0")
        == std::optional<std::string>{
            "C:\\Users\\u\\AppData\\Local\\A\\cache\\gstreamer-registry.bin"});
  }
  {
    const auto env = bundleEnvironment(b, "C:/r.bin", BundlePlatform::Windows, "");
    CHECK(find(env, "PATH") == std::optional<std::string>{"C:\\A\\gstreamer\\bin"});
  }
}

TEST_CASE("The GLib version is read from the library's file name", "[gstreamer]")
{
  CHECK(glibMinorVersion("libglib-2.0.so.0.8200.4") == 82);
  CHECK(glibMinorVersion("libglib-2.0.so.0.9002.2") == 90);
  CHECK(glibMinorVersion("libglib-2.0.so.0.6800.4") == 68);
  CHECK(glibMinorVersion("/usr/lib64/libglib-2.0.so.0.7400.6") == 74);
  CHECK(glibMinorVersion("libglib-2.0.so.0") == -1);
  CHECK(glibMinorVersion("libgobject-2.0.so.0.8200.4") == -1);
}

TEST_CASE("The newer GLib serves the whole process", "[gstreamer]")
{
  // Arch, Fedora: the system's, which its GTK 4 needs
  CHECK(useSystemGLib(82, 90));
  // AlmaLinux 9, Debian 12: the bundle's, which GStreamer needs
  CHECK(!useSystemGLib(82, 68));
  CHECK(!useSystemGLib(82, 74));
  CHECK(!useSystemGLib(82, 82));
  // No GLib on the system
  CHECK(!useSystemGLib(82, -1));
}

TEST_CASE("On the system's GLib, GIO keeps the system's modules", "[gstreamer]")
{
  auto b = bundleLayout("/app/usr/bin", BundlePlatform::Linux);
  b.systemGLib = true;
  const auto env = bundleEnvironment(b, "/r.bin", BundlePlatform::Linux, "");
  CHECK(!find(env, "GIO_MODULE_DIR"));
  CHECK(!find(env, "GIO_EXTRA_MODULES"));
  CHECK(find(env, "GST_PLUGIN_SYSTEM_PATH_1_0").has_value());
}
