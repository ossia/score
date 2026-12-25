#include "NPYReader.hpp"

#include <Dataset/Readers/MappedFile.hpp>

#include <ossia/math/safe_math.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <cstring>
#include <mutex>
#include <string>

namespace Dataset
{
namespace
{
enum class Kind : uint8_t
{
  Float,
  Signed,
  Unsigned,
  Bool
};

struct Header
{
  Kind kind{};
  uint8_t size{};
  int64_t rows{};
  int64_t cols{1};
  bool two_d{};
  std::size_t data_offset{};
};

std::string_view skipSpaces(std::string_view s) noexcept
{
  while(!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n'))
    s.remove_prefix(1);
  return s;
}

//! The text after "'key':" in the header dict.
std::optional<std::string_view> field(std::string_view dict, std::string_view key) noexcept
{
  for(char q : {'\'', '"'})
  {
    std::string k;
    k.reserve(key.size() + 2);
    k += q;
    k += key;
    k += q;
    if(auto p = dict.find(k); p != std::string_view::npos)
    {
      auto rest = skipSpaces(dict.substr(p + k.size()));
      if(rest.empty() || rest.front() != ':')
        return std::nullopt;
      return skipSpaces(rest.substr(1));
    }
  }
  return std::nullopt;
}

bool parseHeader(std::string_view data, Header& h, QString& error)
{
  if(data.size() < 10 || !data.starts_with("\x93NUMPY"))
  {
    error = QObject::tr("Not a NumPy .npy file");
    return false;
  }
  const auto major = uint8_t(data[6]);
  std::size_t len{}, start{};
  if(major == 1)
  {
    len = uint8_t(data[8]) | (std::size_t(uint8_t(data[9])) << 8);
    start = 10;
  }
  else if(major == 2 || major == 3)
  {
    if(data.size() < 12)
    {
      error = QObject::tr("Truncated .npy header");
      return false;
    }
    uint32_t l{};
    std::memcpy(&l, data.data() + 8, 4);
    len = l;
    start = 12;
  }
  else
  {
    error = QObject::tr("Unsupported .npy format version %1").arg(major);
    return false;
  }
  if(start + len > data.size())
  {
    error = QObject::tr("Truncated .npy header");
    return false;
  }
  const auto dict = data.substr(start, len);
  h.data_offset = start + len;

  // 'descr': '<f4'
  auto descr = field(dict, "descr");
  if(!descr || descr->size() < 2 || (descr->front() != '\'' && descr->front() != '"'))
  {
    error = QObject::tr("The .npy header has no simple dtype");
    return false;
  }
  const char quote = descr->front();
  const auto end = descr->find(quote, 1);
  if(end == std::string_view::npos || end < 4)
  {
    error = QObject::tr("The .npy header has no simple dtype");
    return false;
  }
  const auto type = descr->substr(1, end - 1);
  const char order = type[0];
  const char kind = type[1];
  int size{};
  if(auto [p, ec] = std::from_chars(type.data() + 2, type.data() + type.size(), size);
     ec != std::errc{} || p != type.data() + type.size())
  {
    error = QObject::tr("Unsupported .npy dtype %1").arg(QLatin1String(type));
    return false;
  }
  switch(kind)
  {
    case 'f':
      h.kind = Kind::Float;
      if(size != 4 && size != 8)
        size = 0;
      break;
    case 'i':
      h.kind = Kind::Signed;
      break;
    case 'u':
      h.kind = Kind::Unsigned;
      break;
    case 'b':
      h.kind = Kind::Bool;
      if(size != 1)
        size = 0;
      break;
    default:
      size = 0;
      break;
  }
  if(size != 1 && size != 2 && size != 4 && size != 8)
  {
    error = QObject::tr("Unsupported .npy dtype %1").arg(QLatin1String(type));
    return false;
  }
  if(order == '>' && size > 1)
  {
    error = QObject::tr("Big-endian .npy arrays are not supported");
    return false;
  }
  if(order != '<' && order != '|' && order != '=' && order != '>')
  {
    error = QObject::tr("Unsupported .npy dtype %1").arg(QLatin1String(type));
    return false;
  }
  h.size = uint8_t(size);

  // 'fortran_order': False
  auto fortran = field(dict, "fortran_order");
  if(!fortran || !fortran->starts_with("False"))
  {
    error = QObject::tr("Only C-ordered .npy arrays are supported");
    return false;
  }

  // 'shape': (3, 2)
  auto shape = field(dict, "shape");
  if(!shape || shape->empty() || shape->front() != '(')
  {
    error = QObject::tr("The .npy header has no shape");
    return false;
  }
  std::vector<int64_t> dims;
  auto s = shape->substr(1);
  for(;;)
  {
    s = skipSpaces(s);
    if(s.empty())
    {
      error = QObject::tr("The .npy header has no shape");
      return false;
    }
    if(s.front() == ')')
      break;
    int64_t d{};
    auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), d);
    if(ec != std::errc{} || d < 0)
    {
      error = QObject::tr("Invalid .npy shape");
      return false;
    }
    dims.push_back(d);
    s = skipSpaces(s.substr(p - s.data()));
    if(!s.empty() && s.front() == ',')
      s.remove_prefix(1);
  }
  if(dims.size() != 1 && dims.size() != 2)
  {
    error = QObject::tr("Only 1D and 2D .npy arrays are supported (this one has %1 "
                           "dimensions)")
                .arg(dims.size());
    return false;
  }
  h.rows = dims[0];
  h.two_d = dims.size() == 2;
  h.cols = h.two_d ? dims[1] : 1;
  if(h.cols == 0 || h.cols > 65536)
  {
    error = QObject::tr("Unsupported .npy shape: %1 columns").arg(h.cols);
    return false;
  }

  int64_t count{};
  if(detail::mul_overflow(h.rows, h.cols, &count)
     || detail::mul_overflow(count, int64_t(h.size), &count)
     || uint64_t(count) > data.size() - h.data_offset)
  {
    error = QObject::tr("The .npy data is shorter than its shape");
    return false;
  }
  return true;
}

template <typename T>
T load(const char* p) noexcept
{
  T t;
  std::memcpy(&t, p, sizeof(T));
  return t;
}

//! The element as a double, and as an exact integer when it is one.
struct Element
{
  double d{};
  int64_t i{};
  bool integral{};
};

Element element(const Header& h, const char* p) noexcept
{
  Element e;
  switch(h.kind)
  {
    case Kind::Float:
      e.d = h.size == 4 ? double(load<float>(p)) : load<double>(p);
      break;
    case Kind::Bool:
      e.i = *p != 0;
      e.d = double(e.i);
      e.integral = true;
      break;
    case Kind::Signed:
      switch(h.size)
      {
        case 1: e.i = load<int8_t>(p); break;
        case 2: e.i = load<int16_t>(p); break;
        case 4: e.i = load<int32_t>(p); break;
        default: e.i = load<int64_t>(p); break;
      }
      e.d = double(e.i);
      e.integral = true;
      break;
    case Kind::Unsigned: {
      uint64_t u{};
      switch(h.size)
      {
        case 1: u = load<uint8_t>(p); break;
        case 2: u = load<uint16_t>(p); break;
        case 4: u = load<uint32_t>(p); break;
        default: u = load<uint64_t>(p); break;
      }
      e.d = double(u);
      e.integral = u <= uint64_t(std::numeric_limits<int64_t>::max());
      e.i = int64_t(u);
      break;
    }
  }
  return e;
}
}

QString NPYReader::format() const noexcept
{
  return QStringLiteral("npy");
}

QSet<QString> NPYReader::extensions() const noexcept
{
  return {QStringLiteral("npy")};
}

std::optional<Probe> NPYReader::probe(const QString& path, QString& error) const
{
  try
  {
    detail::MappedFile f{path};
    if(!f.ok)
    {
      error = f.error;
      return std::nullopt;
    }
    Recipe r;
    r.maxRows = 64;
    Progress progress;
    auto t = readData(f.data, r, progress, error);
    if(!t)
      return std::nullopt;
    Probe p = detail::probeFromTable(*t, format());
    if(Header h; parseHeader(f.data, h, error))
      p.rows = h.rows;
    return p;
  }
  catch(...)
  {
    error = QObject::tr("Cannot read %1").arg(path);
    return std::nullopt;
  }
}

TablePtr NPYReader::read(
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

TablePtr NPYReader::readData(
    std::string_view data, const Recipe& recipe, Progress& progress, QString& error)
{
  try
  {
    Header h;
    if(!parseHeader(data, h, error))
      return {};

    if(recipe.timeColumn >= h.cols)
    {
      error = QObject::tr("No time column %1").arg(recipe.timeColumn);
      return {};
    }
    const auto cols = detail::selectedColumns(recipe, int(h.cols));
    const int tc = recipe.timeColumn;
    const int64_t rows
        = recipe.maxRows >= 0 ? std::min(recipe.maxRows, h.rows) : h.rows;

    TableBuilder b{cols.size()};
    for(std::size_t k = 0; k < cols.size(); k++)
      b.setName(k, h.two_d ? "col" + std::to_string(cols[k]) : std::string("value"));
    b.setRate(recipe.rate > 0. ? recipe.rate : 1.);
    b.setOrder(recipe.order);
    b.reserve(rows);

    const char* base = data.data() + h.data_offset;
    const std::size_t row_bytes = std::size_t(h.cols) * h.size;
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
      const char* row = base + r * row_bytes;
      if(tc >= 0)
      {
        const auto e = element(h, row + tc * h.size);
        auto t = e.integral ? toNanoseconds(e.i, TimeFormat::of(recipe))
                            : toNanoseconds(e.d, TimeFormat::of(recipe));
        if(!t)
          continue;
        b.time(*t);
      }
      for(std::size_t k = 0; k < cols.size(); k++)
      {
        const auto e = element(h, row + cols[k] * h.size);
        if(h.kind == Kind::Bool)
          b.boolean(k, e.i != 0);
        else if(e.integral)
          b.integer(k, e.i);
        else
          b.number(k, e.d, false);
      }
      b.endRow();
    }
    progress.set(rows, rows);
    auto t = b.finalize();
    if(!t)
      error = budgetError(b.budget());
    return t;
  }
  catch(...)
  {
    error = QObject::tr("Cannot read the .npy data");
  }
  return {};
}
}

namespace Dataset
{
namespace
{
//! A streamed .npy file: its rows read from the file by ranges once indexed.
class NpyRowSource final : public RowSource
{
public:
  //! Not mapped once indexed
  std::unique_ptr<detail::MappedFile> file;
  Header header;
  std::vector<int> cols;
  Table layout;

  bool read(int64_t first, int64_t count, Table& out, QString& error) const override
  {
    if(first < 0 || count < 0 || first + count > header.rows)
    {
      error = QObject::tr("Rows out of the file");
      return false;
    }
    prepareChunk(layout, count, out);
    const int64_t row_bytes = header.cols * int64_t(header.size);
    // The rows are stored whole: read by batches, so that a few columns of a
    // wide file do not read all of them at once
    const int64_t batch = std::max<int64_t>(1, maxRawBytes / std::max<int64_t>(row_bytes, 1));
    std::lock_guard lock{m_mutex};
    for(int64_t done = 0; done < count;)
    {
      const int64_t n = std::min(batch, count - done);
      if(!file->readAt(
             int64_t(header.data_offset) + (first + done) * row_bytes, n * row_bytes,
             m_bytes, error))
        return false;
      for(std::size_t k = 0; k < cols.size(); k++)
      {
        const auto& info = layout.columns[k];
        float* dst = out.numericBlocks[info.offset].mut().data() + done;
        const char* p = m_bytes.data() + cols[k] * header.size;
        if(info.exact >= 0)
        {
          // Integers float32 does not hold: exactly too
          int64_t* ex = out.exactBlocks[info.exact].mut().data() + done;
          for(int64_t r = 0; r < n; r++, p += row_bytes)
          {
            const auto e = element(header, p);
            dst[r] = float(e.d);
            ex[r] = e.integral ? e.i : missingInteger;
          }
        }
        else
          for(int64_t r = 0; r < n; r++, p += row_bytes)
            dst[r] = float(element(header, p).d);
      }
      done += n;
    }
    return true;
  }

  //! What one read from the file holds at most, beyond a row
  static constexpr int64_t maxRawBytes = int64_t(4) << 20;

private:
  mutable std::mutex m_mutex;
  mutable std::string m_bytes;
};
}

int64_t NPYReader::memoryEstimate(const QString& path, const Recipe& recipe) const
{
  detail::MappedFile f{path};
  if(!f.ok)
    return 0;
  Header h;
  QString error;
  if(!parseHeader(f.data, h, error))
    return int64_t(f.data.size());
  const auto cols = detail::selectedColumns(recipe, int(h.cols));
  const int64_t rows = recipe.maxRows >= 0 ? std::min(recipe.maxRows, h.rows) : h.rows;
  // A float each; for integers float32 may not hold, which the header cannot
  // rule out, their exact values too
  const bool exact = (h.kind == Kind::Signed || h.kind == Kind::Unsigned) && h.size >= 4;
  const int64_t perValue = 4 + (exact ? 8 : 0);
  return rows * (int64_t(cols.size()) * perValue + (recipe.timeColumn >= 0 ? 8 : 0));
}

StreamPtr NPYReader::openStream(
    const QString& path, const Recipe& recipe, Progress& progress, QString& error) const
{
  if(!streamable(recipe.order))
  {
    error = orderNotStreamable();
    return {};
  }
  try
  {
    auto src = std::make_shared<NpyRowSource>();
    src->file = std::make_unique<detail::MappedFile>(path);
    if(!src->file->ok)
    {
      error = src->file->error;
      return {};
    }
    const auto data = src->file->data;
    auto& h = src->header;
    if(!parseHeader(data, h, error))
      return {};
    if(recipe.timeColumn >= h.cols)
    {
      error = QObject::tr("No time column %1").arg(recipe.timeColumn);
      return {};
    }
    src->cols = detail::selectedColumns(recipe, int(h.cols));
    const auto& cols = src->cols;
    const int tc = recipe.timeColumn;
    if(recipe.maxRows >= 0)
      h.rows = std::min(recipe.maxRows, h.rows);
    const int64_t rows = h.rows;

    std::vector<ColumnInfo> columns(cols.size());
    StreamStats stats{columns};
    std::vector<int64_t> times;
    if(tc >= 0)
    {
      if(rows > detail::maxIndexedTimes())
      {
        error = detail::timesNotIndexed();
        return {};
      }
      times.reserve(rows);
    }
    // Floats never make an integer column, even of NaN and infinities only
    std::vector<uint8_t> integral(cols.size(), h.kind == Kind::Float ? 0 : 1);
    std::vector<double> maxAbs(cols.size());

    const char* base = data.data() + h.data_offset;
    const std::size_t row_bytes = std::size_t(h.cols) * h.size;
    progress.set(0, rows);
    for(int64_t r = 0; r < rows; r++)
    {
      if((r & 65535) == 65535)
      {
        progress.set(r, rows);
        if(progress.cancelled())
        {
          error = QObject::tr("Cancelled");
          return {};
        }
        src->file->release(
            h.data_offset + std::size_t(r - 65535) * row_bytes, 65536 * row_bytes);
      }
      const char* row = base + r * row_bytes;
      if(tc >= 0)
      {
        const auto e = element(h, row + tc * h.size);
        auto t = e.integral ? toNanoseconds(e.i, TimeFormat::of(recipe))
                            : toNanoseconds(e.d, TimeFormat::of(recipe));
        if(!t)
        {
          // Its rows are found by their position: none can be left out
          error = QObject::tr("Row %1 has no time: the file cannot be streamed").arg(r + 1);
          return {};
        }
        if(!times.empty() && *t < times.back())
        {
          // As stored, a time earlier than one before plays at that one;
          // sorted, the file would have to be read whole
          if(recipe.order == RowOrder::Sorted)
          {
            error = rowsNotInTimeOrder();
            return {};
          }
          *t = times.back();
        }
        times.push_back(*t);
      }
      for(std::size_t k = 0; k < cols.size(); k++)
      {
        const auto e = element(h, row + cols[k] * h.size);
        if(ossia::safe_isfinite(e.d))
        {
          integral[k] = integral[k] && e.integral;
          maxAbs[k] = std::max(maxAbs[k], std::abs(e.d));
        }
        stats.number(k, 0, float(e.d));
      }
      stats.endRow();
    }

    auto s = std::make_shared<Stream>();
    auto& schema = s->schema;
    schema.rows = rows;
    schema.rate = recipe.rate > 0. ? recipe.rate : 1.;
    schema.columns = std::move(columns);
    int32_t exactBlocks = 0;
    for(std::size_t k = 0; k < cols.size(); k++)
    {
      auto& info = schema.columns[k];
      info.name = h.two_d ? "col" + std::to_string(cols[k]) : std::string("value");
      constexpr double int_max = std::numeric_limits<int32_t>::max();
      info.type = h.kind == Kind::Bool ? ossia::val_type::BOOL
                  : (rows > 0 && integral[k] && maxAbs[k] <= int_max)
                      ? ossia::val_type::INT
                      : ossia::val_type::FLOAT;
      // Integers float32 does not all hold: kept exactly as well, as a table
      // read whole keeps them (Table::exactBlocks)
      if(rows > 0 && h.kind != Kind::Bool && h.kind != Kind::Float && integral[k]
         && maxAbs[k] > double(int64_t(1) << 24))
        info.exact = exactBlocks++;
    }
    assignOffsets(schema.columns);
    stats.finish(schema.columns, s->overview);
    if(tc >= 0)
      schema.time = std::move(times);
    src->file->unmap();
    src->layout.columns = schema.columns;
    src->layout.rate = schema.rate;
    s->source = std::move(src);
    progress.set(rows, rows);
    return s;
  }
  catch(const std::bad_alloc&)
  {
    error = QObject::tr("Not enough memory to index %1").arg(path);
  }
  catch(...)
  {
    error = QObject::tr("Cannot read %1").arg(path);
  }
  return {};
}
}
