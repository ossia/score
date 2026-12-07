#include "ValueClipboard.hpp"

#include <State/ValueConversion.hpp>
#include <State/ValueSerialization.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <ossia/network/domain/domain.hpp>

#include <QApplication>
#include <QClipboard>
#include <QMimeData>

namespace State
{
QString valueClipboardText(const ossia::value& v)
{
  switch(v.get_type())
  {
    case ossia::val_type::NONE:
      return {};
    case ossia::val_type::IMPULSE:
      return QStringLiteral("impulse");
    case ossia::val_type::STRING:
      return QString::fromStdString(*v.target<std::string>());
    default:
      return convert::toPrettyString(v);
  }
}

void setValueMimeData(QMimeData& mime, const ossia::value& v)
{
  mime.setData(score::mime::value(), toJson(v));
  mime.setText(valueClipboardText(v));
}

std::optional<ossia::value> parseValueText(const QString& text)
{
  if(text.trimmed().isEmpty())
    return std::nullopt;
  if(auto v = parseValue(text.toStdString()); v && v->valid())
    return v;
  return ossia::value{text.toStdString()};
}

std::optional<ossia::value> valueFromMimeData(const QMimeData* mime)
{
  if(!mime)
    return std::nullopt;

  if(mime->hasFormat(score::mime::value()))
  {
    auto v = fromJson<ossia::value>(mime->data(score::mime::value()));
    if(v.valid())
      return v;
    return std::nullopt;
  }

  for(const auto& fmt : mime->formats())
    if(fmt.startsWith(QStringLiteral("application/x-score-")))
      return std::nullopt;

  if(!mime->hasText())
    return std::nullopt;
  return parseValueText(mime->text());
}

static bool isNumeric(ossia::val_type t) noexcept
{
  switch(t)
  {
    case ossia::val_type::FLOAT:
    case ossia::val_type::INT:
    case ossia::val_type::BOOL:
    case ossia::val_type::VEC2F:
    case ossia::val_type::VEC3F:
    case ossia::val_type::VEC4F:
      return true;
    default:
      return false;
  }
}

std::optional<ossia::value> conformValue(
    ossia::value v, const ossia::value& current, const ossia::domain& domain,
    ossia::bounding_mode mode)
{
  if(!v.valid())
    return std::nullopt;

  if(current.valid() && v.get_type() != current.get_type())
  {
    if(auto str = v.target<std::string>(); str && isNumeric(current.get_type()))
    {
      auto parsed = parseValue(*str);
      if(!parsed || !parsed->valid() || parsed->get_type() == ossia::val_type::STRING)
        return std::nullopt;
      v = std::move(*parsed);
    }
    if(v.get_type() != current.get_type())
      convert::convert(current, v);
    if(!v.valid())
      return std::nullopt;
  }

  if(mode != ossia::bounding_mode::FREE && bool(domain))
  {
    v = ossia::apply_domain(domain, mode, std::move(v));
    if(!v.valid())
      return std::nullopt;
  }
  return v;
}

void copyValueToClipboard(const ossia::value& v)
{
  if(!v.valid())
    return;
  auto mime = new QMimeData;
  setValueMimeData(*mime, v);
  QApplication::clipboard()->setMimeData(mime);
}

std::optional<ossia::value> valueFromClipboard()
{
  return valueFromMimeData(QApplication::clipboard()->mimeData());
}
}
