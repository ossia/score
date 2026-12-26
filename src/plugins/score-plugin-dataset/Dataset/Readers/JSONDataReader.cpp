#include "JSONDataReader.hpp"

#include <Dataset/Readers/MappedFile.hpp>

#include <ossia/detail/hash_map.hpp>

#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <rapidjson/memorystream.h>
#include <rapidjson/reader.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <QFileInfo>
#include <QLocale>

#include <algorithm>
#include <limits>
#include <memory>
#include <utility>

namespace Dataset
{
namespace
{
using detail::probe_bytes;
using detail::skipBom;
// Iterative: the depth of a document is the file's to choose, and a
// recursive parse of deep arrays exhausts the stack. Numbers in full
// precision, as score reads its documents: times with a fraction are exact.
constexpr unsigned parse_flags = rapidjson::kParseNanAndInfFlag
                                 | rapidjson::kParseCommentsFlag
                                 | rapidjson::kParseTrailingCommasFlag
                                 | rapidjson::kParseIterativeFlag
                                 | rapidjson::kParseFullPrecisionFlag;

//! A probe reads the first line of JSON Lines whole up to this size
constexpr qsizetype longestProbedLine = 16 << 20;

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
        b.integer(k, v.GetInt64());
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

//! The columns of objects that are rows: every key, in the order they first
//! appear. Objects usually list their keys in the same order: a key is
//! looked up only when it is not the one at its position.
struct ObjectColumns
{
  std::vector<std::string>& names;
  ossia::hash_map<std::string, int> index{};
  //! The cells of the last row, by column
  std::vector<const rapidjson::Value*> cells{};
  std::string key{};

  //! The keys of @p e not seen yet, if it is an object
  void add(const rapidjson::Value& e)
  {
    if(!e.IsObject())
      return;
    int j = 0;
    for(const auto& m : e.GetObject())
    {
      const auto name = str(m.name);
      if(j < std::ssize(names) && names[j] == name)
      {
        j++;
        continue;
      }
      key.assign(name);
      if(!index.contains(key))
      {
        index.emplace(key, int(names.size()));
        names.push_back(key);
      }
      j++;
    }
  }

  //! @p e, a row, into cells; no cell when it is not an object
  void cellsOf(const rapidjson::Value& e)
  {
    cells.assign(names.size(), nullptr);
    if(!e.IsObject())
      return;
    int j = 0;
    for(const auto& m : e.GetObject())
    {
      const auto name = str(m.name);
      if(j < std::ssize(names) && names[j] == name)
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
      ObjectColumns oc{rd.names};
      for(const auto& e : arr)
        oc.add(e);
      // The cells of the current row, by column
      int64_t current = -1;
      return rd.build(arr.Size(), [&](int64_t r, int c) -> const rapidjson::Value* {
        if(r != current)
        {
          current = r;
          oc.cellsOf(arr[rapidjson::SizeType(r)]);
        }
        return oc.cells[c];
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

/// JSON Lines ///

//! The lines of a text that are not blank, numbered from 1. A line ends at
//! LF; the CR of a CRLF is blank to the parser.
struct Lines
{
  std::string_view data;
  std::size_t pos{};
  //! Of the last line given
  int64_t number{};

  bool next(std::string_view& line) noexcept
  {
    while(pos < data.size())
    {
      const auto nl = data.find('\n', pos);
      const auto end = nl == std::string_view::npos ? data.size() : nl;
      line = data.substr(pos, end - pos);
      pos = end == data.size() ? end : end + 1;
      number++;
      if(line.find_first_not_of(" \t\r") != std::string_view::npos)
        return true;
    }
    return false;
  }
};

//! The value of one line at a time, in memory reused from line to line:
//! the file is never held as one document.
struct LineParser
{
  static constexpr std::size_t poolBytes = 64 * 1024;
  std::unique_ptr<char[]> pool{std::make_unique_for_overwrite<char[]>(poolBytes)};
  rapidjson::MemoryPoolAllocator<> allocator{pool.get(), poolBytes};
  rapidjson::Document doc{&allocator};

  bool parse(std::string_view line, int64_t number, QString& error)
  {
    // A line longer than the pool: counted before it is parsed
    if(line.size() > poolBytes
       && !fitsParsed(line, QObject::tr("line %1").arg(number), error))
      return false;
    doc.SetNull();
    // Frees what a line longer than the pool took; keeps the pool
    allocator.Clear();
    doc.Parse<parse_flags>(line.data(), line.size());
    if(!doc.HasParseError())
      return true;
    error = QObject::tr("Invalid JSON on line %1, column %2: %3")
                .arg(number)
                .arg(doc.GetErrorOffset() + 1)
                .arg(QString::fromUtf8(rapidjson::GetParseError_En(doc.GetParseError())));
    return false;
  }
};

//! How the lines of a file are read as rows: what the first line that is not
//! null holds decides, as the first element of an array does.
struct LineLayout
{
  Shape shape{Shape::ArrayOfValues};
  //! The first line is the names
  bool header{};
  std::vector<std::string> names;
  ossia::hash_map<std::string, int> index;
  int64_t rows{};
  //! The bytes of the lines read, the header's included
  std::size_t bytes{};
};

/**
 * @brief The columns of the lines of @p data, at most @p maxRows rows of
 * them, every line parsed.
 *
 * False at the first line that is not JSON, with its number in @p error.
 */
bool scanLines(
    std::string_view data, bool header, int64_t maxRows, LineLayout& l, LineParser& p,
    Progress* progress, QString& error)
{
  ObjectColumns oc{l.names};
  std::size_t width = 0;
  bool shaped = false, first = true;
  Lines lines{data};
  std::string_view line;
  while((maxRows < 0 || l.rows < maxRows) && lines.next(line))
  {
    if(!p.parse(line, lines.number, error))
      return false;
    const auto& v = p.doc;
    if(std::exchange(first, false) && header && v.IsArray() && v.Size() > 0
       && std::ranges::all_of(v.GetArray(), [](const auto& e) { return e.IsString(); }))
    {
      for(const auto& e : v.GetArray())
        l.names.emplace_back(str(e));
      l.header = true;
      l.shape = Shape::ArrayOfArrays;
      shaped = true;
      l.bytes = lines.pos;
      continue;
    }
    if(!shaped && !v.IsNull())
    {
      shaped = true;
      l.shape = v.IsObject()  ? Shape::ArrayOfObjects
                : v.IsArray() ? Shape::ArrayOfArrays
                              : Shape::ArrayOfValues;
    }
    if(l.shape == Shape::ArrayOfObjects)
      oc.add(v);
    else if(l.shape == Shape::ArrayOfArrays && v.IsArray())
      width = std::max<std::size_t>(width, v.Size());
    l.rows++;
    l.bytes = lines.pos;

    if(progress && (l.rows & 4095) == 0)
    {
      progress->set(int64_t(lines.pos), int64_t(data.size()));
      if(progress->cancelled())
      {
        error = QObject::tr("Cancelled");
        return false;
      }
    }
  }
  l.index = std::move(oc.index);
  if(l.shape == Shape::ArrayOfArrays)
    for(std::size_t i = l.names.size(); i < width; i++)
      l.names.push_back("col" + std::to_string(i));
  else if(l.shape == Shape::ArrayOfValues)
    l.names.assign(1, "value");
  return true;
}

//! The cell of column @p c in the line @p v, as the layout reads it
const rapidjson::Value* lineCell(const rapidjson::Value& v, const LineLayout& l, int c)
{
  switch(l.shape)
  {
    case Shape::ArrayOfObjects: {
      if(!v.IsObject() || c >= std::ssize(l.names))
        return nullptr;
      const auto& key = l.names[c];
      const rapidjson::Value name{
          rapidjson::StringRef(key.data(), rapidjson::SizeType(key.size()))};
      auto it = v.FindMember(name);
      return it != v.MemberEnd() ? &it->value : nullptr;
    }
    case Shape::ArrayOfArrays:
      if(v.IsArray())
        return rapidjson::SizeType(c) < v.Size() ? &v[rapidjson::SizeType(c)] : nullptr;
      return c == 0 ? &v : nullptr;
    default:
      return c == 0 ? &v : nullptr;
  }
}

TablePtr readLineData(
    std::string_view data, const Recipe& recipe, Progress& progress, QString& error,
    double* bytesPerRow = nullptr)
{
  data = skipBom(data);
  if(data.find_first_not_of(" \t\r\n") == std::string_view::npos)
  {
    error = QObject::tr("The file is empty");
    return {};
  }

  // First pass: the columns, from every line read
  LineParser p;
  LineLayout l;
  if(!scanLines(data, recipe.header, recipe.maxRows, l, p, &progress, error))
    return {};
  if(bytesPerRow && l.rows + l.header > 0)
    *bytesPerRow = double(l.bytes) / double(l.rows + l.header);

  // Second pass: the rows, a line at a time
  JsonReading rd{recipe, progress, error, std::move(l.names), {}};
  ObjectColumns oc{rd.names, std::move(l.index)};
  Lines lines{data};
  std::string_view line;
  if(l.header)
    lines.next(line);
  int64_t current = -1;
  QString unexpected;
  const auto row = [&](int64_t r) {
    if(r == current)
      return false;
    current = r;
    // The lines parsed in the first pass: they parse again
    if(!lines.next(line) || !p.parse(line, lines.number, unexpected))
      p.doc.SetNull();
    return true;
  };
  switch(l.shape)
  {
    case Shape::ArrayOfObjects:
      return rd.build(l.rows, [&](int64_t r, int c) -> const rapidjson::Value* {
        if(row(r))
          oc.cellsOf(p.doc);
        return oc.cells[c];
      });
    default:
      return rd.build(l.rows, [&](int64_t r, int c) -> const rapidjson::Value* {
        row(r);
        return lineCell(p.doc, l, c);
      });
  }
}

//! The extremes of the times of the lines of @p data, as read with @p l.
//! @p fromStart: the lines of the start of the file, else those after the
//! first line break, which may be cut.
std::optional<std::pair<int64_t, int64_t>> lineTimes(
    std::string_view data, const LineLayout& l, const Recipe& recipe, bool fromStart,
    LineParser& p, int64_t* rows = nullptr)
{
  const int tc = recipe.timeColumn;
  if(tc < 0 || tc >= std::ssize(l.names))
    return std::nullopt;
  if(fromStart)
  {
    data = skipBom(data);
  }
  else
  {
    const auto nl = data.find('\n');
    if(nl == std::string_view::npos)
      return std::nullopt;
    data.remove_prefix(nl + 1);
  }

  Lines lines{data};
  std::string_view line;
  if(fromStart && l.header)
    lines.next(line);
  const int64_t limit = fromStart && recipe.maxRows >= 0
                            ? recipe.maxRows
                            : std::numeric_limits<int64_t>::max();
  std::optional<std::pair<int64_t, int64_t>> range;
  int64_t found = 0;
  QString error;
  while(found < limit && lines.next(line))
  {
    if(!p.parse(line, lines.number, error))
      continue;
    const auto* v = lineCell(p.doc, l, tc);
    if(!v)
      continue;
    if(auto t = timeOf(*v, TimeFormat::of(recipe)))
    {
      found++;
      if(range)
        range = std::pair{std::min(range->first, *t), std::max(range->second, *t)};
      else
        range = std::pair{*t, *t};
    }
  }
  if(rows)
    *rows = found;
  return range;
}
}

bool JSONDataReader::isLines(const QString& path) noexcept
{
  const auto ext = QFileInfo{path}.suffix();
  return ext.compare(QLatin1String("jsonl"), Qt::CaseInsensitive) == 0
         || ext.compare(QLatin1String("ndjson"), Qt::CaseInsensitive) == 0;
}

std::optional<Probe>
JSONDataReader::probeLines(std::string_view data, QString& error, const Recipe* hint)
{
  try
  {
    Recipe r;
    r.maxRows = 64;
    r.header = hint ? hint->header : true;
    Progress progress;
    double bytesPerRow{};
    auto t = readLineData(data, r, progress, error, &bytesPerRow);
    if(!t)
      return std::nullopt;
    auto p = detail::probeFromTable(*t, QStringLiteral("json"));
    p.suggested.header = r.header;
    p.bytesPerRow = bytesPerRow;
    return p;
  }
  catch(...)
  {
    error = QObject::tr("Cannot read the JSON lines");
    return std::nullopt;
  }
}

TablePtr JSONDataReader::readLines(
    std::string_view data, const Recipe& recipe, Progress& progress, QString& error)
{
  try
  {
    return readLineData(data, recipe, progress, error);
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to read the JSON lines");
  }
  catch(...)
  {
    error = QObject::tr("Cannot read the JSON lines");
  }
  return {};
}

std::optional<int64_t>
JSONDataReader::timeSpan(const QString& path, const Recipe& recipe) const
{
  if(!isLines(path))
    return Reader::timeSpan(path, recipe);
  if(recipe.timeColumn < 0)
    return std::nullopt;
  try
  {
    QFile f{path};
    if(!f.open(QIODevice::ReadOnly))
      return std::nullopt;
    const qint64 size = f.size();
    const QByteArray head = f.read(probe_bytes);
    const bool whole = size <= qint64(probe_bytes);
    std::string_view first = skipBom({head.constData(), std::size_t(head.size())});
    if(!whole)
    {
      // Not the beginning of a line cut by the window
      const auto nl = first.find_last_of('\n');
      if(nl == std::string_view::npos)
        return std::nullopt;
      first = first.substr(0, nl + 1);
    }
    // The columns of these lines: the first ones of the file's
    LineParser p;
    LineLayout l;
    QString error;
    if(!scanLines(first, recipe.header, -1, l, p, nullptr, error))
      return std::nullopt;

    int64_t rows = 0;
    auto range = lineTimes(first, l, recipe, true, p, &rows);
    if(recipe.maxRows >= 0)
    {
      // The first rows only: known when they are all in the window
      if(!range || (!whole && rows < recipe.maxRows))
        return std::nullopt;
      return detail::spanBetween(range->first, range->second);
    }
    if(!whole && f.seek(size - qint64(probe_bytes)))
    {
      const QByteArray tail = f.read(probe_bytes);
      if(auto r = lineTimes({tail.constData(), std::size_t(tail.size())}, l, recipe, false, p))
      {
        if(range)
          range = std::pair{std::min(range->first, r->first), std::max(range->second, r->second)};
        else
          range = r;
      }
    }
    if(!range)
      return std::nullopt;
    return detail::spanBetween(range->first, range->second);
  }
  catch(...)
  {
    return std::nullopt;
  }
}

QString JSONDataReader::format() const noexcept
{
  return QStringLiteral("json");
}

QSet<QString> JSONDataReader::extensions() const noexcept
{
  return {QStringLiteral("json"), QStringLiteral("jsonl"), QStringLiteral("ndjson")};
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
    QByteArray head = f.read(probe_bytes);
    if(isLines(path))
    {
      if(truncated)
      {
        // The complete lines of the window; at least the first one
        qsizetype nl = head.lastIndexOf('\n');
        while(nl < 0 && !f.atEnd() && head.size() < longestProbedLine)
        {
          const auto from = head.size();
          head += f.read(probe_bytes);
          nl = head.indexOf('\n', from);
        }
        if(nl < 0 && !f.atEnd())
        {
          error = QObject::tr("The first line of %1 is longer than %2")
                      .arg(path, QLocale{}.formattedDataSize(longestProbedLine));
          return std::nullopt;
        }
        if(nl >= 0)
          head.truncate(nl + 1);
      }
      return probeLines(std::string_view(head.constData(), head.size()), error, &hint);
    }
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

namespace
{
//! The keys of the objects of lines, in the order they first appear: a pass
//! that keeps no value, as cheap as the parse of a line can be
struct TopKeys : rapidjson::BaseReaderHandler<rapidjson::UTF8<>, TopKeys>
{
  std::vector<std::string>& keys;
  ossia::hash_map<std::string, int>& seen;
  int depth{};
  //! Of the objects at this depth: 1 for lines, 2 for an array of objects
  int keyDepth{1};
  //! An array of arrays: the most values a row has, and the values of the
  //! row being read
  int64_t width{};
  int64_t rowValues{};
  bool inRow{};

  //! A value in an array at keyDepth: one more of the row
  void counted() noexcept
  {
    if(inRow && depth == keyDepth)
      width = std::max(width, ++rowValues);
  }

  TopKeys(std::vector<std::string>& k, ossia::hash_map<std::string, int>& s, int d = 1)
      : keys{k}
      , seen{s}
      , keyDepth{d}
  {
  }
  bool StartObject() noexcept { return counted(), ++depth, true; }
  bool EndObject(rapidjson::SizeType) noexcept { return --depth, true; }
  bool StartArray() noexcept
  {
    counted();
    if(++depth == keyDepth)
    {
      inRow = true;
      rowValues = 0;
    }
    return true;
  }
  bool EndArray(rapidjson::SizeType) noexcept
  {
    if(depth-- == keyDepth)
      inRow = false;
    return true;
  }
  bool Key(const char* s, rapidjson::SizeType n, bool)
  {
    if(depth == keyDepth && std::ssize(keys) < 65536)
    {
      std::string k{s, n};
      if(!seen.contains(k))
      {
        seen.emplace(k, int(keys.size()));
        keys.push_back(std::move(k));
      }
    }
    return true;
  }
  bool Default() noexcept { return counted(), true; }
};

//! The keys of the lines of @p data past the first @p maxRows rows, that
//! those rows do not have: columns of their own
std::vector<std::string> laterKeys(std::string_view data, const Recipe& recipe)
{
  data = skipBom(data);
  LineParser p;
  LineLayout l;
  QString error;
  if(!scanLines(data, recipe.header, recipe.maxRows, l, p, nullptr, error)
     || l.shape != Shape::ArrayOfObjects)
    return {};
  std::vector<std::string> keys = l.names;
  ossia::hash_map<std::string, int> seen;
  for(int i = 0; i < std::ssize(keys); i++)
    seen.emplace(keys[i], i);
  const std::size_t known = keys.size();
  TopKeys handler{keys, seen};
  Lines lines{data};
  std::string_view line;
  while(lines.next(line))
  {
    handler.depth = 0;
    rapidjson::MemoryStream ms{line.data(), line.size()};
    rapidjson::Reader reader;
    // Iterative, as the lines are parsed: values nested deeper than the
    // stack holds are not an overflow
    reader.Parse<rapidjson::kParseStopWhenDoneFlag | parse_flags>(ms, handler);
  }
  return {keys.begin() + std::ptrdiff_t(known), keys.end()};
}

//! Of the rows of the array @p data past those of @p head, the beginning of
//! it a probe reads: the keys of its objects, and the values of its arrays
//! past the most the head's have
struct LaterColumns
{
  std::vector<std::string> keys;
  int64_t headWidth{};
  int64_t width{};
};
LaterColumns laterArrayColumns(std::string_view data, std::string_view head)
{
  LaterColumns res;
  ossia::hash_map<std::string, int> seen;
  TopKeys handler{res.keys, seen, 2};
  const auto scan = [&](std::string_view text) {
    handler.depth = 0;
    handler.inRow = false;
    rapidjson::MemoryStream ms{text.data(), text.size()};
    rapidjson::Reader reader;
    reader.Parse<rapidjson::kParseStopWhenDoneFlag | parse_flags>(ms, handler);
  };
  scan(head);
  const std::size_t known = res.keys.size();
  res.headWidth = handler.width;
  scan(skipBom(data));
  res.width = handler.width;
  res.keys.erase(res.keys.begin(), res.keys.begin() + std::ptrdiff_t(known));
  return res;
}

//! Columns of keys only the rows past the ones probed have, named as
//! JsonReading::build names them: "pressure [Pa]" is pressure in Pa, an
//! empty key the column's index
void addLaterKeys(ColumnList& cols, const std::vector<std::string>& keys)
{
  for(const auto& k : keys)
  {
    ColumnInfo c;
    splitNameAndUnit(k, c.name, c.unit);
    if(c.name.empty())
      c.name = "col" + std::to_string(cols.size());
    cols.push_back(std::move(c));
  }
}
}

std::optional<ColumnList> JSONDataReader::columns(
    const QString& path, const Recipe& recipe, QString& error) const
{
  if(isLines(path))
  {
    // The first rows, then the keys only the lines after them have: their
    // columns are there from the start, at the end
    auto cols = Reader::columns(path, recipe, error);
    if(cols && recipe.maxRows >= 0 && recipe.columns.empty())
    {
      detail::MappedFile m{path};
      if(m.ok)
        addLaterKeys(*cols, laterKeys(m.data, recipe));
    }
    return cols;
  }
  try
  {
    QFile f{path};
    if(!f.open(QIODevice::ReadOnly))
    {
      error = QObject::tr("Cannot open %1: %2").arg(path, f.errorString());
      return std::nullopt;
    }
    if(f.size() <= qint64(probe_bytes))
    {
      f.close();
      return Reader::columns(path, recipe, error);
    }
    // What reprobe() reads: the first rows of each column of an object of
    // arrays, else the beginning of the document, closed
    const QByteArray head = f.read(probe_bytes);
    std::string text;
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
      text = firstRowsOfColumns(m.data, 64);
    }
    if(text.empty())
      text = closeTruncated(std::string_view(head.constData(), head.size()));
    if(text.empty())
    {
      error = QObject::tr("Cannot read the beginning of %1").arg(path);
      return std::nullopt;
    }
    Progress progress;
    if(auto t = readData(text, recipe, progress, error))
    {
      // An array of objects: the keys of the objects past the beginning
      // too, as for JSON lines
      auto cols = t->columns;
      if(text.front() == '[' && recipe.maxRows >= 0 && recipe.columns.empty())
      {
        f.close();
        detail::MappedFile m{path};
        if(m.ok)
        {
          const auto later = laterArrayColumns(m.data, text);
          addLaterKeys(cols, later.keys);
          // Arrays: the positions past those of the head, named as
          // JsonReading::build names them
          for(int64_t i = later.headWidth; i < later.width; i++)
          {
            ColumnInfo c;
            c.name = "col" + std::to_string(i);
            cols.push_back(std::move(c));
          }
        }
      }
      return cols;
    }
  }
  catch(...)
  {
    error = QObject::tr("Cannot read %1").arg(path);
  }
  return std::nullopt;
}

int64_t JSONDataReader::memoryEstimate(const QString& path, const Recipe& recipe) const
{
  // A document is parsed whole: what it takes so; lines one at a time
  if(isLines(path))
    return Reader::memoryEstimate(path, recipe);
  try
  {
    detail::MappedFile f{path};
    if(f.ok)
      return std::max(
          int64_t(f.data.size()), documentBytes(skipBom(f.data), detail::maxDecodedBatch));
  }
  catch(...)
  {
  }
  return Reader::memoryEstimate(path, recipe);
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
    if(isLines(path))
      return readLines(f.data, recipe, progress, error);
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
