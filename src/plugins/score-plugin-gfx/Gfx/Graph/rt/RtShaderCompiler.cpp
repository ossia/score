#include <Gfx/Graph/rt/RtShaderCompiler.hpp>

#if defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <score/tools/ThreadPool.hpp>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>

#include <QDateTime>

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <new>
#include <system_error>
#include <thread>
#include <cctype>
#include <charconv>
#include <cstring>

namespace score::gfx
{
namespace
{
constexpr uint32_t spirvMagic = 0x07230203u;

// How long the external compiler gets, in milliseconds. The thread that
// creates a pipeline waits for it: a compiler that hangs holds up the render
// list for that long, so the bounds are what a working one needs with a wide
// margin (a stage of a path tracer compiles in well under a second), not
// minutes.
constexpr int kCompilerStartTimeoutMs = 5000;
constexpr int kCompilerVersionTimeoutMs = 10000;
constexpr int kCompilerRunTimeoutMs = 30000;

std::string hex(const QByteArray& digest, int digits)
{
  return digest.toHex().left(digits).toStdString();
}

// Calls f(line) for each line of text, without its line ending.
template <typename F>
void forEachLine(std::string_view text, F&& f)
{
  std::size_t at = 0;
  while(at <= text.size())
  {
    std::size_t end = text.find('\n', at);
    if(end == std::string_view::npos)
      end = text.size();
    std::string_view line = text.substr(at, end - at);
    if(!line.empty() && line.back() == '\r')
      line.remove_suffix(1);
    f(line);
    if(end == text.size())
      break;
    at = end + 1;
  }
}

std::string_view trimLeft(std::string_view s) noexcept
{
  while(!s.empty() && (s.front() == ' ' || s.front() == '\t'))
    s.remove_prefix(1);
  return s;
}

std::string_view trim(std::string_view s) noexcept
{
  s = trimLeft(s);
  while(!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
    s.remove_suffix(1);
  return s;
}

// A `#line N [rest]` directive: the text up to and including N, and the rest.
struct LineDirective
{
  bool is{false};
  std::string_view head;
  std::string_view rest;
};
LineDirective parseLineDirective(std::string_view line) noexcept
{
  LineDirective d;
  std::string_view s = trimLeft(line);
  if(s.empty() || s.front() != '#')
    return d;
  s = trimLeft(s.substr(1));
  if(!s.starts_with("line"))
    return d;
  s.remove_prefix(4);
  if(s.empty() || (s.front() != ' ' && s.front() != '\t'))
    return d;
  s = trimLeft(s);
  std::size_t digits = 0;
  while(digits < s.size() && std::isdigit(static_cast<unsigned char>(s[digits])))
    digits++;
  if(digits == 0)
    return d;
  d.is = true;
  d.head = line.substr(0, std::size_t(s.data() + digits - line.data()));
  d.rest = trim(s.substr(digits));
  return d;
}

std::vector<uint32_t> readWords(const QString& path)
{
  QFile f{path};
  if(!f.open(QIODevice::ReadOnly))
    return {};
  const QByteArray bytes = f.readAll();
  if(bytes.isEmpty() || bytes.size() % 4 != 0)
    return {};
  std::vector<uint32_t> words(std::size_t(bytes.size()) / 4);
  std::memcpy(words.data(), bytes.constData(), std::size_t(bytes.size()));
  if(rtSpirvProblem(words))
    return {};
  return words;
}

bool writeWords(const QString& path, std::span<const uint32_t> words, QString* error)
{
  QSaveFile f{path};
  if(!f.open(QIODevice::WriteOnly)
     || f.write(reinterpret_cast<const char*>(words.data()), qint64(words.size_bytes()))
            != qint64(words.size_bytes())
     || !f.commit())
  {
    if(error)
      *error = QStringLiteral("cannot write %1: %2").arg(path, f.errorString());
    return false;
  }
  return true;
}

// The `.spvkeys` lines as (tag, key), in file order.
std::vector<std::pair<std::string, std::string>> readKeys(const QString& path)
{
  std::vector<std::pair<std::string, std::string>> keys;
  QFile f{path};
  if(!f.open(QIODevice::ReadOnly))
    return keys;
  const std::string text = f.readAll().toStdString();
  forEachLine(text, [&](std::string_view line) {
    line = trim(line);
    if(line.empty() || line.front() == '#')
      return;
    const std::size_t sp = line.find_first_of(" \t");
    if(sp == std::string_view::npos)
      return;
    keys.emplace_back(std::string{line.substr(0, sp)}, std::string{trim(line.substr(sp))});
  });
  return keys;
}

// Waits for the end of a process that was started. False, with the process
// killed, when it did not start, did not end in time, or was cancelled.
bool runToEnd(QProcess& p, int timeoutMs, const std::atomic_bool* cancel = nullptr)
{
  bool ended = false;
  if(p.waitForStarted(kCompilerStartTimeoutMs))
  {
    QElapsedTimer since;
    since.start();
    // In slices, to notice a cancellation: a process that ends in the middle
    // of one does not wait for its end.
    for(;;)
    {
      ended = p.waitForFinished(50) || p.state() == QProcess::NotRunning;
      if(ended || since.elapsed() >= timeoutMs
         || (cancel && cancel->load(std::memory_order_relaxed)))
        break;
    }
  }
  if(!ended)
  {
    p.kill();
    p.waitForFinished(1000);
  }
  return ended;
}

// `<rtCacheKey>.spv`: what RtShaderCompiler::compile puts in its cache.
bool isCacheEntryName(QStringView name)
{
  if(name.size() != 44 || !name.endsWith(QStringLiteral(".spv")))
    return false;
  const auto key = name.first(40);
  return std::all_of(key.begin(), key.end(), [](QChar c) {
    return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f');
  });
}

bool isExecutableFile(const QString& path)
{
  const QFileInfo info{path};
  return info.isFile() && info.isExecutable();
}
}

std::string_view rtStageKeyword(isf::raytrace_stage_kind kind) noexcept
{
  switch(kind)
  {
    case isf::raytrace_stage_kind::raygen:
      return "raygen";
    case isf::raytrace_stage_kind::miss:
      return "miss";
    case isf::raytrace_stage_kind::closest_hit:
      return "closest_hit";
    case isf::raytrace_stage_kind::any_hit:
      return "any_hit";
    case isf::raytrace_stage_kind::intersection:
      return "intersection";
    case isf::raytrace_stage_kind::callable:
      return "callable";
  }
  return "";
}

std::string_view rtGlslangStage(isf::raytrace_stage_kind kind) noexcept
{
  switch(kind)
  {
    case isf::raytrace_stage_kind::raygen:
      return "rgen";
    case isf::raytrace_stage_kind::miss:
      return "rmiss";
    case isf::raytrace_stage_kind::closest_hit:
      return "rchit";
    case isf::raytrace_stage_kind::any_hit:
      return "rahit";
    case isf::raytrace_stage_kind::intersection:
      return "rint";
    case isf::raytrace_stage_kind::callable:
      return "rcall";
  }
  return "";
}

std::string rtStageFileTag(isf::raytrace_stage_kind kind, std::string_view name)
{
  std::string tag{rtStageKeyword(kind)};
  // The raygen stage has no name: there is one per pipeline.
  if(kind != isf::raytrace_stage_kind::raygen && !name.empty())
  {
    tag += '.';
    tag += name;
  }
  return tag;
}

QString rtPrecompiledPath(
    const QString& shaderFile, isf::raytrace_stage_kind kind, std::string_view name)
{
  return shaderFile + QLatin1Char('.') + QString::fromStdString(rtStageFileTag(kind, name))
         + QStringLiteral(".spv");
}

QString rtPrecompiledKeysPath(const QString& shaderFile)
{
  return shaderFile + QStringLiteral(".spvkeys");
}

std::string rtStageKey(std::string_view glsl)
{
  QCryptographicHash h{QCryptographicHash::Sha256};
  forEachLine(glsl, [&](std::string_view line) {
    if(const auto d = parseLineDirective(line); d.is)
      line = d.head;
    h.addData(QByteArrayView{line.data(), qsizetype(line.size())});
    h.addData(QByteArrayView{"\n", 1});
  });
  return hex(h.result(), 32);
}

std::string_view rtTargetEnv(const RayTracingCaps& caps) noexcept
{
  // VK_MAKE_API_VERSION(0, major, minor, 0): minor in bits 12-21, major 22-28.
  const uint32_t v = std::min(caps.instanceApiVersion, caps.deviceApiVersion);
  const uint32_t major = (v >> 22) & 0x7Fu;
  const uint32_t minor = (v >> 12) & 0x3FFu;
  if(major < 1 || (major == 1 && minor < 3))
    return {};
  // Not a newer one on a newer device: both give SPIR-V 1.6, and a glslang
  // older than 15.1 does not know vulkan1.4.
  return rtPrecompiledTargetEnv;
}

std::vector<std::pair<std::string, std::string>> rtPreambleDefines(std::string_view preamble)
{
  std::vector<std::pair<std::string, std::string>> out;
  forEachLine(preamble, [&](std::string_view line) {
    std::string_view s = trimLeft(line);
    if(s.empty() || s.front() != '#')
      return;
    s = trimLeft(s.substr(1));
    if(!s.starts_with("define"))
      return;
    s = trimLeft(s.substr(6));
    std::size_t n = 0;
    while(n < s.size()
          && (std::isalnum(static_cast<unsigned char>(s[n])) || s[n] == '_'))
      n++;
    if(n == 0)
      return;
    out.emplace_back(std::string{s.substr(0, n)}, std::string{trim(s.substr(n))});
  });
  return out;
}

std::string rtSourceForCompiler(std::string_view glsl, std::string_view authorFile)
{
  if(authorFile.empty())
    return std::string{glsl};

  // What goes between the quotes of a #line directive: no quote, no
  // backslash (glslang reads them as escapes).
  std::string file{authorFile};
  for(char& c : file)
  {
    if(c == '\\')
      c = '/';
    else if(c == '"' || c == '\n' || c == '\r')
      c = '\'';
  }

  std::string out;
  out.reserve(glsl.size() + 256);
  bool first = true;
  forEachLine(glsl, [&](std::string_view line) {
    if(!first)
      out += '\n';
    first = false;
    const auto d = parseLineDirective(line);
    if(d.is && d.rest.empty())
    {
      out += d.head;
      out += " \"";
      out += file;
      out += '"';
    }
    else
      out += line;
  });
  return out;
}

std::vector<RtCompilerMessage>
rtParseCompilerLog(std::string_view log, std::string_view compiledFile)
{
  std::vector<RtCompilerMessage> out;
  forEachLine(log, [&](std::string_view line) {
    line = trim(line);
    RtCompilerMessage m;
    if(line.starts_with("ERROR: "))
      line.remove_prefix(7);
    else if(line.starts_with("WARNING: "))
    {
      m.error = false;
      line.remove_prefix(9);
    }
    else
      return;

    // "<file>:<line>: <text>". The file may contain colons (and on Windows
    // starts with a drive letter): the location ends at the first ":<digits>:
    // " that follows it.
    std::size_t at = 0;
    bool located = false;
    while((at = line.find(':', at)) != std::string_view::npos)
    {
      std::size_t end = at + 1;
      while(end < line.size() && std::isdigit(static_cast<unsigned char>(line[end])))
        end++;
      if(end > at + 1 && end < line.size() && line[end] == ':')
      {
        int n = 0;
        std::from_chars(line.data() + at + 1, line.data() + end, n);
        m.line = n;
        m.file = std::string{line.substr(0, at)};
        m.text = std::string{trim(line.substr(end + 1))};
        located = true;
        break;
      }
      at++;
    }
    if(!located)
    {
      // "N compilation errors.  No code generated." and other summaries.
      if(line.find("compilation errors") != std::string_view::npos)
        return;
      m.text = std::string{line};
    }
    else if(m.text == "'' : compilation terminated")
      return;

    // A source string number instead of a name ("0:12:"), or the file the
    // compiler was given: not the author's.
    const bool numbered = !m.file.empty()
                          && std::all_of(m.file.begin(), m.file.end(), [](unsigned char c) {
      return std::isdigit(c);
    });
    if(located && (numbered || m.file == compiledFile))
    {
      m.generated = true;
      m.file.clear();
    }
    out.push_back(std::move(m));
  });
  return out;
}

std::string rtFormatCompilerMessages(
    std::span<const RtCompilerMessage> messages, std::string_view stageTag)
{
  std::string out;
  for(const auto& m : messages)
  {
    const char* severity = m.error ? "error" : "warning";
    if(m.generated)
    {
      out += stageTag;
      out += ": ";
      out += severity;
      out += " in generated code (line " + std::to_string(m.line) + "): ";
    }
    else if(!m.file.empty())
    {
      out += m.file + ":" + std::to_string(m.line) + ": " + severity + ": ";
    }
    else
    {
      out += stageTag;
      out += ": ";
      out += severity;
      out += ": ";
    }
    out += m.text;
    out += '\n';
  }
  return out;
}

std::string rtCacheKey(
    std::string_view compilerVersion, std::string_view targetEnv,
    isf::raytrace_stage_kind kind,
    std::span<const std::pair<std::string, std::string>> defines, std::string_view source)
{
  QCryptographicHash h{QCryptographicHash::Sha256};
  // Each field is followed by a byte no field contains, so that two
  // different sets of fields never make the same stream.
  const auto add = [&](std::string_view s) {
    h.addData(QByteArrayView{s.data(), qsizetype(s.size())});
    h.addData(QByteArrayView{"\0", 1});
  };
  add("score-rt-spirv-1");
  add(compilerVersion);
  add(targetEnv);
  add(rtGlslangStage(kind));
  for(const auto& [name, value] : defines)
  {
    add(name);
    add(value);
  }
  add("--");
  add(source);
  return hex(h.result(), 40);
}

bool rtIsSpirv(std::span<const uint32_t> words) noexcept
{
  return words.size() >= 5 && words[0] == spirvMagic;
}

const char* rtSpirvProblem(std::span<const uint32_t> words) noexcept
{
  if(words.size() < 5)
    return "it is shorter than a SPIR-V header";
  if(words[0] != spirvMagic)
    return "it does not start with the SPIR-V magic number";
  // 0 | major | minor | 0, one byte each.
  const uint32_t version = words[1];
  if((version & 0xFF0000FFu) != 0 || ((version >> 16) & 0xFFu) != 1
     || ((version >> 8) & 0xFFu) > 6)
    return "its version is not SPIR-V 1.0 to 1.6";
  // The format's limit on ids (SPIR-V specification, universal limits).
  if(words[3] == 0 || words[3] > 0x3FFFFFu)
    return "its id bound is out of range";
  if(words[4] != 0)
    return "the reserved word of its header is not zero";
  for(std::size_t at = 5; at < words.size();)
  {
    const std::size_t length = words[at] >> 16;
    if(length == 0)
      return "it has an instruction of length zero";
    if(length > words.size() - at)
      return "an instruction runs past its end";
    at += length;
  }
  return nullptr;
}

uint32_t rtSpirvVersion(std::span<const uint32_t> words) noexcept
{
  return rtIsSpirv(words) ? words[1] : 0;
}

QString rtFindGlslang(const QProcessEnvironment& env, QString appDir)
{
  if(const QString set = env.value(QStringLiteral("SCORE_GLSLANG"));
     !set.isEmpty() && isExecutableFile(set))
    return QFileInfo{set}.absoluteFilePath();

  if(appDir.isEmpty() && QCoreApplication::instance())
    appDir = QCoreApplication::applicationDirPath();
  if(!appDir.isEmpty())
    if(const QString found = QStandardPaths::findExecutable(
           QStringLiteral("ossia-score-glslang"), {appDir});
       !found.isEmpty())
      return found;

  const QStringList names{QStringLiteral("glslang"), QStringLiteral("glslangValidator")};
  if(const QString sdk = env.value(QStringLiteral("VULKAN_SDK")); !sdk.isEmpty())
  {
    const QStringList dirs{sdk + QStringLiteral("/bin"), sdk + QStringLiteral("/Bin")};
    for(const auto& name : names)
      if(const QString found = QStandardPaths::findExecutable(name, dirs); !found.isEmpty())
        return found;
  }

  const QStringList path = env.value(QStringLiteral("PATH"))
                               .split(QDir::listSeparator(), Qt::SkipEmptyParts);
  if(!path.isEmpty())
    for(const auto& name : names)
      if(const QString found = QStandardPaths::findExecutable(name, path); !found.isEmpty())
        return found;
  return {};
}

RtSpirvResult rtLoadPrecompiled(const RtStageRequest& stage)
{
  RtSpirvResult res;
  if(stage.shaderFile.isEmpty())
  {
    res.error = "no shader file to look for precompiled SPIR-V next to";
    return res;
  }
  const std::string tag = rtStageFileTag(stage.kind, stage.name);
  const QString path = rtPrecompiledPath(stage.shaderFile, stage.kind, stage.name);
  if(!QFileInfo::exists(path))
  {
    res.error = "no precompiled SPIR-V (" + path.toStdString() + ")";
    return res;
  }

  const auto keys = readKeys(rtPrecompiledKeysPath(stage.shaderFile));
  const auto it = std::find_if(keys.begin(), keys.end(), [&](const auto& k) {
    return k.first == tag;
  });
  if(it == keys.end())
  {
    // Nothing says which shader it was compiled from: it may declare other
    // resources than the stage generated now.
    res.stale = true;
    res.error = "the precompiled SPIR-V " + path.toStdString() + " has no key in "
                + rtPrecompiledKeysPath(stage.shaderFile).toStdString()
                + ": it cannot be told to be the module of the shader as it is now";
    return res;
  }
  if(it->second != rtStageKey(stage.glsl))
  {
    res.stale = true;
    res.error = "the precompiled SPIR-V " + path.toStdString()
                + " is stale: the shader, or the code generated for it, changed since "
                  "it was compiled";
    return res;
  }

  res.spirv = readWords(path);
  if(res.spirv.empty())
  {
    res.error = path.toStdString() + " is not a SPIR-V module";
    // Why, when the file could be read as words at all.
    QFile f{path};
    if(f.open(QIODevice::ReadOnly))
    {
      const QByteArray bytes = f.readAll();
      if(bytes.size() % 4 != 0)
        res.error += ": its size is not a whole number of words";
      else if(const char* why = rtSpirvProblem(std::span<const uint32_t>{
                  reinterpret_cast<const uint32_t*>(bytes.constData()),
                  std::size_t(bytes.size()) / 4}))
        res.error += std::string{": "} + why;
    }
    return res;
  }
  res.origin = RtSpirvResult::Precompiled;
  return res;
}

bool rtWritePrecompiled(
    const RtStageRequest& stage, std::span<const uint32_t> spirv, QString* error)
{
  if(stage.shaderFile.isEmpty() || rtSpirvProblem(spirv))
  {
    if(error)
      *error = QStringLiteral("no shader file, or not a SPIR-V module");
    return false;
  }
  if(!writeWords(rtPrecompiledPath(stage.shaderFile, stage.kind, stage.name), spirv, error))
    return false;

  // The key of this stage replaces its line, or is added at the end.
  const std::string tag = rtStageFileTag(stage.kind, stage.name);
  const QString keysPath = rtPrecompiledKeysPath(stage.shaderFile);
  auto keys = readKeys(keysPath);
  const std::string key = rtStageKey(stage.glsl);
  const auto it = std::find_if(keys.begin(), keys.end(), [&](const auto& k) {
    return k.first == tag;
  });
  if(it != keys.end())
    it->second = key;
  else
    keys.emplace_back(tag, key);

  QByteArray text;
  for(const auto& [t, k] : keys)
  {
    text += t.c_str();
    text += ' ';
    text += k.c_str();
    text += '\n';
  }
  QSaveFile f{keysPath};
  if(!f.open(QIODevice::WriteOnly) || f.write(text) != text.size() || !f.commit())
  {
    if(error)
      *error = QStringLiteral("cannot write %1: %2").arg(keysPath, f.errorString());
    return false;
  }
  return true;
}

RtShaderCompiler RtShaderCompiler::locate(const QProcessEnvironment& env, QString cacheDir)
{
  RtShaderCompiler c;
  const bool userCache = cacheDir.isEmpty();
  if(userCache)
  {
    cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if(cacheDir.isEmpty())
      cacheDir = QDir::tempPath();
    cacheDir += QStringLiteral("/rt-spirv");
  }
  c.cacheDir = cacheDir;
  if(userCache)
  {
    // Every version of every stage that was ever compiled is in there.
    static std::once_flag pruned;
    std::call_once(pruned, [&] {
      score::TaskPool::instance().post([cacheDir] { rtPruneSpirvCache(cacheDir); });
    });
  }

  const QString exe = rtFindGlslang(env);
  if(exe.isEmpty())
    return c;

  // The version of an executable is asked once per process, not once per
  // shader: it is the same until the file changes.
  struct Probed
  {
    QString exe;
    QDateTime modified;
    qint64 size{};
    QString version;
  };
  static std::mutex probedMutex;
  static std::vector<Probed> probed;
  const QFileInfo exeInfo{exe};
  const QDateTime modified = exeInfo.lastModified();
  const qint64 size = exeInfo.size();
  {
    std::lock_guard lock{probedMutex};
    for(const Probed& known : probed)
      if(known.exe == exe && known.modified == modified && known.size == size)
      {
        c.version = known.version;
        c.executable = exe;
        return c;
      }
  }

  QProcess p;
  p.setProcessChannelMode(QProcess::MergedChannels);
  p.start(exe, {QStringLiteral("--version")});
  if(!runToEnd(p, kCompilerVersionTimeoutMs) || p.exitStatus() != QProcess::NormalExit)
    return c;
  // "Glslang Version: 11:16.6.0"
  const QString out = QString::fromUtf8(p.readAll());
  const QString marker = QStringLiteral("Glslang Version:");
  const qsizetype at = out.indexOf(marker);
  if(at < 0)
    return c;
  qsizetype end = out.indexOf(QLatin1Char('\n'), at);
  if(end < 0)
    end = out.size();
  c.version = out.mid(at + marker.size(), end - at - marker.size()).trimmed();
  if(c.version.isEmpty())
    return c;
  c.executable = exe;
  {
    std::lock_guard lock{probedMutex};
    std::erase_if(probed, [&](const Probed& known) { return known.exe == exe; });
    probed.push_back(Probed{exe, modified, size, c.version});
  }
  return c;
}

RtSpirvResult RtShaderCompiler::compile(
    const RtStageRequest& stage, const std::atomic_bool* cancel) const
{
  RtSpirvResult res;
  const std::string tag = rtStageFileTag(stage.kind, stage.name);
  if(executable.isEmpty())
  {
    res.error = "no glslang executable (SCORE_GLSLANG, next to score, $VULKAN_SDK/bin, PATH)";
    res.noCompiler = true;
    return res;
  }
  if(stage.targetEnv.empty())
  {
    res.error = "no Vulkan version to compile for";
    return res;
  }

  // The compiler names the author's lines by the file of their #line: a
  // source without a file gets a name, to be told from generated code.
  const std::string source = rtSourceForCompiler(
      stage.glsl,
      stage.shaderFile.isEmpty() ? std::string{"shader"} : stage.shaderFile.toStdString());
  const auto defines = rtPreambleDefines(stage.preamble);
  const std::string key
      = rtCacheKey(version.toStdString(), stage.targetEnv, stage.kind, defines, source);

  const QDir dir{cacheDir};
  const QString cached = dir.filePath(QString::fromStdString(key) + QStringLiteral(".spv"));
  if(QFileInfo::exists(cached))
  {
    res.spirv = readWords(cached);
    if(!res.spirv.empty())
    {
      res.origin = RtSpirvResult::Cache;
      // The time of its last use: rtPruneSpirvCache deletes the oldest.
      if(QFile f{cached}; f.open(QIODevice::ReadWrite | QIODevice::ExistingOnly))
        f.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
      return res;
    }
    // Not a module: compiled again below, which replaces it.
  }

  if(!QDir{}.mkpath(cacheDir))
  {
    res.error = "cannot create the cache directory " + cacheDir.toStdString();
    return res;
  }

  // Unique to this process and to this call, so that two instances, or two
  // threads of one, compiling the same stage do not write over each other;
  // the result is moved into place.
  static std::atomic<unsigned> serial{0};
  const QString base = QString::fromStdString(key) + QLatin1Char('.')
                       + QString::number(QCoreApplication::applicationPid())
                       + QLatin1Char('.') + QString::number(serial.fetch_add(1));
  const QString srcPath = dir.filePath(base + QStringLiteral(".glsl"));
  const QString outPath = dir.filePath(base + QStringLiteral(".tmp.spv"));
  const auto cleanup = [&] {
    QFile::remove(srcPath);
    QFile::remove(outPath);
  };
  {
    QFile f{srcPath};
    if(!f.open(QIODevice::WriteOnly)
       || f.write(source.data(), qint64(source.size())) != qint64(source.size()))
    {
      cleanup();
      res.error = "cannot write " + srcPath.toStdString();
      return res;
    }
  }

  QStringList args{
      QStringLiteral("--target-env"), QString::fromStdString(stage.targetEnv),
      QStringLiteral("--quiet"), QStringLiteral("-S"),
      QString::fromUtf8(rtGlslangStage(stage.kind).data())};
  for(const auto& [name, value] : defines)
    args << (QStringLiteral("-D") + QString::fromStdString(name)
             + (value.empty() ? QString{} : QLatin1Char('=') + QString::fromStdString(value)));
  args << QStringLiteral("-o") << outPath << srcPath;

  QProcess p;
  p.setProcessChannelMode(QProcess::MergedChannels);
  p.start(executable, args);
  if(!runToEnd(p, kCompilerRunTimeoutMs, cancel))
  {
    cleanup();
    if(cancel && cancel->load(std::memory_order_relaxed))
      res.error = tag + ": the compilation was cancelled";
    else
      res.error = tag + ": " + executable.toStdString() + " did not run to completion in "
                  + std::to_string(kCompilerRunTimeoutMs / 1000) + " seconds";
    return res;
  }
  const std::string log = p.readAll().toStdString();
  res.messages = rtParseCompilerLog(log, srcPath.toStdString());

  if(p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0)
  {
    cleanup();
    res.error = rtFormatCompilerMessages(res.messages, tag);
    if(res.error.empty())
      res.error = tag + ": glslang failed:\n" + log;
    return res;
  }

  res.spirv = readWords(outPath);
  if(res.spirv.empty())
  {
    cleanup();
    res.error = tag + ": glslang produced no SPIR-V module";
    return res;
  }
  QFile::remove(cached);
  QFile::rename(outPath, cached);
  cleanup();
  res.origin = RtSpirvResult::Compiled;
  return res;
}

int rtPruneSpirvCache(const QString& cacheDir, qint64 maxBytes)
{
  if(cacheDir.isEmpty())
    return 0;
  struct Entry
  {
    QString path;
    QDateTime used;
    qint64 size{};
  };
  std::vector<Entry> entries;
  qint64 total = 0;
  const auto files
      = QDir{cacheDir}.entryInfoList(QDir::Files | QDir::Hidden | QDir::NoSymLinks);
  entries.reserve(std::size_t(files.size()));
  for(const QFileInfo& f : files)
    if(isCacheEntryName(f.fileName()))
    {
      entries.push_back({f.absoluteFilePath(), f.lastModified(), f.size()});
      total += f.size();
    }
  if(total <= maxBytes)
    return 0;

  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
    return a.used < b.used;
  });
  int deleted = 0;
  for(const Entry& e : entries)
  {
    if(total <= maxBytes)
      break;
    // Used, or compiled again, since the directory was read.
    if(QFileInfo{e.path}.lastModified() != e.used)
      continue;
    if(QFile::remove(e.path))
    {
      total -= e.size;
      deleted++;
    }
  }
  return deleted;
}

RtSpirvResult rtAcquireSpirv(const RtShaderCompiler& compiler, const RtStageRequest& stage)
{
  RtSpirvResult pre = rtLoadPrecompiled(stage);
  if(pre)
    return pre;
  if(!compiler)
  {
    pre.error += "; and no glslang executable to compile it with (SCORE_GLSLANG, next to score, "
                 "$VULKAN_SDK/bin, PATH)";
    pre.noCompiler = true;
    return pre;
  }
  RtSpirvResult res = compiler.compile(stage);
  res.stale = pre.stale;
  return res;
}

std::vector<RtSpirvResult> rtAcquireSpirvAll(
    std::span<const RtStageRequest> stages, unsigned maxParallel,
    const QProcessEnvironment& env, QString cacheDir, const std::atomic_bool* cancel)
{
  std::vector<RtSpirvResult> results(stages.size());
  std::vector<std::size_t> todo;
  for(std::size_t i = 0; i < stages.size(); i++)
  {
    if(!stages[i].shaderFile.isEmpty())
      results[i] = rtLoadPrecompiled(stages[i]);
    if(!results[i])
      todo.push_back(i);
  }
  if(todo.empty())
    return results;

  const RtShaderCompiler compiler = RtShaderCompiler::locate(env, std::move(cacheDir));
  const auto one = [&](std::size_t i) {
    const bool stale = results[i].stale;
    if(!compiler)
    {
      if(results[i].error.empty())
        results[i].error = "no precompiled module";
      results[i].error += "; and no glslang executable to compile it with (SCORE_GLSLANG, next to score, "
                          "$VULKAN_SDK/bin, PATH)";
      results[i].noCompiler = true;
      return;
    }
    if(cancel && cancel->load(std::memory_order_relaxed))
    {
      results[i].error = "the compilation was cancelled";
      return;
    }
    results[i] = compiler.compile(stages[i], cancel);
    results[i].stale = stale;
  };

  if(maxParallel == 0)
    maxParallel = std::max(1u, std::thread::hardware_concurrency());
  const std::size_t workers = std::min<std::size_t>(maxParallel, todo.size());
  if(workers <= 1 || !compiler)
  {
    for(std::size_t i : todo)
      one(i);
    return results;
  }
  // Each worker takes the next stage nobody has taken: a QProcess lives in
  // the thread that waits for it. Nothing leaves a worker: what a stage
  // throws is that stage's error.
  std::atomic<std::size_t> next{0};
  const auto failed = [&](std::size_t i, const char* why) noexcept {
    try
    {
      results[i] = {};
      results[i].error = std::string{"the stage could not be compiled: "} + why;
    }
    catch(...)
    {
      // Not even memory for the message: the stage has no module, which
      // says as much.
    }
  };
  const auto work = [&]() noexcept {
    for(std::size_t k = next.fetch_add(1); k < todo.size(); k = next.fetch_add(1))
    {
      try
      {
        one(todo[k]);
      }
      catch(const std::exception& e)
      {
        failed(todo[k], e.what());
      }
      catch(...)
      {
        failed(todo[k], "unknown error");
      }
    }
  };
  // The calling thread is one of the workers: the stages are compiled even
  // when no other thread can be started.
  std::vector<std::thread> threads;
  try
  {
    threads.reserve(workers - 1);
    for(std::size_t w = 1; w < workers; w++)
      threads.emplace_back(work);
  }
  catch(const std::system_error&)
  {
    // No more threads to be had: the ones there are do the work.
  }
  catch(const std::bad_alloc&)
  {
  }
  work();
  for(auto& t : threads)
    t.join();
  return results;
}
}

#endif
