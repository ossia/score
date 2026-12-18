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

#if defined(_WIN32)
// The file of a GLib DLL something else already loaded, or an empty string
QString loadedWindowsGLib(const std::string& bundleFile)
{
  const auto name = QString::fromStdString(bundleFile).toStdWString();
  if(HMODULE h = GetModuleHandleW(name.c_str()))
  {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(h, path, MAX_PATH);
    return QString::fromWCharArray(path);
  }
  return {};
}
#endif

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
  };
  // GLib would otherwise load the system's GIO modules into the bundle's.
  // The system's GLib keeps its own.
  if(!bundle.systemGLib)
  {
    env.push_back({"GIO_MODULE_DIR", at("lib/gio/modules")});
    env.push_back({"GIO_EXTRA_MODULES", std::nullopt});
  }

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

int glibMinorVersion(std::string_view fileName)
{
  constexpr std::string_view prefix = "libglib-2.0.so.0.";
  const auto at = fileName.find(prefix);
  if(at == std::string_view::npos)
    return -1;
  int current = 0;
  bool digits = false;
  for(char c : fileName.substr(at + prefix.size()))
  {
    if(c < '0' || c > '9')
      break;
    current = current * 10 + (c - '0');
    digits = true;
  }
  return digits ? current / 100 : -1;
}

bool useSystemGLib(int bundleMinor, int systemMinor)
{
  return systemMinor > bundleMinor;
}

#if !defined(_WIN32) && !defined(__APPLE__)
namespace
{
constexpr const char* glibFamily[]{
    "libglib-2.0.so.0", "libgobject-2.0.so.0", "libgmodule-2.0.so.0", "libgio-2.0.so.0"};

int fileGLibMinor(const std::filesystem::path& p)
{
  std::error_code ec;
  const auto real = std::filesystem::canonical(p, ec);
  return ec ? -1 : glibMinorVersion(real.filename().string());
}

// The minor version of the GLib the system would give, without loading it
int systemGLibMinor()
{
  std::vector<std::string> dirs;
  if(const char* ld = std::getenv("LD_LIBRARY_PATH"))
  {
    std::string_view rest{ld};
    while(!rest.empty())
    {
      const auto colon = rest.find(':');
      if(colon != 0)
        dirs.emplace_back(rest.substr(0, colon));
      if(colon == std::string_view::npos)
        break;
      rest.remove_prefix(colon + 1);
    }
  }
#if defined(__aarch64__)
  constexpr const char* triplet = "aarch64-linux-gnu";
#else
  constexpr const char* triplet = "x86_64-linux-gnu";
#endif
  for(const char* d : {"/usr/lib/", "/lib/"})
    dirs.push_back(std::string{d} + triplet);
  for(const char* d : {"/usr/lib64", "/lib64", "/usr/lib", "/lib"})
    dirs.emplace_back(d);

  for(const auto& d : dirs)
  {
    std::error_code ec;
    const auto p = std::filesystem::path{d} / "libglib-2.0.so.0";
    if(std::filesystem::exists(p, ec))
      return fileGLibMinor(p);
  }
  return -1;
}

// A process has one GLib that works: the libraries that use GLib find it by
// its name, which resolves to the first one loaded. Other libraries than
// GStreamer's load the system's sooner or later: FreeType through HarfBuzz,
// for one, or GTK in a plug-in's editor. So the newer of the bundle's and the
// system's GLib is loaded first, as the plug-in loads, which in score's
// packages, whose plug-ins are static, is before main(): whatever asks for
// GLib afterwards gets that one, with the GObject and GIO that match it.
struct PreloadGLib
{
  PreloadGLib()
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
    // Already in: applicationBundle() decides with it
    if(void* h = dlopen("libglib-2.0.so.0", RTLD_LAZY | RTLD_NOLOAD))
    {
      dlclose(h);
      return;
    }
    const bool system = useSystemGLib(fileGLibMinor(glib), systemGLibMinor());
    for(const char* soname : glibFamily)
    {
      const auto file = system ? std::string{soname} : join(b.libraryDir, soname);
      if(!dlopen(file.c_str(), RTLD_NOW | RTLD_GLOBAL))
        return;
    }
  }
} preloadGLib;

// The GLib in the process, if any: its file and minor version
struct LoadedGLib
{
  QString file;
  int minor{-1};
};
std::optional<LoadedGLib> loadedGLib()
{
  void* h = dlopen("libglib-2.0.so.0", RTLD_LAZY | RTLD_NOLOAD);
  if(!h)
    return std::nullopt;
  LoadedGLib res;
  Dl_info info{};
  if(void* sym = dlsym(h, "g_free"); sym && dladdr(sym, &info) && info.dli_fname)
    res.file = QString::fromLocal8Bit(info.dli_fname);
  if(auto* minor = static_cast<const unsigned*>(dlsym(h, "glib_minor_version")))
    res.minor = int(*minor);
  dlclose(h);
  return res;
}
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

#if defined(_WIN32)
    // A GLib DLL something else loaded would be the one the bundle's
    // libraries get, by its name
    if(const auto glib = loadedWindowsGLib(bundleLibraryFile("glib", thisPlatform));
       !glib.isEmpty()
       && QFileInfo{glib}.canonicalPath()
              != QFileInfo{QString::fromStdString(b.libraryDir)}.canonicalFilePath())
    {
      qWarning() << "GStreamer: not using the one bundled with the application,"
                    " as another GLib is already loaded:"
                 << glib;
      return std::nullopt;
    }
#elif !defined(__APPLE__)
    // The preload made the newer GLib the process's, unless something loaded
    // one before it: then that one has to be at least as new as the bundle's.
    if(const auto glib = loadedGLib())
    {
      const auto bundled
          = QFileInfo{QString::fromStdString(b.libraryDir)}.canonicalFilePath();
      if(QFileInfo{glib->file}.canonicalPath() != bundled)
      {
        const int bundleMinor = fileGLibMinor(join(b.libraryDir, "libglib-2.0.so.0"));
        if(glib->minor < bundleMinor)
        {
          qWarning() << "GStreamer: not using the one bundled with the application,"
                        " as an older GLib is already loaded:"
                     << glib->file;
          return std::nullopt;
        }
        b.systemGLib = true;
        for(const char* soname : glibFamily)
          dlopen(soname, RTLD_NOW | RTLD_GLOBAL);
      }
    }
#endif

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
             << QDir::cleanPath(QString::fromStdString(b.prefix))
             << (b.systemGLib ? "with the system's GLib" : "");
    return b;
  }();
  return bundle;
}

std::optional<ossia::dylib_loader> loadBundledLibrary(std::string_view name)
{
  const auto& b = applicationBundle();
  if(!b)
    return std::nullopt;
  if(b->systemGLib && (name == "glib" || name == "gobject"))
    return score::try_load_library(bundleLibraryFile(name, thisPlatform).c_str());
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
