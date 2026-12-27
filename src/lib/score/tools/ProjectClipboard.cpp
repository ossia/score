#include <score/tools/ProjectClipboard.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <QClipboard>
#include <QGuiApplication>

namespace score
{
static constexpr auto source_format = "application/x-score-copied-from";

void copyToClipboard(std::unique_ptr<QMimeData> data, const score::DocumentContext& ctx)
{
  if(const auto roots = pathRoots(ctx); !roots.documentFolder().isEmpty())
    data->setData(source_format, roots.documentFile.toUtf8());
  QGuiApplication::clipboard()->setMimeData(data.release());
}

CopiedObjects::CopiedObjects(const score::DocumentContext& ctx)
    : m_data{QGuiApplication::clipboard()->mimeData()}
{
  if(!m_data)
  {
    m_moved = std::make_unique<QMimeData>();
    m_data = m_moved.get();
    return;
  }
  if(!m_data->hasFormat(source_format))
    return;

  const auto to = pathRoots(ctx);
  const PathRoots from{
      .documentFile = QString::fromUtf8(m_data->data(source_format)),
      .library = to.library};
  if(from.documentFolder() == to.documentFolder())
    return;

  m_moved = std::make_unique<QMimeData>();
  for(const auto& format : m_data->formats())
    m_moved->setData(format, moveProjectPaths(m_data->data(format), from, to));
  m_data = m_moved.get();
}
}
