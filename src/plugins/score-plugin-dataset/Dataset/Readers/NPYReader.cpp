#include "NPYReader.hpp"

#include <Dataset/Readers/MappedFile.hpp>

#include <charconv>
#include <cstring>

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
    return detail::probeFromTable(*t, format());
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
        auto t = e.integral ? toNanoseconds(e.i, recipe.timeUnit)
                            : toNanoseconds(e.d, recipe.timeUnit);
        if(!t)
          continue;
        b.time(*t);
      }
      for(std::size_t k = 0; k < cols.size(); k++)
      {
        const auto e = element(h, row + cols[k] * h.size);
        if(h.kind == Kind::Bool)
          b.boolean(k, e.i != 0);
        else
          b.number(k, e.d, e.integral);
      }
      b.endRow();
    }
    progress.set(rows, rows);
    return b.finalize();
  }
  catch(...)
  {
    error = QObject::tr("Cannot read the .npy data");
  }
  return {};
}
}
