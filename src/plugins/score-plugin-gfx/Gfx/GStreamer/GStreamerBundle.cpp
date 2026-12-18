#include "GStreamerBundle.hpp"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <cstdlib>
#include <filesystem>

#if defined(_WIN32)
#include <windows.h>
#elif !defined(__APPLE__)
#include <dlfcn.h>
#endif

namespace Gfx::GStreamer
{
namespace
{
constexpr BundlePlatform thisPlatform =
#if defined(_WIN32)
    BundlePlatform::Windows;
#elif defined(__APPLE__)
    BundlePlatform::MacOS;
#else
    BundlePlatform::Linux;
#endif

std::string join(std::string_view dir, std::string_view rest)
{
  std::string res{dir};
  if(!res.empty() && res.back() != '/' && res.back() != '\\')
    res += '/';
  res += rest;
  return res;
}

// GLib and the PATH take forward slashes too, but what is shown to users,
// e.g. in GStreamer's errors, reads better in Windows' own
std::string native(std::string path, BundlePlatform platform)
{
  if(platform == BundlePlatform::Windows)
    for(char& c : path)
      if(c == '/')
        c = '\\';
  return path;
}

// The file of a GLib that something else already loaded into the process,
// or an empty string. The bundle's libraries look for GLib by its name,
// which resolves to the one already loaded: GObject from the bundle over
// another GLib breaks on the first type it registers. A Qt built with GLib
// support, as Linux distributions build it, is one such thing. macOS binds
// each library to the file its install name points at, so it is spared.
QString loadedGLib(const std::string& bundleFile)
{
#if defined(_WIN32)
  const auto name = QString::fromStdString(bundleFile).toStdWString();
  if(HMODULE h = GetModuleHandleW(name.c_str()))
  {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(h, path, MAX_PATH);
    return QString::fromWCharArray(path);
  }
#elif !defined(__APPLE__)
  if(void* h = dlopen(bundleFile.c_str(), RTLD_LAZY | RTLD_NOLOAD))
  {
    QString path;
    Dl_info info{};
    if(void* sym = dlsym(h, "g_free"); sym && dladdr(sym, &info) && info.dli_fname)
      path = QString::fromLocal8Bit(info.dli_fname);
    dlclose(h);
    return path;
  }
#else
  (void)bundleFile;
#endif
  return {};
}

void setEnvironment(const EnvironmentChange& change)
{
#if defined(_WIN32)
  // GLib reads the environment as UTF-16: the narrow CRT functions would
  // garble paths outside the ANSI code page. An empty value unsets.
  const auto name = QString::fromStdString(change.name).toStdWString();
  const auto value
      = QString::fromStdString(change.value.value_or(std::string{})).toStdWString();
  _wputenv_s(name.c_str(), value.c_str());
#else
  if(change.value)
    ::setenv(change.name.c_str(), change.value->c_str(), 1);
  else
    ::unsetenv(change.name.c_str());
#endif
}
}

Bundle bundleLayout(std::string_view applicationDir, BundlePlatform platform)
{
  Bundle b;
  switch(platform)
  {
    case BundlePlatform::Linux:
      b.prefix = join(applicationDir, "../lib/gstreamer");
      b.libraryDir = join(b.prefix, "lib");
      break;
    case BundlePlatform::MacOS:
      // Not in Frameworks: codesign takes all that is there for code, and
      // refuses its directories and data files
      b.prefix = join(applicationDir, "../Resources/GStreamer");
      b.libraryDir = join(b.prefix, "lib");
      break;
    case BundlePlatform::Windows:
      b.prefix = join(applicationDir, "gstreamer");
      b.libraryDir = join(b.prefix, "bin");
      break;
  }
  b.prefix = native(std::move(b.prefix), platform);
  b.libraryDir = native(std::move(b.libraryDir), platform);
  return b;
}

std::string bundleLibraryFile(std::string_view name, BundlePlatform platform)
{
  std::string base;
  std::string_view api = "1.0";
  if(name == "gstreamer")
    base = "gstreamer";
  else if(name == "glib" || name == "gobject" || name == "gmodule" || name == "gio")
  {
    base = name;
    api = "2.0";
  }
  else
    base = "gst" + std::string{name};

  std::string stem = base + "-" + std::string{api};
  switch(platform)
  {
    case BundlePlatform::Linux:
      return "lib" + stem + ".so.0";
    case BundlePlatform::MacOS:
      return "lib" + stem + ".0.dylib";
    case BundlePlatform::Windows:
      return stem + "-0.dll";
  }
  return {};
}

std::vector<EnvironmentChange> bundleEnvironment(
    const Bundle& bundle, std::string_view registryFile, BundlePlatform platform,
    std::string_view currentPath)
{
  const bool win = platform == BundlePlatform::Windows;
  const std::string exe = win ? ".exe" : "";
  const auto at = [&](std::string_view rest) {
    return native(join(bundle.prefix, rest), platform);
  };

  std::vector<EnvironmentChange> env{
      // The bundle's plug-ins and nothing else: GST_PLUGIN_PATH would add
      // directories of plug-ins built against another GStreamer.
      {"GST_PLUGIN_SYSTEM_PATH_1_0", at("lib/gstreamer-1.0")},
      {"GST_PLUGIN_PATH_1_0", std::nullopt},
      {"GST_PLUGIN_PATH", std::nullopt},
      {"GST_PLUGIN_SCANNER_1_0", at("libexec/gstreamer-1.0/gst-plugin-scanner" + exe)},
      {"GST_PTP_HELPER_1_0", at("libexec/gstreamer-1.0/gst-ptp-helper" + exe)},
      // The default registry is shared with the system's GStreamer, which
      // would describe its own plug-ins in it
      {"GST_REGISTRY_1_0", native(std::string{registryFile}, platform)},
      // GLib would otherwise load the system's GIO modules into the bundle's
      {"GIO_MODULE_DIR", at("lib/gio/modules")},
      {"GIO_EXTRA_MODULES", std::nullopt},
  };

  // Windows finds a DLL's dependencies on the PATH; elsewhere the bundle's
  // libraries find each other through their rpath.
  if(win)
  {
    std::string path = bundle.libraryDir;
    if(!currentPath.empty())
      path += ";" + std::string{currentPath};
    env.push_back({"PATH", std::move(path)});
  }
  return env;
}

#if !defined(_WIN32) && !defined(__APPLE__)
namespace
{
// A process has one GLib that works: the libraries that use GLib find it by
// its name, which resolves to the first one loaded. Other libraries than
// GStreamer's load the system's sooner or later: FreeType through HarfBuzz,
// for one. So the bundle's GLib is loaded first, as the plug-in loads, which
// in score's packages, whose plug-ins are static, is before main(): what
// asks for GLib afterwards gets the bundle's, whose GObject and GIO match it.
// A newer GLib keeps the older ones' interface, and the bundle's is recent.
struct PreloadBundledGLib
{
  PreloadBundledGLib()
  {
    if(const char* s = std::getenv("SCORE_SYSTEM_GSTREAMER"); s && std::atoi(s) != 0)
      return;
    std::error_code ec;
    const auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if(ec)
      return;
    const auto b = bundleLayout(exe.parent_path().string(), BundlePlatform::Linux);
    const auto glib
        = join(b.libraryDir, bundleLibraryFile("glib", BundlePlatform::Linux));
    if(!std::filesystem::exists(glib, ec))
      return;
    // Too late: another GLib is in already, applicationBundle() will say so
    if(void* h = dlopen("libglib-2.0.so.0", RTLD_LAZY | RTLD_NOLOAD))
    {
      dlclose(h);
      return;
    }
    for(const char* name : {"glib", "gobject", "gmodule", "gio"})
      if(!dlopen(
             join(b.libraryDir, bundleLibraryFile(name, BundlePlatform::Linux)).c_str(),
             RTLD_NOW | RTLD_GLOBAL))
        return;
  }
} preloadBundledGLib;
}
#endif

const std::optional<Bundle>& applicationBundle()
{
  static const std::optional<Bundle> bundle = []() -> std::optional<Bundle> {
    if(qEnvironmentVariableIntValue("SCORE_SYSTEM_GSTREAMER") != 0)
      return std::nullopt;
    if(!QCoreApplication::instance())
      return std::nullopt;

    auto b = bundleLayout(
        QCoreApplication::applicationDirPath().toStdString(), thisPlatform);
    const auto core = QString::fromStdString(
        join(b.libraryDir, bundleLibraryFile("gstreamer", thisPlatform)));
    if(!QFileInfo::exists(core))
      return std::nullopt;

    if(const auto glib = loadedGLib(bundleLibraryFile("glib", thisPlatform));
       !glib.isEmpty())
    {
      const auto bundled
          = QFileInfo{QString::fromStdString(b.libraryDir)}.canonicalFilePath();
      if(QFileInfo{glib}.canonicalPath() != bundled)
      {
        qWarning() << "GStreamer: not using the one bundled with the application,"
                      " as another GLib is already loaded:"
                   << glib;
        return std::nullopt;
      }
    }

    QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if(cache.isEmpty())
      cache = QDir::tempPath();
    QDir{}.mkpath(cache);
    const QString registry = cache + "/gstreamer-registry.bin";

    for(const auto& change : bundleEnvironment(
            b, registry.toStdString(), thisPlatform,
            qEnvironmentVariable("PATH").toStdString()))
      setEnvironment(change);

    qDebug() << "GStreamer: using the one bundled in"
             << QDir::cleanPath(QString::fromStdString(b.prefix));
    return b;
  }();
  return bundle;
}

std::optional<ossia::dylib_loader> loadBundledLibrary(std::string_view name)
{
  const auto& b = applicationBundle();
  if(!b)
    return std::nullopt;
  const auto path = QString::fromStdString(
      join(b->libraryDir, bundleLibraryFile(name, thisPlatform)));
#if defined(_WIN32)
  // dylib_loader calls LoadLibraryA, which takes the ANSI code page. A path
  // it cannot spell is loaded by name instead: the bundle's bin directory is
  // first on the PATH by now.
  const QByteArray local = path.toLocal8Bit();
  if(QString::fromLocal8Bit(local) == path)
    return score::try_load_library(local.constData());
  return score::try_load_library(
      QString::fromStdString(bundleLibraryFile(name, thisPlatform))
          .toLocal8Bit()
          .constData());
#else
  return score::try_load_library(path.toUtf8().constData());
#endif
}
}
