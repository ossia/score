#include "Serialization.hpp"

#include <State/ValueSerialization.hpp>

#include <score/serialization/JSONParse.hpp>

#include <ossia/math/safe_math.hpp>

#include <QByteArray>
#include <QIODevice>

#include <cstring>

namespace Dataset
{
namespace
{
template <typename T>
void writeBlock(JSONReader& r, const std::vector<T>& data, bool as_array)
{
  if(!as_array)
  {
    const auto raw = QByteArray::fromRawData(
        reinterpret_cast<const char*>(data.data()), qsizetype(data.size() * sizeof(T)));
    const auto b64 = raw.toBase64();
    r.stream.String(b64.constData(), b64.size());
    return;
  }

  r.stream.StartArray();
  for(T v : data)
  {
    if constexpr(std::is_same_v<T, float>)
    {
      // NaN is a missing cell; the document parser takes no NaN or Infinity
      if(ossia::safe_isnan(v))
        r.stream.Null();
      else if(ossia::safe_isinf(v))
        r.stream.String(v > 0 ? "inf" : "-inf");
      else
        r.stream.Double(v);
    }
    else if constexpr(std::is_same_v<T, int64_t>)
      r.stream.Int64(v);
    else
      r.stream.Uint64(v);
  }
  r.stream.EndArray();
}

template <typename T>
bool readBlock(const rapidjson::Value& v, std::vector<T>& out)
{
  out.clear();
  if(v.IsString())
  {
    auto res = QByteArray::fromBase64Encoding(
        QByteArray::fromRawData(v.GetString(), v.GetStringLength()),
        QByteArray::AbortOnBase64DecodingErrors);
    if(!res || res.decoded.size() % sizeof(T) != 0)
      return false;
    out.resize(res.decoded.size() / sizeof(T));
    if(!out.empty())
      std::memcpy(out.data(), res.decoded.constData(), res.decoded.size());
    return true;
  }
  if(!v.IsArray())
    return false;

  const auto& arr = v.GetArray();
  out.reserve(arr.Size());
  for(const auto& e : arr)
  {
    if constexpr(std::is_same_v<T, float>)
    {
      float f{};
      if(e.IsNumber())
        f = float(e.GetDouble());
      else if(e.IsNull())
        ossia::safe_set_nan(f);
      else if(e.IsString() && std::string_view(e.GetString()) == "inf")
        ossia::safe_set_inf(f);
      else if(e.IsString() && std::string_view(e.GetString()) == "-inf")
        ossia::safe_set_inf(f, true);
      else
        return false;
      out.push_back(f);
    }
    else if constexpr(std::is_same_v<T, int64_t>)
    {
      if(!e.IsInt64())
        return false;
      out.push_back(e.GetInt64());
    }
    else
    {
      if(!e.IsUint64())
        return false;
      out.push_back(e.GetUint64());
    }
  }
  return true;
}

bool validType(int t) noexcept
{
  return (t >= int(ossia::val_type::FLOAT) && t <= int(ossia::val_type::MAP))
         || t == int(ossia::val_type::NONE);
}

// Raw data in parts an int can count: Qt before 6.7 takes an int length, and
// a block can be larger.
constexpr qint64 rawPart = qint64(1) << 30;

template <typename T>
void writeRaw(QDataStream& s, const std::vector<T>& v)
{
  s << quint64(v.size());
  auto p = reinterpret_cast<const char*>(v.data());
  for(qint64 left = qint64(v.size() * sizeof(T)); left > 0 && s.status() == QDataStream::Ok;)
  {
    const int n = int(std::min(left, rawPart));
    // A destination that cannot hold it: the stream says so
    if(s.writeRawData(p, n) != n)
      s.setStatus(QDataStream::WriteFailed);
    p += n;
    left -= n;
  }
}

template <typename T>
bool readRaw(QDataStream& s, std::vector<T>& v)
{
  quint64 n{};
  s >> n;
  auto dev = s.device();
  if(s.status() != QDataStream::Ok || !dev
     || n > quint64(dev->bytesAvailable()) / sizeof(T))
    return false;
  v.resize(n);
  auto p = reinterpret_cast<char*>(v.data());
  for(qint64 left = qint64(n * sizeof(T)); left > 0;)
  {
    const int k = int(std::min(left, rawPart));
    if(s.readRawData(p, k) != k)
      return false;
    p += k;
    left -= k;
  }
  return true;
}

template <typename T>
bool readRaw(QDataStream& s, SharedVector<T>& out)
{
  std::vector<T> v;
  if(!readRaw(s, v))
    return false;
  out = std::move(v);
  return true;
}
}

void serializeTable(JSONReader& r, const Table& t)
{
  const bool small = t.rows * int64_t(std::max<std::size_t>(t.columns.size(), 1))
                     < jsonArrayCellLimit;

  r.stream.StartObject();
  r.obj["Rows"] = t.rows;
  r.obj["Rate"] = t.rate;
  if(!t.time.empty())
  {
    r.stream.Key("Time");
    writeBlock(r, t.time.get(), small);
  }

  r.stream.Key("Columns");
  r.stream.StartArray();
  for(const auto& c : t.columns)
  {
    r.stream.StartObject();
    r.obj["Name"] = c.name;
    r.obj["Unit"] = c.unit;
    r.obj["Storage"] = int(c.storage);
    r.obj["Type"] = int(c.type);
    r.obj["Width"] = c.width;
    r.obj["Offset"] = c.offset;
    r.stream.EndObject();
  }
  r.stream.EndArray();

  r.stream.Key("Numeric");
  r.stream.StartArray();
  for(const auto& b : t.numericBlocks)
    writeBlock(r, b.get(), small);
  r.stream.EndArray();

  r.stream.Key("Ragged");
  r.stream.StartArray();
  for(const auto& rc : t.ragged)
  {
    r.stream.StartObject();
    r.stream.Key("Values");
    writeBlock(r, rc.values.get(), small);
    r.stream.Key("Offsets");
    writeBlock(r, rc.offsets.get(), small);
    r.stream.EndObject();
  }
  r.stream.EndArray();

  r.stream.Key("Generic");
  r.stream.StartArray();
  for(const auto& g : t.generic)
  {
    r.stream.StartArray();
    for(const auto& v : g)
      r.readFrom(v);
    r.stream.EndArray();
  }
  r.stream.EndArray();
  r.stream.EndObject();
}

std::shared_ptr<Table> deserializeTable(const rapidjson::Value& v)
{
  if(!v.IsObject())
    return {};
  auto t = std::make_shared<Table>();
  JSONWriter w{v};
  auto& obj = w.obj;

  if(!score::parseJsonField(obj, "Rows", t->rows) || t->rows < 0)
    return {};
  score::parseJsonField(obj, "Rate", t->rate);
  if(auto time = obj.tryGet("Time"))
  {
    std::vector<int64_t> v;
    if(!readBlock(time->obj, v))
      return {};
    t->time = std::move(v);
  }

  auto cols = obj.tryGet("Columns");
  if(!cols || !cols->obj.IsArray())
    return {};
  t->columns.reserve(cols->obj.Size());
  for(const auto& cv : cols->obj.GetArray())
  {
    if(!cv.IsObject())
      return {};
    JSONWriter cw{cv};
    ColumnInfo c;
    QString name, unit;
    int storage{-1}, type{-1};
    if(!score::parseJsonField(cw.obj, "Storage", storage) || storage < 0 || storage > 2
       || !score::parseJsonField(cw.obj, "Type", type) || !validType(type)
       || !score::parseJsonField(cw.obj, "Width", c.width)
       || !score::parseJsonField(cw.obj, "Offset", c.offset))
      return {};
    score::parseJsonField(cw.obj, "Name", name);
    score::parseJsonField(cw.obj, "Unit", unit);
    c.name = name.toStdString();
    c.unit = unit.toStdString();
    c.storage = Storage(storage);
    c.type = ossia::val_type(type);
    t->columns.push_back(std::move(c));
  }

  auto numeric = obj.tryGet("Numeric");
  if(!numeric || !numeric->obj.IsArray())
    return {};
  t->numericBlocks.reserve(numeric->obj.Size());
  for(const auto& bv : numeric->obj.GetArray())
  {
    std::vector<float> v;
    if(!readBlock(bv, v))
      return {};
    t->numericBlocks.emplace_back(std::move(v));
  }

  if(auto ragged = obj.tryGet("Ragged"))
  {
    if(!ragged->obj.IsArray())
      return {};
    t->ragged.reserve(ragged->obj.Size());
    for(const auto& rv : ragged->obj.GetArray())
    {
      if(!rv.IsObject())
        return {};
      auto values = rv.FindMember("Values");
      auto offsets = rv.FindMember("Offsets");
      if(values == rv.MemberEnd() || offsets == rv.MemberEnd())
        return {};
      std::vector<float> vals;
      std::vector<uint64_t> offs;
      if(!readBlock(values->value, vals) || !readBlock(offsets->value, offs))
        return {};
      t->ragged.push_back({std::move(vals), std::move(offs)});
    }
  }

  if(auto generic = obj.tryGet("Generic"))
  {
    if(!generic->obj.IsArray())
      return {};
    t->generic.reserve(generic->obj.Size());
    for(const auto& gv : generic->obj.GetArray())
    {
      if(!gv.IsArray())
        return {};
      std::vector<ossia::value> g;
      g.reserve(gv.Size());
      for(const auto& e : gv.GetArray())
      {
        ossia::value val;
        JSONWriter ew{e};
        ew.writeTo(val);
        g.push_back(std::move(val));
      }
      t->generic.emplace_back(std::move(g));
    }
  }

  if(!t->valid())
    return {};
  // Not saved: the document parser does not read doubles back exactly
  computeStatistics(*t);
  return t;
}

void serializeTable(DataStreamReader& r, const Table& t)
{
  auto& s = r.stream().stream;
  s << qint64(t.rows) << t.rate;
  writeRaw(s, t.time.get());

  s << quint32(t.columns.size());
  for(const auto& c : t.columns)
  {
    s << c.name << c.unit << qint8(c.storage) << qint8(c.type) << quint32(c.width)
      << quint32(c.offset);
    s.writeRawData(reinterpret_cast<const char*>(&c.min), sizeof(float));
    s.writeRawData(reinterpret_cast<const char*>(&c.max), sizeof(float));
    s.writeRawData(reinterpret_cast<const char*>(&c.mean), sizeof(double));
    s << qint64(c.nonFinite);
  }

  s << quint32(t.numericBlocks.size());
  for(const auto& b : t.numericBlocks)
    writeRaw(s, b.get());

  s << quint32(t.ragged.size());
  for(const auto& rc : t.ragged)
  {
    writeRaw(s, rc.values.get());
    writeRaw(s, rc.offsets.get());
  }

  s << quint32(t.generic.size());
  for(const auto& g : t.generic)
  {
    s << quint64(g.size());
    for(const auto& v : g)
      r.stream() << v;
  }
  r.insertDelimiter();
}

std::shared_ptr<Table> deserializeTable(DataStreamWriter& w)
{
  auto& s = w.stream().stream;
  auto t = std::make_shared<Table>();
  bool ok = true;

  qint64 rows{};
  s >> rows >> t->rate;
  t->rows = rows;
  ok = ok && rows >= 0 && readRaw(s, t->time);

  auto bounded = [&](quint64 n, std::size_t min_bytes) {
    auto dev = s.device();
    return s.status() == QDataStream::Ok && dev
           && n <= quint64(dev->bytesAvailable()) / min_bytes;
  };

  quint32 ncols{};
  s >> ncols;
  ok = ok && bounded(ncols, 32);
  if(ok)
  {
    t->columns.resize(ncols);
    for(auto& c : t->columns)
    {
      qint8 storage{}, type{};
      quint32 width{}, offset{};
      qint64 non_finite{};
      s >> c.name >> c.unit >> storage >> type >> width >> offset;
      s.readRawData(reinterpret_cast<char*>(&c.min), sizeof(float));
      s.readRawData(reinterpret_cast<char*>(&c.max), sizeof(float));
      s.readRawData(reinterpret_cast<char*>(&c.mean), sizeof(double));
      s >> non_finite;
      if(storage < 0 || storage > 2 || !validType(type))
      {
        ok = false;
        break;
      }
      c.storage = Storage(storage);
      c.type = ossia::val_type(type);
      c.width = width;
      c.offset = offset;
      c.nonFinite = non_finite;
    }
  }

  quint32 nnumeric{};
  if(ok)
  {
    s >> nnumeric;
    ok = bounded(nnumeric, 8);
  }
  if(ok)
  {
    t->numericBlocks.resize(nnumeric);
    for(auto& b : t->numericBlocks)
      if(!(ok = readRaw(s, b)))
        break;
  }

  quint32 nragged{};
  if(ok)
  {
    s >> nragged;
    ok = bounded(nragged, 16);
  }
  if(ok)
  {
    t->ragged.resize(nragged);
    for(auto& rc : t->ragged)
      if(!(ok = readRaw(s, rc.values) && readRaw(s, rc.offsets)))
        break;
  }

  quint32 ngeneric{};
  if(ok)
  {
    s >> ngeneric;
    ok = bounded(ngeneric, 8);
  }
  if(ok)
  {
    t->generic.resize(ngeneric);
    for(auto& shared : t->generic)
    {
      quint64 n{};
      s >> n;
      // A value is at least its type and its delimiter
      if(!(ok = bounded(n, 12)))
        break;
      auto& g = shared.mut();
      g.resize(n);
      for(auto& v : g)
      {
        if(!(ok = s.status() == QDataStream::Ok))
          break;
        w.stream() >> v;
      }
      if(!ok)
        break;
    }
  }

  // checkDelimiter() breaks into the debugger on a mismatch: only check it
  // when what came before was read.
  if(!ok || s.status() != QDataStream::Ok)
    return {};
  w.checkDelimiter();
  if(!t->valid())
    return {};
  return t;
}
}

template <>
void DataStreamReader::read(const Dataset::Recipe& r)
{
  m_stream << r.format;
  m_stream.stream << qint8(r.delimiter) << r.header << qint32(r.skipRows);
  m_stream << r.sheetOrDataset;
  m_stream.stream << qint32(r.timeColumn) << qint8(r.timeUnit) << r.rate;
  m_stream << r.columns;
  m_stream.stream << qint64(r.maxRows);
}

template <>
void DataStreamWriter::write(Dataset::Recipe& r)
{
  qint8 delim{}, unit{};
  qint32 skip{}, tc{};
  qint64 max_rows{};
  m_stream >> r.format;
  m_stream.stream >> delim >> r.header >> skip;
  m_stream >> r.sheetOrDataset;
  m_stream.stream >> tc >> unit >> r.rate;
  m_stream >> r.columns;
  m_stream.stream >> max_rows;
  r.delimiter = char(delim);
  r.skipRows = std::max(0, int(skip));
  r.timeColumn = std::max(-1, int(tc));
  r.timeUnit = (unit >= 0 && unit <= qint8(Dataset::TimeUnit::Iso8601))
                   ? Dataset::TimeUnit(unit)
                   : Dataset::TimeUnit::Seconds;
  r.maxRows = max_rows;
}

template <>
void JSONReader::read(const Dataset::Recipe& r)
{
  stream.StartObject();
  obj["Format"] = r.format;
  obj["Delimiter"] = r.delimiter ? std::string(1, r.delimiter) : std::string{};
  obj["Header"] = r.header;
  obj["SkipRows"] = r.skipRows;
  obj["SheetOrDataset"] = r.sheetOrDataset;
  obj["TimeColumn"] = r.timeColumn;
  obj["TimeUnit"] = int(r.timeUnit);
  obj["Rate"] = r.rate;
  obj["Columns"] = r.columns;
  obj["MaxRows"] = r.maxRows;
  stream.EndObject();
}

template <>
void JSONWriter::write(Dataset::Recipe& r)
{
  r = {};
  if(!base.IsObject())
    return;
  score::parseJsonField(obj, "Format", r.format);
  QString delim;
  if(score::parseJsonField(obj, "Delimiter", delim) && delim.size() == 1
     && delim[0].unicode() < 128)
    r.delimiter = char(delim[0].unicode());
  score::parseJsonField(obj, "Header", r.header);
  score::parseJsonField(obj, "SkipRows", r.skipRows);
  r.skipRows = std::max(0, r.skipRows);
  score::parseJsonField(obj, "SheetOrDataset", r.sheetOrDataset);
  score::parseJsonField(obj, "TimeColumn", r.timeColumn);
  r.timeColumn = std::max(-1, r.timeColumn);
  int unit{};
  if(score::parseJsonField(obj, "TimeUnit", unit) && unit >= 0
     && unit <= int(Dataset::TimeUnit::Iso8601))
    r.timeUnit = Dataset::TimeUnit(unit);
  score::parseJsonField(obj, "Rate", r.rate);
  if(auto c = obj.tryGet("Columns"); c && c->obj.IsArray())
    for(const auto& v : c->obj.GetArray())
      if(v.IsInt() && v.GetInt() >= 0)
        r.columns.push_back(v.GetInt());
  score::parseJsonField(obj, "MaxRows", r.maxRows);
}

template <>
void DataStreamReader::read(const Dataset::RowRange& r)
{
  m_stream.stream << qint64(r.first) << qint64(r.last);
}

template <>
void DataStreamWriter::write(Dataset::RowRange& r)
{
  qint64 first{}, last{};
  m_stream.stream >> first >> last;
  r = {first, last};
}
