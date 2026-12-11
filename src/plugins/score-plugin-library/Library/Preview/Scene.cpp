#include "Scene.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QUrl>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Library::Preview
{
namespace
{
namespace scene_detail
{
constexpr int MiB = 1024 * 1024;
constexpr int maxJson = MiB, maxBuffers = 16 * MiB, maxObj = 4 * MiB;
constexpr int maxVertices = 32768, maxIndices = 98304, maxEdges = 32768;
constexpr int maxObjects = 2048, maxResources = 128;

Result blocked(QString message)
{
  Result result;
  result.blocker = std::move(message);
  return result;
}

bool validPart(const QString& s)
{
  if(s.isEmpty() || s.size() > 255 || s == "." || s == ".." || s.endsWith('.')
     || s.endsWith(' '))
    return false;
  for(QChar c : s)
    if(!c.isPrint() || QStringLiteral("/\\:*?\"<>|").contains(c))
      return false;
  const auto base = s.section('.', 0, 0).trimmed().toUpper();
  return base != "CON" && base != "PRN" && base != "AUX" && base != "NUL"
         && base != "CONIN$" && base != "CONOUT$"
         && !(base.size() == 4 && (base.startsWith("COM") || base.startsWith("LPT"))
              && (base.back().isDigit() || QStringLiteral("¹²³").contains(base.back())));
}

QString relativeName(const QString& uri)
{
  if(uri.isEmpty() || uri.size() > 1024 || uri.contains('\\') || uri.contains('#')
     || uri.contains('?') || uri.startsWith('/'))
    return {};
  const QUrl url{uri, QUrl::StrictMode};
  if(!url.isValid() || !url.isRelative() || !url.authority().isEmpty())
    return {};
  QStringList parts;
  for(const auto& encoded : uri.split('/'))
  {
    const auto part = QUrl::fromPercentEncoding(encoded.toUtf8());
    if(part == ".")
      continue;
    if(!validPart(part) || part.contains(QChar::ReplacementCharacter) || parts.size() >= 32)
      return {};
    parts.push_back(part);
  }
  return parts.join('/');
}

class LocalDirectory
{
#ifdef Q_OS_WIN
  QString root;
  struct Locks
  {
    std::vector<HANDLE> items;
    ~Locks() { for(auto h : items) CloseHandle(h); }
  } rootLocks;
  static HANDLE openPart(const QString& path, bool dir)
  {
    const auto native = QDir::toNativeSeparators(path);
    HANDLE h = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),
                           dir ? FILE_READ_ATTRIBUTES : GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT
                                   | (dir ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);
    if(h == INVALID_HANDLE_VALUE)
      return h;
    BY_HANDLE_FILE_INFORMATION info{};
    if(GetFileType(h) == FILE_TYPE_DISK && GetFileInformationByHandle(h, &info)
       && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
       && bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == dir)
      return h;
    CloseHandle(h);
    return INVALID_HANDLE_VALUE;
  }
#else
  int root{-1};
  static constexpr int dirFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#endif
public:
  explicit LocalDirectory(const QString& directory)
  {
    const auto path = QDir::fromNativeSeparators(QFileInfo{directory}.canonicalFilePath());
    if(path.isEmpty() || path.startsWith("//") || path.size() > 4096 || path.count('/') > 128)
      return;
#ifdef Q_OS_WIN
    if(path.size() < 3 || path.mid(1, 2) != ":/" || !path.front().isLetter())
      return;
    auto prefix = path.left(3);
    const auto native = QDir::toNativeSeparators(prefix);
    if(GetDriveTypeW(reinterpret_cast<LPCWSTR>(native.utf16())) == DRIVE_REMOTE)
      return;
    for(const auto& part : path.mid(3).split('/', Qt::SkipEmptyParts))
    {
      if(!validPart(part))
        return;
      prefix = QDir{prefix}.filePath(part);
      auto h = openPart(prefix, true);
      if(h == INVALID_HANDLE_VALUE)
        return;
      rootLocks.items.push_back(h);
    }
    root = prefix;
#else
    if(!path.startsWith('/'))
      return;
    root = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
#endif
  }
  ~LocalDirectory()
  {
#ifndef Q_OS_WIN
    if(root >= 0) ::close(root);
#endif
  }
  bool open(const QString& relative, QFile& file) const
  {
    const auto parts = relative.split('/');
#ifdef Q_OS_WIN
    if(root.isEmpty()) return false;
    auto prefix = root;
    Locks held;
#else
    int parent = root;
    if(parent < 0) return false;
#endif
    for(qsizetype i = 0; i < parts.size(); ++i)
    {
      const bool last = i + 1 == parts.size();
#ifdef Q_OS_WIN
      prefix = QDir{prefix}.filePath(parts[i]);
      auto h = openPart(prefix, !last);
      if(h == INVALID_HANDLE_VALUE) return false;
      if(!last) { held.items.push_back(h); continue; }
      const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_RDONLY | _O_BINARY);
      if(fd < 0) { CloseHandle(h); return false; }
      if(file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) return true;
      _close(fd);
#else
      const int fd = ::openat(parent, QFile::encodeName(parts[i]).constData(),
                              last ? O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW : dirFlags);
      if(parent != root) ::close(parent);
      if(fd < 0) return false;
      if(!last) { parent = fd; continue; }
      struct stat s{};
      if(::fstat(fd, &s) == 0 && S_ISREG(s.st_mode)
         && file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) return true;
      ::close(fd);
#endif
    }
    return false;
  }
};

bool readBytes(QFile& f, QByteArray& out, int limit, std::stop_token stop)
{
  const auto size = f.size();
  if(size < 0 || size > limit || stop.stop_requested()) return false;
  out.resize(size);
  for(qint64 pos = 0; pos < size;)
  {
    if(stop.stop_requested()) return false;
    const auto n = f.read(out.data() + pos, std::min<qint64>(65536, size - pos));
    if(n <= 0) return false;
    pos += n;
  }
  return true;
}

using Point = std::array<float, 3>;
struct Geometry
{
  std::vector<Point> points;
  std::vector<std::pair<int, int>> edges;
  bool truncated{};
  void edge(int a, int b)
  {
    if(edges.size() < maxEdges) edges.emplace_back(a, b);
    else truncated = true;
  }
  void draw(Result& result, std::stop_token stop) const
  {
    if(points.empty()) return;
    auto low = points.front(), high = low;
    const auto project = [](const Point& v) {
      return QPointF{double(v[0]) - 0.6 * v[2], -double(v[1]) + 0.35 * v[2]};
    };
    auto lo = project(low), hi = lo;
    for(const auto& p : points)
    {
      if(stop.stop_requested()) return;
      for(int i = 0; i < 3; ++i) { low[i] = std::min(low[i], p[i]); high[i] = std::max(high[i], p[i]); }
      const auto v = project(p);
      lo = {std::min(lo.x(), v.x()), std::min(lo.y(), v.y())};
      hi = {std::max(hi.x(), v.x()), std::max(hi.y(), v.y())};
    }
    const auto label = [](const Point& p) { return QStringLiteral("(%1, %2, %3)").arg(p[0]).arg(p[1]).arg(p[2]); };
    result.description += QStringLiteral("\n%1 vertices; mesh-local bounds %2 to %3.")
                              .arg(points.size()).arg(label(low), label(high));
    if(truncated) result.description += QStringLiteral(" Edge display limited to 32768.");
    const auto center = (lo + hi) / 2;
    const auto span = std::max(hi.x() - lo.x(), hi.y() - lo.y());
    const double scale = span > 0 ? 236. / span : 1.;
    const auto pixel = [&](int i) { return QPointF{128, 128} + (project(points[i]) - center) * scale; };
    QImage image{256, 256, QImage::Format_RGB32};
    image.fill(qRgb(24, 28, 34));
    QPainter painter{&image};
    painter.setPen(QColor{115, 190, 225});
    for(auto [a, b] : edges)
    {
      if(stop.stop_requested()) return;
      painter.drawLine(pixel(a), pixel(b));
    }
    painter.setPen(QColor{220, 232, 240});
    for(int i = 0; i < int(points.size()); ++i)
    {
      if(stop.stop_requested()) return;
      painter.drawPoint(pixel(i));
    }
    painter.end();
    result.image = std::move(image);
  }
};

int number(QJsonValue value, int fallback = -1)
{
  const int n = value.toInt(-1);
  return value.isUndefined() ? fallback : (n < 0 ? -1 : n);
}

struct Document
{
  const LocalDirectory& dir;
  std::stop_token stop;
  Result result;
  Geometry geometry;
  QJsonArray buffers, views, accessors;
  QList<QByteArray> loaded;
  int bytesLeft{maxBuffers};
  int indicesLeft{maxIndices};
  int unavailable{};

  bool fail(QString message)
  {
    if(result.blocker.isEmpty()) result.blocker = std::move(message);
    return false;
  }
  bool companion(const QString& uri, QFile& f, QString& name)
  {
    name = relativeName(uri);
    if(name.isEmpty() || !dir.open(name, f))
    {
      if(++unavailable <= 8)
      {
        if(!result.blocker.isEmpty()) result.blocker += '\n';
        result.blocker += name.isEmpty() ? QStringLiteral("Rejected unsafe or external resource URI.")
                                         : QStringLiteral("Missing, linked or unreadable resource: %1").arg(name);
      }
      else if(unavailable == 9)
        result.blocker += QStringLiteral("\nMore unavailable resources.");
      return false;
    }
    if(!result.companions.contains(name)) result.companions.push_back(name);
    return true;
  }
  bool resources(QJsonObject json, QByteArray bin)
  {
    loaded.resize(buffers.size());
    for(int i = 0; i < buffers.size(); ++i)
    {
      if(stop.stop_requested()) return false;
      const auto b = buffers[i].toObject();
      const int n = number(b.value("byteLength"));
      if(n <= 0 || n > bytesLeft) return fail("Invalid buffer length or 16 MiB buffer limit exceeded.");
      const auto uri = b.value("uri");
      auto& data = loaded[i];
      if(uri.isUndefined())
      {
        if(i != 0 || bin.size() < n || bin.size() > n + 3) return fail("Missing or invalid GLB binary buffer.");
        bin.truncate(n); data = std::move(bin);
      }
      else if(const auto text = uri.toString(); text.startsWith("data:"))
      {
        constexpr QLatin1String octets{"data:application/octet-stream;base64,"};
        constexpr QLatin1String gltf{"data:application/gltf-buffer;base64,"};
        const int prefix = text.startsWith(octets) ? octets.size() : text.startsWith(gltf) ? gltf.size() : 0;
        if(!prefix) return fail("Unsupported embedded buffer URI type.");
        auto decoded = QByteArray::fromBase64Encoding(text.mid(prefix).toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
        if(!decoded || decoded.decoded.size() != n) return fail("Malformed embedded buffer.");
        data = std::move(decoded.decoded);
      }
      else
      {
        QFile file; QString name;
        if(!companion(text, file, name)) continue;
        if(file.size() < n || !readBytes(file, data, bytesLeft, stop)) return fail("Truncated buffer or buffer read limit exceeded.");
      }
      bytesLeft -= data.size();
      data.truncate(n);
    }
    for(const auto& image : json.value("images").toArray())
    {
      if(stop.stop_requested()) return false;
      const auto obj = image.toObject();
      const auto uri = obj.value("uri");
      if(uri.isUndefined())
      {
        const int id = number(obj.value("bufferView"));
        if(id < 0 || id >= views.size()) return fail("Invalid image buffer view.");
      }
      else if(!uri.toString().startsWith("data:"))
      {
        QFile file; QString name;
        companion(uri.toString(), file, name);
      }
    }
    return result.blocker.isEmpty();
  }

  struct Stream { const char* p{}; int stride{}, count{}, component{}; };
  bool stream(int id, bool position, Stream& out)
  {
    if(id < 0 || id >= accessors.size()) return fail("Invalid primitive accessor.");
    const auto a = accessors[id].toObject();
    if(a.contains("sparse")) return fail("Sparse geometry accessors are not supported for thumbnails.");
    const int view = number(a.value("bufferView"));
    if(view < 0 || view >= views.size()) return fail("Invalid geometry buffer view.");
    const auto v = views[view].toObject();
    const int buf = number(v.value("buffer")), offset = number(v.value("byteOffset"), 0),
              len = number(v.value("byteLength")), start = number(a.value("byteOffset"), 0);
    out.count = number(a.value("count")); out.component = number(a.value("componentType"));
    const int width = position ? (out.component == 5126 ? 12 : 0)
                               : out.component == 5121 ? 1 : out.component == 5123 ? 2 : out.component == 5125 ? 4 : 0;
    out.stride = number(v.value("byteStride"), width);
    if(!width || a.value("type").toString() != (position ? "VEC3" : "SCALAR"))
      return fail("Unsupported position or index encoding.");
    if(buf < 0 || buf >= loaded.size() || offset < 0 || len <= 0 || start < 0
       || out.count <= 0 || out.stride < width || out.stride > 252
       || qint64(offset) + len > loaded[buf].size()
       || qint64(start) + qint64(out.count - 1) * out.stride + width > len)
      return fail("Geometry accessor exceeds its buffer view.");
    out.p = loaded[buf].constData() + offset + start;
    return true;
  }

  bool primitive(QJsonObject obj)
  {
    const int mode = number(obj.value("mode"), 4);
    if(mode < 0 || mode > 6) return fail("Invalid primitive topology.");
    Stream pos;
    if(!stream(number(obj.value("attributes").toObject().value("POSITION")), true, pos)) return false;
    const int base = geometry.points.size();
    if(pos.count > maxVertices - base) return fail("Scene exceeds 32768 thumbnail vertices.");
    for(int i = 0; i < pos.count; ++i)
    {
      if(stop.stop_requested()) return false;
      Point p;
      for(int c = 0; c < 3; ++c)
      {
        p[c] = std::bit_cast<float>(qFromLittleEndian<quint32>(pos.p + i * pos.stride + 4 * c));
        if(!std::isfinite(p[c])) return fail("Nonfinite vertex coordinate.");
      }
      geometry.points.push_back(p);
    }
    Stream idx;
    if(obj.contains("indices") && !stream(number(obj.value("indices")), false, idx)) return false;
    const int n = idx.p ? idx.count : pos.count;
    if(n > indicesLeft) return fail("Scene exceeds 98304 primitive indices.");
    indicesLeft -= n;
    if((mode == 1 && n % 2) || (mode == 4 && n % 3)) return fail("Incomplete line or triangle primitive.");
    int first{}, previous{}, before{};
    for(int i = 0; i < n; ++i)
    {
      if(stop.stop_requested()) return false;
      quint32 local = i;
      if(idx.p)
      {
        const auto* p = idx.p + i * idx.stride;
        local = idx.component == 5121 ? quint8(*p) : idx.component == 5123 ? qFromLittleEndian<quint16>(p) : qFromLittleEndian<quint32>(p);
      }
      if(local >= quint32(pos.count)) return fail("Primitive index is outside its position accessor.");
      const int v = base + local;
      if(i == 0) first = v;
      if(mode == 1 && i % 2) geometry.edge(previous, v);
      if((mode == 2 || mode == 3) && i) geometry.edge(previous, v);
      if(mode == 2 && i + 1 == n) geometry.edge(v, first);
      if((mode == 4 && i % 3 == 2) || (mode >= 5 && i >= 2))
      {
        int a = mode == 6 ? first : before;
        geometry.edge(a, previous); geometry.edge(previous, v); geometry.edge(v, a);
      }
      before = previous; previous = v;
    }
    return true;
  }

  bool hierarchy(const QJsonArray& nodes, int meshCount, const QJsonObject& root)
  {
    std::vector<int> parent(nodes.size(), -1);
    for(int i = 0; i < nodes.size(); ++i)
    {
      const auto node = nodes[i].toObject();
      if(!nodes[i].isObject() || (node.contains("children") && !node.value("children").isArray()))
        return fail("Malformed scene node.");
      if(node.contains("mesh") && (number(node.value("mesh")) < 0 || number(node.value("mesh")) >= meshCount))
        return fail("Invalid node mesh reference.");
      for(const auto& child : node.value("children").toArray())
      {
        if(stop.stop_requested()) return false;
        const int c = number(child);
        if(c < 0 || c >= nodes.size() || parent[c] >= 0) return fail("Invalid or multiply parented node.");
        parent[c] = i;
      }
    }
    const auto scenes = root.value("scenes").toArray();
    const int current = number(root.value("scene"));
    if(root.contains("scene") && (current < 0 || current >= scenes.size()))
      return fail("Invalid default scene.");
    for(int i = 0; i < scenes.size(); ++i)
    {
      const auto scene = scenes[i].toObject();
      if(!scenes[i].isObject() || (scene.contains("nodes") && !scene.value("nodes").isArray()))
        return fail("Malformed scene roots.");
      const auto roots = scene.value("nodes").toArray();
      QStringList labels;
      for(const auto& node : roots)
      {
        if(stop.stop_requested()) return false;
        const int id = number(node);
        if(id < 0 || id >= nodes.size() || parent[id] >= 0) return fail("Invalid scene root node.");
        if(i < 12 && labels.size() < 8) labels.push_back(QString::number(id));
      }
      if(i < 12)
      {
        if(roots.size() > 8) labels.push_back(QStringLiteral("…"));
        result.description += QStringLiteral("\nScene %1%2: %3 (roots: %4)").arg(i)
            .arg(i == current ? QStringLiteral(" [default]") : QString{},
                 scene.value("name").toString().left(64).simplified(), labels.join(", "));
      }
    }
    std::vector<std::pair<int, int>> stack;
    for(int i = int(nodes.size()) - 1; i >= 0; --i)
      if(parent[i] < 0) stack.emplace_back(i, 0);
    int seen = 0;
    while(!stack.empty())
    {
      if(stop.stop_requested()) return false;
      auto [id, depth] = stack.back(); stack.pop_back();
      const auto node = nodes[id].toObject();
      if(++seen <= 48)
      {
        const auto name = node.value("name").toString().left(64).simplified();
        result.description += '\n' + QString(std::min(12, depth) * 2, ' ')
                              + QStringLiteral("Node %1: %2").arg(id).arg(name);
        if(node.contains("mesh")) result.description += QStringLiteral(" [mesh %1]").arg(number(node.value("mesh")));
      }
      const auto children = node.value("children").toArray();
      for(int j = int(children.size()) - 1; j >= 0; --j) stack.emplace_back(number(children[j]), depth + 1);
    }
    if(seen > 48) result.description += QStringLiteral("\n… %1 more nodes").arg(seen - 48);
    return seen == nodes.size() || fail("Cycle in scene hierarchy.");
  }

  void gltf(QByteArray input, bool glb)
  {
    QByteArray json, bin;
    if(glb)
    {
      if(input.size() < 20 || input.first(4) != "glTF" || qFromLittleEndian<quint32>(input.constData() + 4) != 2
         || qFromLittleEndian<quint32>(input.constData() + 8) != quint32(input.size()))
      { fail("Malformed or unsupported GLB v2 header."); return; }
      for(qsizetype offset = 12, chunk = 0; offset < input.size(); ++chunk)
      {
        if(stop.stop_requested()) return;
        if(input.size() - offset < 8) { fail("Truncated GLB chunk."); return; }
        const auto length = qFromLittleEndian<quint32>(input.constData() + offset);
        const auto type = qFromLittleEndian<quint32>(input.constData() + offset + 4);
        offset += 8;
        if(length % 4 || length > input.size() - offset || (!chunk && type != 0x4e4f534a))
        { fail("Invalid GLB chunk length or order."); return; }
        if(type == 0x4e4f534a)
        {
          if(chunk || length > maxJson) { fail("Invalid or oversized GLB JSON chunk."); return; }
          json = QByteArray::fromRawData(input.constData() + offset, length);
        }
        else if(type == 0x004e4942)
        {
          if(chunk != 1 || length > maxBuffers) { fail("Invalid GLB binary chunk."); return; }
          bin = QByteArray::fromRawData(input.constData() + offset, length);
        }
        offset += length;
      }
    }
    else json = std::move(input);
    auto doc = QJsonDocument::fromJson(json);
    auto root = doc.object();
    if(!doc.isObject() || root.value("asset").toObject().value("version").toString() != "2.0")
    { fail("Malformed or unsupported glTF 2.0 document."); return; }
    for(auto key : {"nodes", "scenes", "meshes", "materials", "animations", "buffers", "bufferViews", "accessors", "images", "extensionsRequired"})
      if(root.contains(key) && (!root.value(key).isArray() || root.value(key).toArray().size() > maxObjects))
      { fail("Malformed scene array or 2048 object limit exceeded."); return; }
    const auto meshes = root.value("meshes").toArray(), nodes = root.value("nodes").toArray();
    result.description = QStringLiteral("%1\nScenes: %2, nodes: %3, meshes: %4, materials: %5, animations: %6")
                             .arg(glb ? "GLB v2" : "glTF 2.0").arg(root.value("scenes").toArray().size()).arg(nodes.size())
                             .arg(meshes.size()).arg(root.value("materials").toArray().size()).arg(root.value("animations").toArray().size());
    if(!hierarchy(nodes, meshes.size(), root)) return;
    if(!root.value("extensionsRequired").toArray().isEmpty()) { fail("Scene requires unsupported glTF extensions."); return; }
    buffers = root.value("buffers").toArray(); views = root.value("bufferViews").toArray(); accessors = root.value("accessors").toArray();
    if(buffers.size() + root.value("images").toArray().size() > maxResources) { fail("Scene exceeds 128 resource entries."); return; }
    if(!resources(root, std::move(bin))) return;
    int primitives = 0;
    for(const auto& mesh : meshes)
    {
      const auto prims = mesh.toObject().value("primitives").toArray();
      if(prims.isEmpty() || primitives + prims.size() > maxObjects) { fail("Invalid mesh or 2048 primitive limit exceeded."); return; }
      for(const auto& prim : prims) if(!primitive(prim.toObject())) return;
      primitives += prims.size();
    }
    result.description += QStringLiteral("\nPrimitives: %1. Transforms and animation are not applied.").arg(primitives);
    if(!primitives) { fail("No mesh geometry to preview."); return; }
    geometry.draw(result, stop);
  }
};

QByteArrayView token(QByteArrayView& line)
{
  line = line.trimmed();
  qsizetype i = 0;
  while(i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
  const auto word = line.first(i);
  line = line.sliced(i);
  return word;
}

void obj(Document& d, QByteArrayView data)
{
  d.result.description = QStringLiteral("Wavefront OBJ");
  int faces = 0, refs = 0, materials = 0;
  while(!data.isEmpty())
  {
    if(d.stop.stop_requested()) return;
    const auto end = data.indexOf('\n');
    auto line = end < 0 ? data : data.first(end);
    data = end < 0 ? QByteArrayView{} : data.sliced(end + 1);
    if(line.size() > 16384) { d.fail("OBJ line exceeds 16 KiB."); return; }
    if(auto c = line.indexOf('#'); c >= 0) line = line.first(c);
    const auto op = token(line);
    if(op == "v")
    {
      if(d.geometry.points.size() == maxVertices) { d.fail("OBJ exceeds 32768 thumbnail vertices."); return; }
      Point p;
      for(auto& component : p)
      {
        const auto t = token(line);
        bool ok{};
        component = t.toFloat(&ok);
        if(!ok || !std::isfinite(component))
        { d.fail("Malformed OBJ vertex coordinate."); return; }
      }
      d.geometry.points.push_back(p);
    }
    else if(op == "f" || op == "l")
    {
      int count = 0, first{}, previous{};
      for(auto t = token(line); !t.isEmpty(); t = token(line))
      {
        if(++refs > maxIndices) { d.fail("OBJ exceeds 98304 vertex references."); return; }
        if(auto slash = t.indexOf('/'); slash >= 0) t = t.first(slash);
        int id{};
        const auto [last, ec] = std::from_chars(t.data(), t.data() + t.size(), id);
        if(ec != std::errc{} || last != t.data() + t.size() || !id) { d.fail("Malformed OBJ vertex reference."); return; }
        id = id < 0 ? int(d.geometry.points.size()) + id : id - 1;
        if(id < 0 || id >= int(d.geometry.points.size())) { d.fail("OBJ index outside vertex list."); return; }
        if(!count) first = id; else d.geometry.edge(previous, id);
        previous = id; ++count;
      }
      if(count < (op == "f" ? 3 : 2)) { d.fail("Incomplete OBJ face or line."); return; }
      if(op == "f") { d.geometry.edge(previous, first); ++faces; }
    }
    else if(op == "mtllib")
    {
      if(++materials > maxResources) { d.fail("OBJ exceeds 128 material library entries."); return; }
      QFile file; QString name;
      if(d.companion(QString::fromUtf8(line.trimmed()), file, name))
        d.fail("Material file found. Textures inside it are not previewed.");
    }
    else if(op == "call" || op == "csh") d.fail("External OBJ commands are not supported.");
  }
  if(d.geometry.points.empty()) { d.fail("No OBJ vertices to preview."); return; }
  d.result.description += QStringLiteral(" (faces: %1)").arg(faces);
  d.geometry.draw(d.result, d.stop);
}

Result inspect(const QString& path, std::stop_token stop)
{
  if(stop.stop_requested()) return blocked("Scene preview cancelled.");
  const auto local = QDir::fromNativeSeparators(path);
  if(!QDir::isAbsolutePath(local) || local.startsWith("//") || local.contains(QChar::Null) || local.contains("://"))
    return blocked("Only local scene files are supported.");
  QFileInfo info{local};
  const auto ext = info.suffix().toLower();
  if(ext != "glb" && ext != "gltf" && ext != "obj")
    return blocked(QStringLiteral("No local scene preview for .%1; supported formats: GLB v2, glTF 2.0, OBJ.").arg(ext.left(20)));
  if(!validPart(info.fileName())) return blocked("Unsafe scene filename.");
  LocalDirectory dir{info.absolutePath()};
  QFile file;
  if(!dir.open(info.fileName(), file)) return blocked("Missing, linked or unreadable local scene.");
  QByteArray bytes;
  const int limit = ext == "glb" ? maxBuffers + maxJson + 28 : ext == "obj" ? maxObj : maxJson;
  if(!readBytes(file, bytes, limit, stop))
    return blocked(stop.stop_requested() ? "Scene preview cancelled." : "Scene exceeds byte limit or could not be read.");
  Document d{dir, stop};
  if(ext == "obj") obj(d, bytes);
  else d.gltf(std::move(bytes), ext == "glb");
  return stop.stop_requested() ? blocked("Scene preview cancelled.") : std::move(d.result);
}
}
}

Result inspectScene(const QString& path, std::stop_token stop)
{
  return scene_detail::inspect(path, stop);
}
}
