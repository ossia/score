// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ValueConversion.hpp"

#include <State/Address.hpp>
#include <State/Value.hpp>

#include <score/serialization/AnySerialization.hpp>
#include <score/serialization/MapSerialization.hpp>
#include <score/serialization/StringConstants.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/apply.hpp>
#include <ossia/detail/parse_strict.hpp>
#include <ossia/network/value/value.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <boost/tokenizer.hpp>

#include <QLocale>
#include <QObject>
#include <QStringDecoder>
#include <QStringList>
#include <QVector2D>
#include <QVector3D>
#include <QVector4D>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace State
{
namespace convert
{
static constexpr bool not_display_character(unsigned char c) noexcept
{
  return c < ' ' && (c != '\r' && c != '\n');
}

// Indexed by ossia::value's variant order; the last entry is the fallback.
const std::array<const QString, 11> ValuePrettyTypes{
    {QObject::tr("Float"), QObject::tr("Int"), QObject::tr("Vec2f"),
     QObject::tr("Vec3f"), QObject::tr("Vec4f"), QObject::tr("Impulse"),
     QObject::tr("Bool"), QObject::tr("String"), QObject::tr("List"),
     QObject::tr("Map"), QObject::tr("None")}};

const std::array<std::pair<QString, ossia::val_type>, 10> ValuePrettyTypesPairArray{
    {std::make_pair(QObject::tr("Impulse"), ossia::val_type::IMPULSE),
     std::make_pair(QObject::tr("Int"), ossia::val_type::INT),
     std::make_pair(QObject::tr("Float"), ossia::val_type::FLOAT),
     std::make_pair(QObject::tr("Bool"), ossia::val_type::BOOL),
     std::make_pair(QObject::tr("String"), ossia::val_type::STRING),
     std::make_pair(QObject::tr("Map"), ossia::val_type::MAP),
     std::make_pair(QObject::tr("Vec2f"), ossia::val_type::VEC2F),
     std::make_pair(QObject::tr("Vec3f"), ossia::val_type::VEC3F),
     std::make_pair(QObject::tr("Vec4f"), ossia::val_type::VEC4F),
     std::make_pair(QObject::tr("List"), ossia::val_type::LIST)}};

template <>
QVariant value(const ossia::value& val)
{
  struct vis
  {
  public:
    using return_type = QVariant;
    return_type operator()() const noexcept { return QVariant{}; }
    return_type operator()(const impulse&) const noexcept
    {
      return QVariant::fromValue(State::impulse{});
    }
    return_type operator()(int i) const noexcept { return QVariant::fromValue(i); }
    return_type operator()(float f) const noexcept { return QVariant::fromValue(f); }
    return_type operator()(bool b) const noexcept { return QVariant::fromValue(b); }
    return_type operator()(const QString& s) const noexcept
    {
      return QVariant::fromValue(s);
    }
    return_type operator()(const std::string& s) const noexcept
    {
      if(Q_UNLIKELY(ossia::any_of(s, not_display_character)))
        return QVariant::fromValue(QStringLiteral("<binary>"));
      return operator()(QString::fromStdString(s));
    }
    return_type operator()(char c) const noexcept
    {
      return QVariant::fromValue(QChar(c));
    }
    return_type operator()(vec2f t) const noexcept { return QVector2D{t[0], t[1]}; }
    return_type operator()(vec3f t) const noexcept
    {
      return QVector3D{t[0], t[1], t[2]};
    }
    return_type operator()(vec4f t) const noexcept
    {
      return QVector4D{t[0], t[1], t[2], t[3]};
    }
    return_type operator()(const list_t& t) const noexcept
    {
      QVariantList arr;
      arr.reserve(t.size());

      for(const auto& elt : t)
      {
        arr.push_back(ossia::apply(*this, elt.v));
      }

      return arr;
    }
    return_type operator()(const ossia::value_map_type& t) const noexcept
    {
      QVariantMap arr;

      for(const auto& [k, v] : t)
      {
        arr.insert(QString::fromStdString(k), ossia::apply(*this, v));
      }

      return arr;
    }
  };

  return ossia::apply(vis{}, val.v);
}

QString textualType(const ossia::value& val)
{
  struct vis
  {
  public:
    using return_type = QString;
    return_type operator()() const { return QStringLiteral("None"); }
    return_type operator()(impulse) const { return QStringLiteral("Impulse"); }
    return_type operator()(int i) const { return QStringLiteral("Int"); }
    return_type operator()(float f) const { return QStringLiteral("Float"); }
    return_type operator()(bool b) const { return QStringLiteral("Bool"); }
    return_type operator()(const std::string& s) const
    {
      return QStringLiteral("String");
    }
    return_type operator()(char c) const { return QStringLiteral("Char"); }
    return_type operator()(vec2f t) const { return QStringLiteral("Vec2f"); }
    return_type operator()(vec3f t) const { return QStringLiteral("Vec3f"); }
    return_type operator()(vec4f t) const { return QStringLiteral("Vec4f"); }
    return_type operator()(const list_t& t) const { return QStringLiteral("List"); }
    return_type operator()(const ossia::value_map_type& t) const
    {
      return QStringLiteral("Map");
    }
  };

  return ossia::apply(vis{}, val.v);
}

QString prettyType(const ossia::value& val)
{
  const auto& impl = val.v;
  if((std::size_t)impl.which() < ValuePrettyTypes.size())
    return ValuePrettyTypes.at(impl.which());
  else
    return ValuePrettyTypes.back();
}

const QStringList& ValuePrettyTypesList()
{
  static bool init = false;
  static QStringList lst;
  if(!init)
  {
    for(const auto& str : ValuePrettyTypes)
      lst.append(str);
    init = true;
  }
  return lst;
}

template <>
int value(const ossia::value& val)
{
  struct
  {
  public:
    using return_type = int;
    return_type operator()() const { return 0; }
    return_type operator()(const impulse&) const { return 0; }
    return_type operator()(int v) const { return v; }
    return_type operator()(float v) const { return v; }
    return_type operator()(bool v) const { return v; }
    return_type operator()(const std::string& v) const
    {
      return QLocale::c().toInt(QString::fromStdString(v));
    }
    return_type operator()(char v) const { return QLocale::c().toInt(QString(v)); }
    return_type operator()(const vec2f& v) const { return 0; }
    return_type operator()(const vec3f& v) const { return 0; }
    return_type operator()(const vec4f& v) const { return 0; }
    return_type operator()(const list_t& v) const { return 0; }
    return_type operator()(const ossia::value_map_type& v) const { return 0; }
  } visitor{};

  return ossia::apply(visitor, val.v);
}

template <>
float value(const ossia::value& val)
{
  struct
  {
  public:
    using return_type = float;
    return_type operator()() const { return {}; }
    return_type operator()(const impulse&) const { return {}; }
    return_type operator()(int v) const { return v; }
    return_type operator()(float v) const { return v; }
    return_type operator()(bool v) const { return v; }
    return_type operator()(const QString& v) const { return QLocale::c().toFloat(v); }
    return_type operator()(const std::string& v) const
    {
      return operator()(QString::fromStdString(v));
    }
    return_type operator()(char v) const { return QLocale::c().toFloat(QString(v)); }
    return_type operator()(const vec2f& v) const { return 0; }
    return_type operator()(const vec3f& v) const { return 0; }
    return_type operator()(const vec4f& v) const { return 0; }
    return_type operator()(const list_t& v) const { return {}; }
    return_type operator()(const ossia::value_map_type& v) const { return 0; }
  } visitor{};

  return ossia::apply(visitor, val.v);
}
template <>
double value(const ossia::value& val)
{
  return (double)value<float>(val);
}

template <>
bool value(const ossia::value& val)
{
  struct
  {
  public:
    using return_type = bool;
    return_type operator()() const { return {}; }
    return_type operator()(const impulse&) const { return {}; }
    return_type operator()(int v) const { return v; }
    return_type operator()(float v) const { return v; }
    return_type operator()(bool v) const { return v; }
    return_type operator()(const std::string& ve) const
    {
      auto& strings = score::StringConstant();

      auto& v = ve;
      return v == strings.lowercase_true || v == strings.True
             || v == strings.lowercase_yes || v == strings.Yes;
    }
    return_type operator()(char v) const
    {
      return v == 't' || v == 'T' || v == 'y' || v == 'Y';
    }
    return_type operator()(const vec2f& v) const { return false; }
    return_type operator()(const vec3f& v) const { return false; }
    return_type operator()(const vec4f& v) const { return false; }
    return_type operator()(const list_t& v) const { return false; }
    return_type operator()(const ossia::value_map_type& v) const { return false; }
  } visitor{};

  return ossia::apply(visitor, val.v);
}

template <>
QChar value(const ossia::value& val)
{
  struct
  {
  public:
    using return_type = QChar;
    return_type operator()() const { return '-'; }
    return_type operator()(const impulse&) const { return '-'; }
    return_type operator()(int) const { return '-'; }
    return_type operator()(float) const { return '-'; }
    return_type operator()(bool v) const { return v ? 'T' : 'F'; }
    return_type operator()(const std::string& s) const
    {
      return !s.empty() ? s[0] : '-';
    } // TODO boueeeff
    return_type operator()(char v) const { return v; }
    return_type operator()(const vec2f& v) const { return '-'; }
    return_type operator()(const vec3f& v) const { return '-'; }
    return_type operator()(const vec4f& v) const { return '-'; }
    return_type operator()(const list_t&) const { return '-'; }
    return_type operator()(const ossia::value_map_type& v) const { return '-'; }
  } visitor{};

  return ossia::apply(visitor, val.v);
}

template <>
QString value(const ossia::value& val)
{
  struct
  {
    using return_type = QString;
    return_type operator()() const { return {}; }
    return_type operator()(const State::impulse&) const { return {}; }
    return_type operator()(int i) const { return QLocale::c().toString(i); }
    return_type operator()(float f) const { return QLocale::c().toString(f); }
    return_type operator()(bool b) const
    {
      return QString::fromStdString(
          b ? score::StringConstant().lowercase_true
            : score::StringConstant().lowercase_false);
    }
    return_type operator()(const std::string& s) const
    {
      return QString::fromStdString(s);
    }
    return_type operator()(char c) const { return QChar(c); }
    return_type operator()(const vec2f& v) const { return {}; }
    return_type operator()(const vec3f& v) const { return {}; }
    return_type operator()(const vec4f& v) const { return {}; }
    return_type operator()(const std::vector<ossia::value>& t) const { return {}; }
    return_type operator()(const ossia::value_map_type& v) const { return {}; }
  } visitor{};

  return ossia::apply(visitor, val.v);
}

template <std::size_t N>
auto string_to_vec(std::string_view s0)
{
  std::array<float, N> o{};
  if(!s0.empty() && s0.front() == '[')
    s0.remove_prefix(1);
  if(!s0.empty() && s0.back() == ']')
    s0.remove_suffix(1);

  using tok_t = boost::tokenizer<
      boost::escaped_list_separator<char>, std::string_view::const_iterator>;
  tok_t tok(s0.begin(), s0.end());
  std::size_t i = 0;
  for(std::string_view f : tok)
  {
    f.remove_prefix(std::min(f.find_first_not_of(" "), f.size()));

    if(auto trim_pos = f.find(' '); trim_pos != f.npos)
      f.remove_suffix(f.size() - trim_pos);

    // Vector text also accepts an explicit positive sign.
    if(f.starts_with('+') && !f.starts_with("+-"))
      f.remove_prefix(1);
    o[i] = ossia::parse_strict<float>(f).value_or(0.f);

    i++;
    if(i >= N)
      break;
  }
  return o;
}

template <>
vec2f value(const ossia::value& val)
{
  struct vis
  {
    using return_type = vec2f;
    return_type operator()() const { return {}; }
    return_type operator()(const State::impulse&) const { return {}; }
    return_type operator()(int i) const { return {{float(i)}}; }
    return_type operator()(float f) const { return {{f}}; }
    return_type operator()(bool b) const { return {{float(b)}}; }
    return_type operator()(const std::string& s) const { return string_to_vec<2>(s); }
    return_type operator()(char c) const { return {}; }
    return_type operator()(const vec2f& v) const { return v; }
    return_type operator()(const vec3f& v) const { return {{v[0], v[1]}}; }
    return_type operator()(const vec4f& v) const { return {{v[0], v[1]}}; }
    return_type operator()(const std::vector<ossia::value>& t) const
    {
      const std::size_t n = t.size();
      const std::size_t n_2 = std::tuple_size<return_type>::value;
      return_type v{};
      for(std::size_t i = 0; i < std::min(n, n_2); i++)
      {
        v[i] = value<float>(t[i]);
      }
      return v;
    }
    return_type operator()(const ossia::value_map_type& v) const { return {}; }
  };

  return ossia::apply(vis{}, val.v);
}

template <>
vec3f value(const ossia::value& val)
{
  struct vis
  {
    using return_type = vec3f;
    return_type operator()() const { return {}; }
    return_type operator()(const State::impulse&) const { return {}; }
    return_type operator()(int i) const { return {{float(i)}}; }
    return_type operator()(float f) const { return {{f}}; }
    return_type operator()(bool b) const { return {{float(b)}}; }

    return_type operator()(const std::string& s) const { return string_to_vec<3>(s); }
    return_type operator()(char c) const { return {}; }
    return_type operator()(const vec2f& v) const { return {{v[0], v[1]}}; }
    return_type operator()(const vec3f& v) const { return v; }
    return_type operator()(const vec4f& v) const { return {{v[0], v[1], v[2]}}; }
    return_type operator()(const std::vector<ossia::value>& t) const
    {
      const std::size_t n = t.size();
      const std::size_t n_2 = std::tuple_size<return_type>::value;
      return_type v{};
      for(std::size_t i = 0; i < std::min(n, n_2); i++)
      {
        v[i] = value<float>(t[i]);
      }
      return v;
    }
    return_type operator()(const ossia::value_map_type& v) const { return {}; }
  };

  return ossia::apply(vis{}, val.v);
}

template <>
vec4f value(const ossia::value& val)
{
  struct vis
  {
    using return_type = vec4f;
    return_type operator()() const { return {}; }
    return_type operator()(const State::impulse&) const { return {}; }
    return_type operator()(int i) const { return {{float(i)}}; }
    return_type operator()(float f) const { return {{f}}; }
    return_type operator()(bool b) const { return {{float(b)}}; }
    return_type operator()(const std::string& s) const { return string_to_vec<4>(s); }
    return_type operator()(char c) const { return {}; }
    return_type operator()(const vec2f& v) const { return {{v[0], v[1]}}; }
    return_type operator()(const vec3f& v) const { return {{v[0], v[1], v[2]}}; }
    return_type operator()(const vec4f& v) const { return v; }
    return_type operator()(const std::vector<ossia::value>& t) const
    {
      const std::size_t n = t.size();
      const std::size_t n_2 = std::tuple_size<return_type>::value;
      return_type v{};
      for(std::size_t i = 0; i < std::min(n, n_2); i++)
      {
        v[i] = value<float>(t[i]);
      }
      return v;
    }
    return_type operator()(const ossia::value_map_type& v) const { return {}; }
  };

  return ossia::apply(vis{}, val.v);
}

template <>
list_t value(const ossia::value& val)
{
  struct vis
  {
    using return_type = list_t;
    return_type operator()() const { return {}; }
    return_type operator()(const State::impulse&) const { return {impulse{}}; }
    return_type operator()(int i) const { return {i}; }
    return_type operator()(float f) const { return {f}; }
    return_type operator()(bool b) const { return {b}; }
    return_type operator()(const std::string& s) const
    {
      if(s.empty())
        return {};

      if(auto v = parseValue(s))
      {
        if(auto t = v->target<list_t>())
          return *t;
      }

      return {s};
    }
    return_type operator()(char c) const { return {}; }
    return_type operator()(const vec2f& v) const { return {{v[0], v[1]}}; }
    return_type operator()(const vec3f& v) const { return {{v[0], v[1], v[2]}}; }
    return_type operator()(const vec4f& v) const { return {{v[0], v[1], v[2], v[3]}}; }
    return_type operator()(const std::vector<ossia::value>& t) const { return t; }
    return_type operator()(const ossia::value_map_type& v) const
    {
      list_t res;
      res.reserve(v.size());
      for(auto& [key, value] : v)
        res.push_back(list_t{key, value});
      return res;
    }
  };

  return ossia::apply(vis{}, val.v);
}

template <>
ossia::value_map_type value(const ossia::value& val)
{
  struct vis
  {
    using return_type = ossia::value_map_type;
    return_type operator()() const { return {}; }
    return_type operator()(const State::impulse&) const { return {{"0", impulse{}}}; }
    return_type operator()(int i) const { return {{"0", i}}; }
    return_type operator()(float f) const { return {{"0", f}}; }
    return_type operator()(bool b) const { return {{"0", b}}; }
    return_type operator()(const std::string& s) const
    {
      if(auto v = parseValue(s))
      {
        if(auto t = v->target<ossia::value_map_type>())
        {
          return *t;
        }
      }

      return {{"0", s}};
    }
    return_type operator()(char c) const { return {}; }
    return_type operator()(const vec2f& v) const { return {{"0", v[0]}, {"1", v[1]}}; }
    return_type operator()(const vec3f& v) const
    {
      return {{"0", v[0]}, {"1", v[1]}, {"2", v[2]}};
    }
    return_type operator()(const vec4f& v) const
    {
      return {{"0", v[0]}, {"1", v[1]}, {"2", v[2]}, {"3", v[3]}};
    }
    return_type operator()(const std::vector<ossia::value>& t) const
    {
      ossia::value_map_type ret;
      int k = 0;
      for(auto& v : t)
      {
        ret.emplace_back(std::to_string(k++), v);
      }
      return ret;
    }
    return_type operator()(const ossia::value_map_type& v) const { return v; }
  };

  return ossia::apply(vis{}, val.v);
}

template <>
std::string value(const ossia::value& val)
{
  return value<QString>(val).toStdString();
}

template <>
char value(const ossia::value& val)
{
  return value<QChar>(val).toLatin1();
}

bool isMultiLine(const QString& text) noexcept
{
  return text.contains('\n') || text.contains('\r');
}

bool isBinary(const QByteArray& bytes) noexcept
{
  // No transcode: this runs per cell per repaint.
  if(!bytes.isValidUtf8())
    return true;

  for(char c : bytes)
  {
    const auto u = (unsigned char)c;
    if(u == '\t' || u == '\n' || u == '\r')
      continue;
    if(u < 0x20 || u == 0x7F)
      return true;
  }
  return false;
}

QString binarySummary(const QByteArray& bytes)
{
  const auto head = QString::fromLatin1(bytes.left(6).toHex(' '));
  return QObject::tr("%1%2  [%3 bytes]")
      .arg(head)
      .arg(bytes.size() > 6 ? QStringLiteral("…") : QString{})
      .arg(bytes.size());
}

SingleLine splitSingleLine(const QString& text)
{
  // Already collapsed, usually: the models put toSingleLine's output in the
  // display role, and that is what a delegate is handed to paint.
  const QString whole = isMultiLine(text) ? toSingleLine(text) : text;

  // toSingleLine and binarySummary both glue their marker on with a double
  // space, and nothing else does. A translation that drops the brackets only
  // costs the marker its own pen.
  const int at = whole.lastIndexOf(QStringLiteral("  ["));
  if(at < 0 || !whole.endsWith(']'))
    return {whole, {}};

  return {whole.left(at), whole.mid(at + 2)};
}

//! The map form. The grammar has no rule for it -- a brace-delimited list of
//! `key: value` needs a hand-written scan to find the separators that are not
//! inside a nested list or a quoted string.
std::optional<ossia::value> parseMap(const QString& text)
{
  const auto t = text.trimmed();
  if(!t.startsWith('{') || !t.endsWith('}'))
    return std::nullopt;

  ossia::value_map_type map;
  const auto body = t.mid(1, t.size() - 2).trimmed();
  if(body.isEmpty())
    return ossia::value{map};

  int depth = 0;
  bool quoted = false;
  bool escaped = false;
  QString cur;
  QStringList entries;
  QList<int> seps; // the separating ':' of each entry, found while scanning
  int sep = -1;
  for(QChar c : body)
  {
    if(escaped)
    {
      // A \" inside a string is not the end of it.
      escaped = false;
      cur += c;
      continue;
    }

    if(quoted && c == '\\')
      escaped = true;
    else if(c == '"')
      quoted = !quoted;
    else if(!quoted && (c == '[' || c == '{'))
      depth++;
    else if(!quoted && (c == ']' || c == '}'))
      depth--;
    else if(!quoted && c == ':' && depth == 0 && sep < 0)
      sep = cur.size();

    if(c == ',' && depth == 0 && !quoted)
    {
      entries.push_back(cur);
      seps.push_back(sep);
      cur.clear();
      sep = -1;
    }
    else
    {
      cur += c;
    }
  }
  entries.push_back(cur);
  seps.push_back(sep);

  for(int i = 0; i < entries.size(); i++)
  {
    const auto& entry = entries[i];
    if(seps[i] < 0)
      return std::nullopt;

    // The key goes through the value parser too, so that its escapes read the
    // same way as any other string's.
    const auto keyText = entry.left(seps[i]).trimmed();
    std::string key;
    if(keyText.startsWith('"'))
    {
      auto parsed = parseValue(keyText.toStdString());
      auto* str = parsed ? parsed->target<std::string>() : nullptr;
      if(!str)
        return std::nullopt;
      key = *str;
    }
    else
    {
      key = keyText.toStdString();
    }

    auto val = parseValue(entry.mid(seps[i] + 1).trimmed().toStdString());
    if(!val)
      return std::nullopt;

    map.emplace_back(std::move(key), *val);
  }
  return ossia::value{map};
}

QString stringCellText(const QByteArray& bytes)
{
  if(isBinary(bytes))
    return binarySummary(bytes);
  return toSingleLine(QString::fromUtf8(bytes));
}

QString stringCellToolTip(const QByteArray& bytes)
{
  // A blob has nothing to read and can be megabytes: the cell's own summary
  // already says everything there is to say about it.
  if(isBinary(bytes))
    return {};

  const auto text = QString::fromUtf8(bytes);
  return isMultiLine(text) ? text : QString{};
}

//! What a collapsed cell says it is not showing. Spelled out rather than
//! tr("%n"): with no translator loaded Qt keeps the source string as it is, so
//! the plural form would read "[+1 lines]".
static QString lineMarker(int hidden)
{
  if(hidden <= 0)
    return QObject::tr("[+line break]");
  if(hidden == 1)
    return QObject::tr("[+1 line]");
  return QObject::tr("[+%1 lines]").arg(hidden);
}

QString toSingleLine(const QString& text)
{
  if(!isMultiLine(text))
    return text;

  // One pass rather than a split: CR, LF and CRLF all end one line.
  int first = -1;
  int hidden = 0;
  for(int i = 0; i < text.size(); i++)
  {
    const QChar c = text[i];
    if(c != '\n' && c != '\r')
      continue;

    if(first < 0)
      first = i;
    hidden++;
    if(c == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
      i++;
  }

  // A text ending on a line break hides no *line* past it, but it still holds
  // a break the cell cannot show; mark it, or the field goes read-only with
  // nothing to say why.
  if(text.endsWith('\n') || text.endsWith('\r'))
    hidden--;

  // Concatenated, not %1: the head is the value, and a value containing "%2"
  // would rewrite the count.
  return text.left(first) + QStringLiteral("  ") + lineMarker(hidden);
}

QString escapeStringLiteral(const QString& s)
{
  QString out;
  out.reserve(s.size());
  for(QChar c : s)
  {
    switch(c.unicode())
    {
      case '\\':
        out += QStringLiteral("\\\\");
        break;
      case '"':
        out += QStringLiteral("\\\"");
        break;
      case '\n':
        out += QStringLiteral("\\n");
        break;
      case '\r':
        out += QStringLiteral("\\r");
        break;
      case '\t':
        out += QStringLiteral("\\t");
        break;
      default:
        out += c;
        break;
    }
  }
  return out;
}

QString toPrettyString(float f)
{
  // A float carries this many decimal digits; asking for more only prints the
  // binary expansion (108.89f as a double is 108.88999938964844).
  static constexpr int significant = std::numeric_limits<float>::digits10 + 1;

  // Below this, decimal notation can no longer hold every digit the float has,
  // and above it, it starts spelling out digits the float never had.
  static constexpr int max_decimals = 20;
  static constexpr double max_value = 1e15;

  const double d = f;
  if(!std::isfinite(d))
    return QString::number(d);

  const double a = std::abs(d);
  const int magnitude = (a == 0.) ? 0 : int(std::floor(std::log10(a)));
  const int decimals = significant - magnitude - 1;

  if(a != 0. && (decimals > max_decimals || a >= max_value))
    return QString::number(d, 'g', significant);

  QString str = QString::number(d, 'f', std::max(decimals, 0));
  if(str.contains('.'))
  {
    while(str.endsWith('0'))
      str.chop(1);
    if(str.endsWith('.'))
      str.chop(1);
  }
  return str;
}

QString toPrettyString(const ossia::value& val)
{
  struct vis
  {
    QString operator()() const { return {}; }
    QString operator()(const State::impulse&) const { return {}; }
    QString operator()(int i) const
    {
      const auto& loc = QLocale::c();
      auto str = loc.toString(i);
      str.remove(loc.groupSeparator());
      return str;
    }
    //! The adorned form has to read back as the same *type*: "1" is an int, so
    //! a whole float keeps a point. toPrettyString(float) is the display
    //! spelling, and stays trimmed.
    QString operator()(float f) const
    {
      auto s = toPrettyString(f);
      const bool plain
          = !s.contains('.') && !s.contains('e') && !s.contains('E')
            && !s.contains(QStringLiteral("inf")) && !s.contains(QStringLiteral("nan"));
      return plain ? s + QStringLiteral(".0") : s;
    }
    QString operator()(bool b) const
    {
      return QString::fromStdString(
          b ? score::StringConstant().lowercase_true
            : score::StringConstant().lowercase_false);
    }
    QString operator()(const QString& s) const
    {
      return QString("\"%1\"").arg(escapeStringLiteral(s));
    }
    QString operator()(const std::string& s) const
    {
      return operator()(QString::fromStdString(s));
    }

    QString operator()(const vec2f& t) const
    {
      QString s{"["};

      s += this->operator()(t[0]);

      for(std::size_t i = 1; i < t.size(); i++)
      {
        s += ", ";
        s += this->operator()(t[i]);
      }

      s += "]";
      return s;
    }

    QString operator()(const vec3f& t) const
    {
      QString s{"["};

      s += this->operator()(t[0]);

      for(std::size_t i = 1; i < t.size(); i++)
      {
        s += ", ";
        s += this->operator()(t[i]);
      }

      s += "]";
      return s;
    }

    QString operator()(const vec4f& t) const
    {
      QString s{"["};

      s += this->operator()(t[0]);

      for(std::size_t i = 1; i < t.size(); i++)
      {
        s += ", ";
        s += this->operator()(t[i]);
      }

      s += "]";
      return s;
    }

    // FIXME refactor with js_string_outbound_visitor
    QString operator()(const std::vector<ossia::value>& t) const
    {
      QString s{"["};

      auto n = t.size();
      if(n >= 1)
      {
        s += ossia::apply(*this, t[0].v);
        for(std::size_t i = 1; i < n; i++)
        {
          s += ", ";
          s += ossia::apply(*this, t[i].v);
        }
      }

      s += "]";
      return s;
    }
    QString operator()(const ossia::value_map_type& t) const
    {
      QString s{"{"};

      auto n = t.size();
      if(n >= 1)
      {
        // UTF-8, matching the toStdString the readers use; Latin-1 turned a
        // key like "clé" into mojibake on the way back in.
        auto key = [](const auto& k) {
          return escapeStringLiteral(
              QString::fromUtf8(k.data(), (qsizetype)k.size()));
        };

        auto it = t.begin();
        s += QString{"\"%1\": "}.arg(key(it->first));
        s += ossia::apply(*this, it->second);

        for(++it; it != t.end(); ++it)
        {
          s += QString{", \"%1\": "}.arg(key(it->first));
          s += ossia::apply(*this, it->second);
        }
      }

      s += "}";
      return s;
    }
  };

  try
  {
    return ossia::apply(vis{}, val.v);
  }
  catch(std::exception& e)
  {
    return e.what();
  }
}

QString toDisplayString(const ossia::value& val)
{
  auto plain = value<QString>(val);
  if(!plain.isEmpty())
    return plain;
  return toPrettyString(val);
}

namespace
{
struct convert_helper
{
  ossia::value& toConvert;
  void operator()() const { toConvert = ossia::value{}; }
  void operator()(const State::impulse& v) const { toConvert = v; }

  template <typename T>
  void operator()(const T&) const
  {
    toConvert = value<T>(toConvert);
  }
};
}
bool convert(const ossia::value& orig, ossia::value& toConvert)
{
  ossia::apply(convert_helper{toConvert}, orig.v);
  return true;
}

ossia::value fromQVariant(const QVariant& val)
{
  return ossia::qt::qt_to_ossia{}(val);
}

QString prettyType(ossia::val_type t)
{
  return ValuePrettyTypes[static_cast<int>(t)];
}

const std::array<std::pair<QString, ossia::val_type>, 10>& ValuePrettyTypesMap()
{
  return ValuePrettyTypesPairArray;
}

const std::array<const QString, 11>& ValuePrettyTypesArray()
{
  return ValuePrettyTypes;
}
}
}

namespace State::convert
{
template <>
ossia::value value(const ossia::value& val)
{
  return val;
}

template <>
State::AddressAccessor value(const ossia::value& val)
{
  if(auto s = val.target<std::string>())
    if(auto res = State::parseAddressAccessor(QString::fromStdString(*s)))
      return *res;
  return {};
}
}
