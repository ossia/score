#include "JSONDataReader.hpp"

#include <Dataset/Readers/MappedFile.hpp>

#include <ossia/detail/hash_map.hpp>

#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <rapidjson/memorystream.h>
#include <rapidjson/reader.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>

namespace Dataset
{
namespace
{
using detail::probe_bytes;
// Iterative: the depth of a document is the file's to choose, and a
// recursive parse of deep arrays exhausts the stack. Numbers in full
// precision, as score reads its documents: times with a fraction are exact.
constexpr unsigned parse_flags = rapidjson::kParseNanAndInfFlag
                                 | rapidjson::kParseCommentsFlag
                                 | rapidjson::kParseTrailingCommasFlag
                                 | rapidjson::kParseIterativeFlag
                                 | rapidjson::kParseFullPrecisionFlag;

//! Arrays and objects nested deeper in a cell are a missing value.
constexpr int maxCellDepth = 64;

//! Rows × columns at most: one key in each object of an array makes as many
//! columns as rows, every row a cell of each.
constexpr int64_t maxCells = int64_t(1) << 28;

std::string_view str(const rapidjson::Value& v) noexcept
{
  return {v.GetString(), v.GetStringLength()};
}

ossia::value toValue(const rapidjson::Value& v, int depth = 0)
{
  if(depth > maxCellDepth)
    return {};
  switch(v.GetType())
  {
    case rapidjson::kFalseType:
      return false;
    case rapidjson::kTrueType:
      return true;
    case rapidjson::kNumberType:
      if(v.IsInt())
        return v.GetInt();
      return float(v.GetDouble());
    case rapidjson::kStringType:
      return std::string{str(v)};
    case rapidjson::kArrayType: {
      std::vector<ossia::value> l;
      l.reserve(v.Size());
      for(const auto& e : v.GetArray())
        l.push_back(toValue(e, depth + 1));
      return l;
    }
    case rapidjson::kObjectType: {
      ossia::value_map_type m;
      m.reserve(v.MemberCount());
      for(const auto& e : v.GetObject())
        m.emplace_back(std::string{str(e.name)}, toValue(e.value, depth + 1));
      return m;
    }
    default:
      return {};
  }
}

void setCell(TableBuilder& b, std::size_t k, const rapidjson::Value& v, std::vector<float>& scratch)
{
  switch(v.GetType())
  {
    case rapidjson::kNullType:
      b.missing(k);
      break;
    case rapidjson::kFalseType:
    case rapidjson::kTrueType:
      b.boolean(k, v.GetBool());
      break;
    case rapidjson::kNumberType:
      if(v.IsInt64())
        b.number(k, double(v.GetInt64()), true);
      else if(v.IsUint64())
        b.number(k, double(v.GetUint64()), true);
      else
        b.number(k, v.GetDouble(), false);
      break;
    case rapidjson::kStringType:
      b.text(k, str(v));
      break;
    case rapidjson::kArrayType: {
      // Its floats in the memory budget before they are copied
      if(!b.admit(int64_t(v.Size()) * int64_t(sizeof(float))))
        return;
      scratch.clear();
      scratch.reserve(v.Size());
      for(const auto& e : v.GetArray())
      {
        if(!e.IsNumber())
        {
          b.value(k, toValue(v));
          return;
        }
        scratch.push_back(float(e.GetDouble()));
      }
      b.list(k, scratch);
      break;
    }
    case rapidjson::kObjectType:
      b.value(k, toValue(v));
      break;
  }
}

std::optional<int64_t> timeOf(const rapidjson::Value& v, TimeFormat unit) noexcept
{
  if(v.IsInt64())
    return toNanoseconds(v.GetInt64(), unit);
  if(v.IsNumber())
    return toNanoseconds(v.GetDouble(), unit);
  if(v.IsString())
    return parseTime(str(v), unit);
  return std::nullopt;
}

enum class Shape
{
  ArrayOfObjects,
  ObjectOfArrays,
  ArrayOfArrays,
  ArrayOfValues
};

struct JsonReading
{
  const Recipe& recipe;
  Progress& progress;
  QString& error;
  std::vector<std::string> names;
  std::vector<float> scratch;

  //! Fills names and gives each row to @p row(index, cell_of_column).
  template <typename CellOf>
  TablePtr build(int64_t rows, CellOf cell_of)
  {
    const int ncols = std::ssize(names);
    if(recipe.timeColumn >= ncols)
    {
      error = QObject::tr("No time column %1").arg(recipe.timeColumn);
      return {};
    }
    const auto cols = detail::selectedColumns(recipe, ncols);
    const int tc = recipe.timeColumn;
    if(recipe.maxRows >= 0)
      rows = std::min(rows, recipe.maxRows);
    if(rows > 0 && int64_t(cols.size() + 1) > maxCells / rows)
    {
      error = QObject::tr("The JSON document has too many cells: %1 rows of %2 columns")
                  .arg(rows)
                  .arg(cols.size());
      return {};
    }

    TableBuilder b{cols.size()};
    for(std::size_t k = 0; k < cols.size(); k++)
    {
      std::string n, u;
      splitNameAndUnit(names[cols[k]], n, u);
      b.setName(k, n.empty() ? "col" + std::to_string(cols[k]) : std::move(n));
      b.setUnit(k, std::move(u));
    }
    b.setRate(recipe.rate > 0. ? recipe.rate : 1.);
    b.setOrder(recipe.order);
    b.reserve(rows);

    static const rapidjson::Value null_value;
    int64_t without_time = 0;
    // Columns of lists as long as each other: a row without one takes as much
    // as a list. The length of the first; -1 once another has another.
    std::vector<int64_t> width(cols.size());
    const auto tooWide = [&](std::size_t k, const rapidjson::Value* v) {
      auto& w = width[k];
      if(v && v->IsArray() && v->Size() > 0 && w != int64_t(v->Size()))
        w = w == 0 ? int64_t(v->Size()) : -1;
      return w > 1 && b.rows() + 1 > maxCells / w;
    };
    progress.set(0, rows);
    for(int64_t r = 0; r < rows; r++)
    {
      if((r & 4095) == 4095)
      {
        progress.set(r, rows);
        if(progress.cancelled())
        {
          error = QObject::tr("Cancelled");
          return {};
        }
      }

      if(tc >= 0)
      {
        const rapidjson::Value* v = cell_of(r, tc);
        auto t = v ? timeOf(*v, TimeFormat::of(recipe)) : std::nullopt;
        if(!t)
        {
          without_time++;
          continue;
        }
        b.time(*t);
      }
      for(std::size_t k = 0; k < cols.size(); k++)
      {
        const rapidjson::Value* v = cell_of(r, cols[k]);
        if(tooWide(k, v))
        {
          error = QObject::tr("The JSON document has too many cells: %1 rows of lists of %2")
                      .arg(rows)
                      .arg(width[k]);
          return {};
        }
        setCell(b, k, v ? *v : null_value, scratch);
      }
      b.endRow();
      if(b.overBudget())
        break;
    }
    if(tc >= 0 && b.rows() == 0 && without_time > 0)
    {
      error = QObject::tr("No cell of column %1 is a time in the chosen unit")
                  .arg(QString::fromStdString(names[tc]));
      return {};
    }
    progress.set(rows, rows);
    auto t = b.finalize();
    if(!t)
      error = budgetError(b.budget());
    return t;
  }
};

TablePtr readDocument(
    const rapidjson::Value& root, const Recipe& recipe, Progress& progress,
    QString& error)
{
  JsonReading rd{recipe, progress, error, {}, {}};

  if(root.IsObject())
  {
    // Object of arrays: one column per member holding an array
    std::vector<const rapidjson::Value*> arrays;
    int64_t rows = 0;
    for(const auto& m : root.GetObject())
    {
      if(!m.value.IsArray())
        continue;
      rd.names.emplace_back(str(m.name));
      arrays.push_back(&m.value);
      rows = std::max<int64_t>(rows, m.value.Size());
    }
    if(arrays.empty())
    {
      error = QObject::tr("The JSON object has no array of values");
      return {};
    }
    return rd.build(rows, [&](int64_t r, int c) -> const rapidjson::Value* {
      const auto& a = *arrays[c];
      return r < a.Size() ? &a[rapidjson::SizeType(r)] : nullptr;
    });
  }

  if(!root.IsArray())
  {
    error = QObject::tr("The JSON document is not an array or an object");
    return {};
  }

  const auto& arr = root.GetArray();
  Shape shape = Shape::ArrayOfValues;
  for(const auto& e : arr)
  {
    if(e.IsNull())
      continue;
    shape = e.IsObject() ? Shape::ArrayOfObjects
            : e.IsArray() ? Shape::ArrayOfArrays
                          : Shape::ArrayOfValues;
    break;
  }

  switch(shape)
  {
    case Shape::ArrayOfObjects: {
      // Columns: every key, in the order they first appear
      ossia::hash_map<std::string, int> index;
      for(const auto& e : arr)
      {
        if(!e.IsObject())
          continue;
        int j = 0;
        for(const auto& m : e.GetObject())
        {
          const auto key = str(m.name);
          if(j < std::ssize(rd.names) && rd.names[j] == key)
          {
            j++;
            continue;
          }
          std::string k{key};
          if(!index.contains(k))
          {
            index.emplace(k, int(rd.names.size()));
            rd.names.push_back(std::move(k));
          }
          j++;
        }
      }
      // The cells of the current row, by column
      std::vector<const rapidjson::Value*> cells(rd.names.size());
      int64_t current = -1;
      std::string key;
      return rd.build(arr.Size(), [&](int64_t r, int c) -> const rapidjson::Value* {
        if(r != current)
        {
          current = r;
          std::fill(cells.begin(), cells.end(), nullptr);
          const auto& e = arr[rapidjson::SizeType(r)];
          if(e.IsObject())
          {
            int j = 0;
            for(const auto& m : e.GetObject())
            {
              const auto name = str(m.name);
              if(j < std::ssize(rd.names) && rd.names[j] == name)
              {
                cells[j] = &m.value;
              }
              else
              {
                key.assign(name);
                if(auto it = index.find(key); it != index.end())
                  cells[it->second] = &m.value;
              }
              j++;
            }
          }
        }
        return cells[c];
      });
    }

    case Shape::ArrayOfArrays: {
      rapidjson::SizeType first = 0;
      while(first < arr.Size() && arr[first].IsNull())
        first++;

      std::size_t ncols = 0;
      bool header = false;
      if(recipe.header && first < arr.Size() && arr[first].IsArray()
         && arr[first].Size() > 0)
      {
        const auto& h = arr[first].GetArray();
        header = std::all_of(h.begin(), h.end(), [](const auto& v) { return v.IsString(); });
        if(header)
        {
          for(const auto& v : h)
            rd.names.emplace_back(str(v));
          first++;
        }
      }
      for(auto i = first; i < arr.Size(); i++)
        if(arr[i].IsArray())
          ncols = std::max<std::size_t>(ncols, arr[i].Size());
      for(std::size_t i = rd.names.size(); i < ncols; i++)
        rd.names.push_back("col" + std::to_string(i));
      return rd.build(
          arr.Size() - first, [&](int64_t r, int c) -> const rapidjson::Value* {
        const auto& row = arr[rapidjson::SizeType(first + r)];
        if(row.IsArray())
          return rapidjson::SizeType(c) < row.Size() ? &row[rapidjson::SizeType(c)] : nullptr;
        return c == 0 ? &row : nullptr;
      });
    }

    case Shape::ArrayOfValues:
    default:
      rd.names.push_back("value");
      return rd.build(arr.Size(), [&](int64_t r, int) -> const rapidjson::Value* {
        return &arr[rapidjson::SizeType(r)];
      });
  }
}

/**
 * The first 64 KiB of a longer document, made parseable: cut after the last
 * complete element and close what is open.
 */
std::string closeTruncated(std::string_view text)
{
  std::string open;
  open.reserve(16);
  std::string open_at_cut;
  std::size_t cut = std::string_view::npos;
  bool in_string = false, escape = false;
  for(std::size_t i = 0; i < text.size(); i++)
  {
    const char c = text[i];
    if(in_string)
    {
      if(escape)
        escape = false;
      else if(c == '\\')
        escape = true;
      else if(c == '"')
        in_string = false;
      continue;
    }
    switch(c)
    {
      case '"':
        in_string = true;
        break;
      case '[':
      case '{':
        open.push_back(c);
        break;
      case ']':
      case '}':
        if(!open.empty())
          open.pop_back();
        break;
      case ',':
        cut = i;
        open_at_cut = open;
        break;
      default:
        break;
    }
  }
  if(cut == std::string_view::npos)
    return {};

  std::string out{text.substr(0, cut)};
  out.reserve(cut + open_at_cut.size());
  for(auto it = open_at_cut.rbegin(); it != open_at_cut.rend(); ++it)
    out.push_back(*it == '[' ? ']' : '}');
  return out;
}

/**
 * @brief An object of arrays with the first @p rows elements of each array:
 * the beginning of such a file holds only the beginning of its first
 * column. The whole file is scanned, little of it is kept.
 *
 * Forwards the events of a SAX parse to a writer, but the elements of a
 * member of the root object after the first rows, and what they hold.
 */
struct FirstRowsOfColumns
{
  using Writer = rapidjson::Writer<
      rapidjson::StringBuffer, rapidjson::UTF8<>, rapidjson::UTF8<>,
      rapidjson::CrtAllocator, rapidjson::kWriteNanAndInfFlag>;
  rapidjson::StringBuffer buffer;
  Writer writer{buffer};
  int rows{};
  int depth{};
  //! Elements seen in the current array member of the root
  int elements{};
  //! The member of the root being written is an array: its elements counted
  bool inArray{};
  //! Nesting of the element being skipped; 0: none
  int skipping{};

  //! A value starts: kept or not
  bool keep()
  {
    if(skipping > 0)
      return false;
    if(depth == 2 && inArray && elements++ >= rows)
      return false;
    return true;
  }
  bool scalar(auto&& f)
  {
    if(keep())
      return f();
    return true;
  }
  bool Null() { return scalar([&] { return writer.Null(); }); }
  bool Bool(bool b) { return scalar([&] { return writer.Bool(b); }); }
  bool Int(int i) { return scalar([&] { return writer.Int(i); }); }
  bool Uint(unsigned i) { return scalar([&] { return writer.Uint(i); }); }
  bool Int64(int64_t i) { return scalar([&] { return writer.Int64(i); }); }
  bool Uint64(uint64_t i) { return scalar([&] { return writer.Uint64(i); }); }
  bool Double(double d) { return scalar([&] { return writer.Double(d); }); }
  bool RawNumber(const char* str, rapidjson::SizeType len, bool copy)
  {
    return scalar([&] { return writer.RawNumber(str, len, copy); });
  }
  bool String(const char* str, rapidjson::SizeType len, bool copy)
  {
    return scalar([&] { return writer.String(str, len, copy); });
  }
  bool Key(const char* str, rapidjson::SizeType len, bool copy)
  {
    return skipping > 0 ? true : writer.Key(str, len, copy);
  }
  bool start(bool array)
  {
    if(skipping > 0 || !keep())
    {
      skipping++;
      return true;
    }
    depth++;
    if(depth == 2)
    {
      elements = 0;
      inArray = array;
    }
    return array ? writer.StartArray() : writer.StartObject();
  }
  bool end(bool array, rapidjson::SizeType)
  {
    if(skipping > 0)
    {
      skipping--;
      return true;
    }
    depth--;
    // The count of the members or elements written, not of the file's
    return array ? writer.EndArray() : writer.EndObject();
  }
  bool StartObject() { return start(false); }
  bool EndObject(rapidjson::SizeType n) { return end(false, n); }
  bool StartArray() { return start(true); }
  bool EndArray(rapidjson::SizeType n) { return end(true, n); }
};

//! The JSON text of @p data, an object of arrays, with the first @p rows of
//! each array; empty when it cannot be read.
std::string firstRowsOfColumns(std::string_view data, int rows)
{
  FirstRowsOfColumns h;
  h.rows = rows;
  rapidjson::MemoryStream ms{data.data(), data.size()};
  rapidjson::Reader reader;
  if(reader.Parse<parse_flags>(ms, h).IsError())
    return {};
  return std::string{h.buffer.GetString(), h.buffer.GetSize()};
}

//! What a document of @p data takes parsed: its values twice, as the stack
//! of rapidjson holds those of an array before the array does, and its
//! texts. Once past @p stop, more than it.
struct DocumentBytes : rapidjson::BaseReaderHandler<rapidjson::UTF8<>, DocumentBytes>
{
  int64_t bytes{};
  int64_t stop{};
  bool add(int64_t n) noexcept
  {
    bytes += n;
    return bytes <= stop;
  }
  bool value() noexcept { return add(2 * int64_t(sizeof(rapidjson::Value))); }
  bool Default() noexcept { return value(); }
  bool String(const char*, rapidjson::SizeType n, bool) noexcept
  {
    return value() && add(int64_t(n) + 1);
  }
  bool Key(const char* s, rapidjson::SizeType n, bool c) noexcept { return String(s, n, c); }
  bool StartObject() noexcept { return value(); }
  bool EndObject(rapidjson::SizeType) noexcept { return true; }
  bool StartArray() noexcept { return value(); }
  bool EndArray(rapidjson::SizeType) noexcept { return true; }
};
int64_t documentBytes(std::string_view data, int64_t stop) noexcept
{
  DocumentBytes h;
  h.stop = stop;
  rapidjson::MemoryStream ms{data.data(), data.size()};
  rapidjson::Reader reader;
  reader.Parse<rapidjson::kParseStopWhenDoneFlag | parse_flags>(ms, h);
  return h.bytes;
}

//! Past the memory budget once parsed: refused before
bool fitsParsed(std::string_view data, const QString& what, QString& error)
{
  const int64_t limit = detail::tableLimit();
  if(const int64_t bytes = documentBytes(data, limit); bytes > limit)
  {
    error = QObject::tr(
                "JSON: %1 takes more than %2 bytes once parsed, past the memory budget of "
                "%3 bytes (Settings > Data)")
                .arg(what)
                .arg(bytes)
                .arg(limit);
    return false;
  }
  return true;
}

bool parse(rapidjson::Document& doc, std::string_view data, QString& error)
{
  if(!fitsParsed(data, QObject::tr("the document"), error))
    return false;
  doc.Parse<parse_flags>(data.data(), data.size());
  if(doc.HasParseError())
  {
    error = QObject::tr("Invalid JSON at offset %1: %2")
                .arg(doc.GetErrorOffset())
                .arg(QString::fromUtf8(rapidjson::GetParseError_En(doc.GetParseError())));
    return false;
  }
  return true;
}
}

QString JSONDataReader::format() const noexcept
{
  return QStringLiteral("json");
}

QSet<QString> JSONDataReader::extensions() const noexcept
{
  return {QStringLiteral("json")};
}

std::optional<Probe> JSONDataReader::probe(const QString& path, QString& error) const
{
  return reprobe(path, Recipe{}, error);
}

std::optional<Probe>
JSONDataReader::reprobe(const QString& path, const Recipe& hint, QString& error) const
{
  try
  {
    QFile f{path};
    if(!f.open(QIODevice::ReadOnly))
    {
      error = QObject::tr("Cannot open %1: %2").arg(path, f.errorString());
      return std::nullopt;
    }
    const bool truncated = f.size() > qint64(probe_bytes);
    const QByteArray head = f.read(probe_bytes);
    if(!truncated)
      return probeData(std::string_view(head.constData(), head.size()), error, &hint);

    // An object of arrays: its other columns are after its first one, all of
    // it, whatever the size of the file
    const auto first = head.toStdString().find_first_not_of(" \t\r\n\xEF\xBB\xBF");
    if(first != std::string::npos && head[qsizetype(first)] == '{')
    {
      f.close();
      detail::MappedFile m{path};
      if(!m.ok)
      {
        error = m.error;
        return std::nullopt;
      }
      const auto columns = firstRowsOfColumns(m.data, 64);
      if(!columns.empty())
        return probeData(columns, error, &hint);
    }

    const auto closed = closeTruncated(std::string_view(head.constData(), head.size()));
    if(closed.empty())
    {
      error = QObject::tr("Cannot read the beginning of %1").arg(path);
      return std::nullopt;
    }
    return probeData(closed, error, &hint);
  }
  catch(...)
  {
    error = QObject::tr("Cannot read %1").arg(path);
    return std::nullopt;
  }
}

std::optional<Probe>
JSONDataReader::probeData(std::string_view data, QString& error, const Recipe* hint)
{
  try
  {
    rapidjson::Document doc;
    if(!parse(doc, data, error))
      return std::nullopt;

    Recipe r;
    r.maxRows = 64;
    r.header = hint ? hint->header : true;
    Progress progress;
    auto t = readDocument(doc, r, progress, error);
    if(!t)
      return std::nullopt;
    auto p = detail::probeFromTable(*t, QStringLiteral("json"));
    p.suggested.header = r.header;
    return p;
  }
  catch(...)
  {
    error = QObject::tr("Cannot read the JSON document");
    return std::nullopt;
  }
}

TablePtr JSONDataReader::read(
    const QString& path, const Recipe& recipe, Progress& progress, QString& error) const
{
  try
  {
    detail::MappedFile f{path};
    if(!f.ok)
    {
      error = f.error;
      return {};
    }
    return readData(f.data, recipe, progress, error);
  }
  catch(...)
  {
    error = QObject::tr("Cannot read %1").arg(path);
  }
  return {};
}

TablePtr JSONDataReader::readData(
    std::string_view data, const Recipe& recipe, Progress& progress, QString& error)
{
  try
  {
    if(data.starts_with("\xEF\xBB\xBF"))
      data.remove_prefix(3);
    rapidjson::Document doc;
    if(!parse(doc, data, error))
      return {};
    if(progress.cancelled())
    {
      error = QObject::tr("Cancelled");
      return {};
    }
    return readDocument(doc, recipe, progress, error);
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to read the JSON document");
  }
  catch(...)
  {
    error = QObject::tr("Cannot read the JSON document");
  }
  return {};
}
}
