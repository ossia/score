#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Drop/FileDrop.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/Process.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <QFileInfo>
#include <QMimeData>
#include <QPointer>
#include <QUrl>

#include <ctre.hpp>

#include <string_view>

namespace Process
{
QStringList fileFilterExtensions(const QString& filters)
{
  QStringList res;
  const QStringView view{filters};
  const std::u16string_view text{view.utf16(), std::size_t(view.size())};
  const auto toString = [](std::u16string_view v) {
    return QStringView{v.data(), qsizetype(v.size())}.toString();
  };
  if(filters.contains(QLatin1String("*.")))
  {
    for(const auto& m : ctre::search_all<"\\*\\.([A-Za-z0-9_]+)">(text))
      res.push_back(toString(m.template get<1>().to_view()).toLower());
  }
  else if(!filters.contains(QLatin1Char('(')) && !filters.contains(QLatin1Char('*')))
  {
    // avnd's extensions(): "wav flac", ".wav .flac" or "wav,flac"
    for(const auto& part : ctre::split<"[\\s,;]+">(text))
    {
      auto ext = part.to_view();
      if(ext.starts_with(u'.'))
        ext.remove_prefix(1);
      if(!ext.empty())
        res.push_back(toString(ext).toLower());
    }
  }
  res.removeDuplicates();
  return res;
}

bool fileInletAccepts(const FileChooserBase& inlet, const QString& path)
{
  return score::fileSuffixAccepted(fileFilterExtensions(inlet.filters()), path);
}

score::Command* setFileInletCommand(
    const FileChooserBase& inlet, const QString& path, const score::DocumentContext& ctx)
{
  ossia::value v{score::relativizeFilePath(path, ctx).toStdString()};
  if(inlet.makeCommand)
    return inlet.makeCommand(v);
  return new SetControlValue{inlet, std::move(v)};
}

void setAcceptedFiles(QObject& item, const FileChooserBase& inlet)
{
  item.setProperty("acceptedFileSuffixes", fileFilterExtensions(inlet.filters()));
}

FileDropOnProcessHandler::~FileDropOnProcessHandler() = default;
FileDropOnProcessHandlerList::~FileDropOnProcessHandlerList() = default;

const FileDropOnProcessHandler* FileDropOnProcessHandlerList::handlerFor(
    const ProcessModel& proc, const QString& path) const noexcept
{
  for(auto& h : *this)
    if(h.accepts(proc, path))
      return &h;
  return nullptr;
}

FileDropOnProcess FileDropOnProcess::resolve(
    const ProcessModel& proc, const QString& path, const score::ApplicationContext& app)
{
  FileDropOnProcess res;
  if(auto* h = app.interfaces<FileDropOnProcessHandlerList>().handlerFor(proc, path))
  {
    res.action = Handler;
    res.handler = h;
    return res;
  }

  for(auto* inlet : proc.inlets())
  {
    auto* file = qobject_cast<FileChooserBase*>(inlet);
    if(!file || !fileInletAccepts(*file, path))
      continue;
    if(res.inlet)
    {
      res.action = Ambiguous;
      res.inlet = nullptr;
      return res;
    }
    res.action = Inlet;
    res.inlet = file;
  }
  return res;
}

bool FileDropOnProcess::nodeAccepts(
    const ProcessModel& proc, const QMimeData& mime, const score::ApplicationContext& app)
{
  if(!isPlainFileDrag(mime) || mime.urls().size() != 1
     || mime.urls().front().toLocalFile().isEmpty())
    return true;
  const QString file = singleDroppedFile(mime);
  if(file.isEmpty())
    return false;
  switch(resolve(proc, file, app).action)
  {
    case Handler:
    case Inlet:
      return true;
    case Ambiguous:
      return false;
    case None:
    default:
      // A process made from the file replaces the node
      return app.interfaces<ProcessDropHandlerList>().supportsFileExtension(
          QFileInfo{file}.suffix());
  }
}

bool FileDropOnProcess::viewTakes(
    const ProcessModel& proc, const QMimeData& mime,
    const score::ApplicationContext& app)
{
  const QString file = singleDroppedFile(mime);
  if(file.isEmpty())
    return false;
  switch(resolve(proc, file, app).action)
  {
    case Handler:
    case Inlet:
      return true;
    default:
      return false;
  }
}

bool FileDropOnProcess::applyLater(
    const ProcessModel& proc, const QString& path, const score::DocumentContext& ctx,
    QObject* context) const
{
  if(action != Handler && action != Inlet)
    return false;
  QPointer<const ProcessModel> p = &proc;
  QPointer<FileChooserBase> in = inlet;
  QMetaObject::invokeMethod(context, [res = *this, p, in, path, &ctx] {
    if(!p || (res.inlet && !in))
      return;
    res.apply(*p, path, ctx);
  }, Qt::QueuedConnection);
  return true;
}

void FileDropOnProcess::apply(
    const ProcessModel& proc, const QString& path, const score::DocumentContext& ctx) const
{
  switch(action)
  {
    case Handler:
    {
      const QFileInfo f{path};
      handler->drop(
          proc,
          score::FilePath{
              .absolute = f.absoluteFilePath(),
              .relative = score::relativizeFilePath(f.absoluteFilePath(), ctx),
              .filename = f.fileName(),
              .basename = f.completeBaseName()},
          ctx);
      break;
    }
    case Inlet:
      if(auto* cmd = setFileInletCommand(*inlet, path, ctx))
        CommandDispatcher<>{ctx.commandStack}.submit(cmd);
      break;
    default:
      break;
  }
}
}
