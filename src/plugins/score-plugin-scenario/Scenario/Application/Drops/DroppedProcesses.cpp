#include "DroppedProcesses.hpp"

#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_vector.hpp>

#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QUrl>

#include <algorithm>

namespace Scenario
{
namespace
{
constexpr auto default_length = TimeVal::fromMsecs(10000.);

std::optional<TimeVal>
layerDuration(const rapidjson::Document& json, const score::DocumentContext& ctx)
{
  if(const auto proc = draggedFromHere(json, ctx))
    return proc->duration();
  if(json.IsObject() && json.HasMember("Duration") && json["Duration"].IsNumber())
    return TimeVal::fromMsecs(json["Duration"].GetDouble());
  return {};
}

//! False if the user cancelled.
bool addProcesses(
    std::vector<DroppedProcesses>& res, const QMimeData& mime, const QString& name,
    const score::DocumentContext& ctx, const Process::DropChooser& choose)
{
  const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();
  bool cancelled{};
  auto processes = handlers.getDrop(mime, ctx, choose, &cancelled);
  if(processes.empty())
    return !cancelled;
  DroppedProcesses d;
  d.duration = Process::ProcessDropHandlerList::getMaxDuration(processes);
  d.name = processes.front().creation.prettyName;
  if(d.name.isEmpty())
    d.name = name;
  d.processes = std::move(processes);
  res.push_back(std::move(d));
  return true;
}

//! Each file is a drop of its own here: what was answered for one of an
//! extension is kept for the next ones.
Process::DropChooser askedOnce(const Process::DropChooser& choose, const QList<QUrl>& urls)
{
  if(!choose)
    return {};
  return [&choose, &urls,
          answers = ossia::small_vector<
              std::pair<QString, const Process::ProcessDropHandler*>, 4>{}](
             const Process::DropQuestion& q) mutable
             -> const Process::ProcessDropHandler* {
    for(const auto& [extension, handler] : answers)
      if(extension == q.extension && ossia::contains(q.candidates, handler))
        return handler;
    auto all = q;
    all.files = std::ranges::count_if(urls, [&](const QUrl& url) {
      return QFileInfo{url.toLocalFile()}.suffix().toLower() == q.extension;
    });
    const auto handler = choose(all);
    if(handler)
      answers.emplace_back(q.extension, handler);
    return handler;
  };
}
}

std::vector<DroppedProcesses> droppedProcesses(
    const QMimeData& mime, const score::DocumentContext& ctx,
    const Process::DropChooser& choose)
{
  std::vector<DroppedProcesses> res;
  const auto& factories = ctx.app.interfaces<Process::ProcessFactoryList>();
  const auto addPreset = [&](std::shared_ptr<Process::Preset> preset) {
    if(preset)
      res.push_back({.name = preset->name, .preset = std::move(*preset)});
  };
  const auto addLayer = [&](const QByteArray& data) {
    auto json = std::make_shared<rapidjson::Document>(readJson(data));
    if(json->IsObject() && json->HasMember("Path") && json->HasMember("Cables"))
      res.push_back({.duration = layerDuration(*json, ctx), .layer = std::move(json)});
  };

  if(mime.hasFormat(score::mime::processpreset()))
    addPreset(
        Process::Preset::fromJson(factories, mime.data(score::mime::processpreset())));
  else if(mime.hasFormat(score::mime::layerdata()))
    addLayer(mime.data(score::mime::layerdata()));
  else if(const auto urls = mime.urls(); !urls.empty())
  {
    const auto once = askedOnce(choose, urls);
    for(const auto& url : urls)
    {
      const QFileInfo info{url.toLocalFile()};
      if(info.suffix() == QStringLiteral("scp"))
        addPreset(Process::Preset::fromFile(factories, info.filePath()));
      else if(info.suffix() == QStringLiteral("layer"))
      {
        if(QFile f{info.filePath()}; f.open(QIODevice::ReadOnly))
          addLayer(f.readAll());
      }
      else
      {
        QMimeData one;
        for(const auto& format : mime.formats())
          one.setData(format, mime.data(format));
        one.setUrls({url});
        const auto before = res.size();
        if(!addProcesses(res, one, info.completeBaseName(), ctx, once))
          return {};
        if(res.size() > before)
          res.back().file = info.filePath();
      }
    }
  }
  else
    addProcesses(res, mime, {}, ctx, choose);
  return res;
}

TimeVal DroppedProcesses::length() const noexcept
{
  return duration && *duration > TimeVal::zero() ? *duration : default_length;
}

TimeVal DroppedProcesses::clipLength() const noexcept
{
  auto res = length();
  for(const auto& p : processes)
    if(p.clipDuration)
      res = std::max(res, *p.clipDuration);
  return res;
}

bool canDropProcesses(const QMimeData& mime, const score::DocumentContext& ctx)
{
  if(mime.hasUrls() || mime.hasFormat(score::mime::processpreset())
     || mime.hasFormat(score::mime::layerdata())
     || mime.hasFormat(score::mime::processdata()))
    return true;
  const auto formats = mime.formats();
  for(const auto& handler : ctx.app.interfaces<Process::ProcessDropHandlerList>())
    for(const auto& type : handler.mimeTypes())
      if(formats.contains(type))
        return true;
  return false;
}
}
