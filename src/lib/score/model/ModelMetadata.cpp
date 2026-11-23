// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "ModelMetadata.hpp"

#include <score/model/IdentifiedObject.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/network/base/name_validation.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::ModelMetadata)
namespace score
{
ModelMetadata::ModelMetadata()
{
  m_color = &score::Skin::Base1;
}

const QString& ModelMetadata::getName() const noexcept
{
  return m_scriptingName;
}

const QString& ModelMetadata::getComment() const noexcept
{
  return m_comment;
}

ColorRef ModelMetadata::getColor() const noexcept
{
  return m_color;
}

const QString& ModelMetadata::getLabel() const noexcept
{
  return m_label;
}

bool ModelMetadata::touchedName() const noexcept
{
  return m_touchedName;
}

std::optional<int> ModelMetadata::instanceNumber() const noexcept
{
  const auto dot = m_scriptingName.lastIndexOf(QLatin1Char('.'));
  if(dot < 0)
    return std::nullopt;
  bool ok{};
  const int n = QStringView{m_scriptingName}.sliced(dot + 1).toInt(&ok);
  return ok ? std::optional{n} : std::nullopt;
}

void ModelMetadata::setName(const QString& arg) noexcept
{
  if(m_scriptingName != arg)
    changeName(arg, true);
}

void ModelMetadata::restoreName(const QString& arg, bool touched) noexcept
{
  if(m_scriptingName != arg)
  {
    changeName(arg, touched);
  }
  else if(m_touchedName != touched)
  {
    m_touchedName = touched;
    NameChanged(m_scriptingName);
    metadataChanged();
  }
}

void ModelMetadata::changeName(const QString& arg, bool touched) noexcept
{
  if(parent() && parent()->parent())
  {
    // TODO use an object pool of some sorts instead
    static std::vector<QString> bros;
    const auto& cld = parent()->parent()->children();
    bros.reserve(cld.size());
    const QObjectList* cld2{};
    int cld2_N = 0;

    std::size_t cur_bros_idx = 0;
    std::size_t cur_bros_size = bros.size();

    for(auto c : cld)
    {
      if(auto bro = qobject_cast<IdentifiedObjectAbstract*>(c))
      {
        cld2 = &bro->children();
        cld2_N = cld2->size();
        for(int j = 0; j < cld2_N; j++)
        {
          if(auto m = qobject_cast<ModelMetadata*>((*cld2)[j]))
          {
            if(const QString& n = m->getName(); !n.isEmpty())
            {
              if(cur_bros_idx < cur_bros_size)
              {
                bros[cur_bros_idx] = n;
              }
              else
              {
                bros.push_back(std::move(n));
                cur_bros_size++;
              }
              cur_bros_idx++;
            }
            break;
          }
        }
      }
    }

    m_scriptingName = ossia::net::sanitize_name(arg, bros);

    for(std::size_t i = 0; i < cur_bros_idx; i++)
      bros[i].clear();
  }
  else
  {
    m_scriptingName = arg;
    ossia::net::sanitize_name(m_scriptingName);
  }

  m_touchedName = touched;
  NameChanged(m_scriptingName);
  metadataChanged();
}

void ModelMetadata::setComment(const QString& arg) noexcept
{
  if(m_comment == arg)
  {
    return;
  }

  m_comment = arg;
  CommentChanged(arg);
  metadataChanged();
}

void ModelMetadata::setColor(ColorRef arg) noexcept
{
  if(m_color == arg)
  {
    return;
  }

  m_color = arg;
  ColorChanged(arg);
  metadataChanged();
}

QString ModelMetadata::getColorName() const noexcept
{
  return m_color.name();
}

void ModelMetadata::setColorName(const QString& arg) noexcept
{
  // A name the skin does not know leaves the colour alone: clearing it would
  // give the object no brush at all, and every painter dereferences that.
  if(auto col = ColorRef::ColorFromString(arg))
    setColor(*col);
}

void ModelMetadata::setLabel(const QString& arg) noexcept
{
  if(m_label == arg)
  {
    return;
  }

  m_label = arg;
  LabelChanged(arg);
  metadataChanged();
}

bool sameTagValue(const QVariant& a, const QVariant& b)
{
  return QJsonValue::fromVariant(a) == QJsonValue::fromVariant(b);
}

const QVariantMap& ModelMetadata::getTags() const noexcept
{
  return m_tags;
}

void ModelMetadata::setTags(const QVariantMap& arg) noexcept
{
  if(sameTagValue(m_tags, arg))
    return;

  m_tags = arg;
  TagsChanged(m_tags);
  metadataChanged();
}
}

namespace
{
void writeJsonVariant(JSONReader& r, const QVariant& v)
{
  auto& s = r.stream;
  switch(v.typeId())
  {
    case QMetaType::UnknownType:
    case QMetaType::Nullptr:
      s.Null();
      break;
    case QMetaType::Bool:
      s.Bool(v.toBool());
      break;
    case QMetaType::Int:
    case QMetaType::Short:
    case QMetaType::Char:
    case QMetaType::SChar:
      s.Int(v.toInt());
      break;
    case QMetaType::LongLong:
    case QMetaType::Long:
      s.Int64(v.toLongLong());
      break;
    case QMetaType::UInt:
    case QMetaType::UShort:
    case QMetaType::UChar:
    case QMetaType::ULong:
    case QMetaType::ULongLong:
      s.Uint64(v.toULongLong());
      break;
    case QMetaType::Float:
    case QMetaType::Double:
      s.Double(v.toDouble());
      break;
    case QMetaType::QVariantMap: {
      s.StartObject();
      const auto m = v.toMap();
      for(auto it = m.cbegin(); it != m.cend(); ++it)
      {
        const auto k = it.key().toUtf8();
        s.Key(k.data(), k.size());
        writeJsonVariant(r, it.value());
      }
      s.EndObject();
      break;
    }
    case QMetaType::QVariantList:
    case QMetaType::QStringList: {
      s.StartArray();
      for(const auto& e : v.toList())
        writeJsonVariant(r, e);
      s.EndArray();
      break;
    }
    default: {
      const auto str = v.toString().toUtf8();
      s.String(str.data(), str.size());
      break;
    }
  }
}

QVariant readJsonVariant(const rapidjson::Value& v)
{
  switch(v.GetType())
  {
    case rapidjson::kNullType:
      return QVariant::fromValue(nullptr);
    case rapidjson::kFalseType:
      return false;
    case rapidjson::kTrueType:
      return true;
    case rapidjson::kStringType:
      return QString::fromUtf8(v.GetString(), v.GetStringLength());
    case rapidjson::kNumberType:
      if(v.IsInt())
        return v.GetInt();
      if(v.IsInt64())
        return qlonglong(v.GetInt64());
      return v.GetDouble();
    case rapidjson::kArrayType: {
      QVariantList l;
      for(const auto& e : v.GetArray())
        l.push_back(readJsonVariant(e));
      return l;
    }
    case rapidjson::kObjectType: {
      QVariantMap m;
      for(const auto& e : v.GetObject())
        m.insert(
            QString::fromUtf8(e.name.GetString(), e.name.GetStringLength()),
            readJsonVariant(e.value));
      return m;
    }
  }
  return {};
}
}

// MOVEME
template <>
SCORE_LIB_BASE_EXPORT void DataStreamReader::read(const score::ColorRef& md)
{
  m_stream << md.name();
}

template <>
SCORE_LIB_BASE_EXPORT void DataStreamWriter::write(score::ColorRef& md)
{
  QString col_name;
  m_stream >> col_name;

  auto col = score::ColorRef::ColorFromString(col_name);
  if(col)
    md = *col;
}

template <>
SCORE_LIB_BASE_EXPORT void DataStreamReader::read(const score::ModelMetadata& md)
{
  m_stream << md.m_scriptingName << md.m_comment << md.m_color << md.m_label
           << md.m_touchedName
           << QJsonDocument(QJsonObject::fromVariantMap(md.m_tags))
                  .toJson(QJsonDocument::Compact);

  insertDelimiter();
}

template <>
SCORE_LIB_BASE_EXPORT void DataStreamWriter::write(score::ModelMetadata& md)
{
  QByteArray tags;
  m_stream >> md.m_scriptingName >> md.m_comment >> md.m_color >> md.m_label
      >> md.m_touchedName >> tags;
  md.m_tags = QJsonDocument::fromJson(tags).object().toVariantMap();

  checkDelimiter();
}

template <>
SCORE_LIB_BASE_EXPORT void JSONReader::read(const score::ModelMetadata& md)
{
  stream.StartObject();
  obj[strings.ScriptingName] = md.m_scriptingName;
  obj[strings.Comment] = md.m_comment;
  obj[strings.Color] = md.m_color.name();
  obj[strings.Label] = md.m_label;
  obj[strings.Touched] = md.m_touchedName;
  if(!md.m_tags.isEmpty())
  {
    stream.Key("Tags");
    writeJsonVariant(*this, md.m_tags);
  }
  stream.EndObject();
}

template <>
SCORE_LIB_BASE_EXPORT void JSONWriter::write(score::ModelMetadata& md)
{
  md.m_scriptingName = obj[strings.ScriptingName].toString();
  md.m_comment = obj[strings.Comment].toString();

  const auto& color_val = obj[strings.Color];
  if(color_val.isString())
  {
    auto col_name = color_val.toString();
    auto col = score::ColorRef::ColorFromString(col_name);
    if(col)
      md.m_color = *col;
    else
      md.m_color = score::Skin::instance().fromString("Transparent1");
  }
  else
  {
    md.m_color = score::Skin::instance().fromString("Transparent1");
  }

  md.m_label = obj[strings.Label].toString();

  if(auto touched = obj.tryGet(strings.Touched))
    md.m_touchedName = touched->toBool();

  if(auto tags = obj.tryGet("Tags"); tags && tags->obj.IsObject())
    md.m_tags = readJsonVariant(tags->obj).toMap();
}
