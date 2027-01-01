#include "Preset.hpp"

#include <Process/ProcessList.hpp>

#include <score/serialization/JSONParseFlags.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/File.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDir>
#include <QFile>

namespace Process
{

std::shared_ptr<Preset>
Preset::fromJson(const ProcessFactoryList& procs, const QByteArray& obj) noexcept
{
  rapidjson::Document doc;
  Process::Preset p;
  doc.Parse<score::jsonParseFlags>(obj.data(), obj.size());
  if(doc.HasParseError())
    return {};

  if(!doc.IsObject())
    return {};

  if(!doc.GetObject().HasMember("Key")
     || !(doc.GetObject().HasMember("Preset") || doc.GetObject().HasMember("PresetData")))
    return {};

  JSONWriter wr{doc};
  const auto& k = wr.obj["Key"];
  p.key.key <<= k["Uuid"];
  p.key.effect = k["Effect"].toString();

  if(!procs.get(p.key.key))
    return {};

  if(auto raw = wr.obj.tryGet("PresetData"))
  {
    p.data = QByteArray::fromBase64(raw->toByteArray());
  }
  else
  {
    rapidjson::StringBuffer buf;
    JsonWriter writer(buf);
    wr.obj["Preset"].obj.Accept(writer);
    p.data = QByteArray(buf.GetString(), buf.GetSize());
  }
  p.name = wr.obj["Name"].toString();

  // Optional: old presets do not have a category
  if(doc.GetObject().HasMember("Category"))
    p.category = wr.obj["Category"].toString();
  if(doc.GetObject().HasMember("Description"))
    p.description = wr.obj["Description"].toString();
  if(const auto it = doc.FindMember("Files"); it != doc.MemberEnd() && it->value.IsArray())
    for(const auto& f : it->value.GetArray())
      if(f.IsString())
        p.files.push_back(JsonValue{f}.toString());

  return std::make_shared<Process::Preset>(std::move(p));
}

std::shared_ptr<Preset>
Preset::fromFile(const ProcessFactoryList& procs, const QString& file) noexcept
{
  QFile f{file};
  if(!f.open(QIODevice::ReadOnly))
    return {};

  auto p = fromJson(procs, score::mapAsByteArray(f));
  if(!p)
    return {};
  p->path = file;
  p->resolvePaths();
  return p;
}

void Preset::resolvePaths() noexcept
{
  // Those on another drive than the preset are saved as absolute paths
  ossia::remove_erase_if(files, [](const QString& f) { return !QDir::isAbsolutePath(f); });
  data = score::resolvePresetPaths(data, path, &files);
  // Absolute: compared with ProcessModel::effect
  if(auto file = score::resolvePresetPath(key.effect, path))
  {
    key.effect = *file;
    files.push_back(std::move(*file));
  }
}

void Preset::enterProject(const score::PathRoots& roots) noexcept
{
  if(!files.isEmpty())
    data = score::rewriteJsonStrings(
        data, [&](const QString& s, std::string_view) -> std::optional<QString> {
      if(!files.contains(s))
        return {};
      const QString path = score::relativizeFilePath(s, roots);
      return score::isProjectRelativePath(path) ? std::optional{path} : std::nullopt;
    });
  files.clear();
}

QByteArray Preset::toJson() const noexcept
{
  JSONReader ser;
  ser.readFrom(*this);
  return ser.toByteArray();
}

QByteArray Preset::toMimeData() const noexcept
{
  auto json = toJson();
  if(!files.isEmpty())
  {
    JSONReader ser;
    ser.stream.StartObject();
    ser.obj["Files"] = files;
    ser.stream.EndObject();
    json.chop(1);
    json += ',' + ser.toByteArray().mid(1);
  }
  return json;
}

}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamReader::read(const Process::Preset& p)
{
  m_stream << p.key.key << p.key.effect << p.data << p.name << p.category
           << p.description;
}

// We only load the members of the process here.
template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamWriter::write(Process::Preset& p)
{
  m_stream >> p.key.key >> p.key.effect >> p.data >> p.name >> p.category
      >> p.description;
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONReader::read(const Process::Preset& p)
{
  stream.StartObject();
  stream.Key("Key");
  stream.StartObject();
  stream.Key("Uuid");
  readFrom(p.key.key);
  stream.Key("Effect");
  readFrom(p.key.effect);
  stream.EndObject();

  obj["Name"] = p.name;
  if(!p.category.isEmpty())
    obj["Category"] = p.category;
  if(!p.description.isEmpty())
    obj["Description"] = p.description;

  {
    // TODO not very optimal...
    rapidjson::Document doc;
    doc.Parse<score::jsonParseFlags>(p.data.data(), p.data.size());

    if(!doc.HasParseError())
    {
      stream.Key("Preset");
      doc.Accept(stream);
    }
    else
    {
      // A process whose data is not JSON would otherwise be saved as null
      stream.Key("PresetData");
      readFrom(QString::fromLatin1(p.data.toBase64()));
    }
  }
  stream.EndObject();
}

// We only load the members of the process here.
template <>
SCORE_LIB_PROCESS_EXPORT void JSONWriter::write(Process::Preset& p)
{
  const auto& k = obj["Key"];
  p.key.key <<= k["Uuid"];
  p.key.effect = k["Effect"].toString();

  if(auto raw = obj.tryGet("PresetData"))
  {
    p.data = QByteArray::fromBase64(raw->toByteArray());
  }
  else
  {
    // TODO not very optimal...
    rapidjson::StringBuffer buf;
    JsonWriter writer(buf);
    obj["Preset"].obj.Accept(writer);
    p.data = QByteArray(buf.GetString(), buf.GetSize());
  }
  p.name = obj["Name"].toString();
  if(auto cat = obj.tryGet("Category"))
    p.category = cat->toString();
  if(auto desc = obj.tryGet("Description"))
    p.description = desc->toString();
}
