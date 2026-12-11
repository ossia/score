#include <Process/Drop/FileChooserDrop.hpp>

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/FilePath.hpp>

#include <QDragEnterEvent>
#include <QFileInfo>
#include <QLineEdit>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>

namespace Process
{
FileChooserDrop::FileChooserDrop(const QString& filters)
{
  static const QRegularExpression pattern{QStringLiteral("\\*\\.([A-Za-z0-9]+)")};
  for(auto it = pattern.globalMatch(filters); it.hasNext();)
    m_extensions.push_back(it.next().captured(1).toLower());
}

bool FileChooserDrop::acceptsSuffix(const QString& suffix) const
{
  return m_extensions.isEmpty() || m_extensions.contains(suffix, Qt::CaseInsensitive);
}

QString FileChooserDrop::firstLocalFile(const QMimeData& mime) const
{
  for(const auto& url : mime.urls())
    if(const QString path = url.toLocalFile(); !path.isEmpty()
       && acceptsSuffix(QFileInfo{path}.suffix()))
      return path;
  return {};
}

bool FileChooserDrop::accepts(const QMimeData& mime) const
{
  if(const auto suffix = deferredFileDropSuffix(mime); !suffix.isEmpty())
    return acceptsSuffix(suffix);
  return !firstLocalFile(mime).isEmpty();
}

bool FileChooserDrop::drop(const QMimeData& mime, const QObject& target,
                           const score::DocumentContext& ctx, FileDropReady set) const
{
  if(const auto suffix = deferredFileDropSuffix(mime); !suffix.isEmpty())
  {
    return acceptsSuffix(suffix) && commitDeferredFileDrop(
        mime, target, ctx, [filter = *this, set = std::move(set)](const QMimeData& local) {
      if(auto path = filter.firstLocalFile(local); !path.isEmpty())
        set(std::move(path));
    });
  }
  if(auto path = firstLocalFile(mime); !path.isEmpty())
  {
    set(std::move(path));
    return true;
  }
  return false;
}

namespace
{
class FileChooserEdit final : public QLineEdit
{
public:
  FileChooserEdit(const FileChooserBase& inlet, const score::DocumentContext& ctx,
                  QWidget* parent)
      : QLineEdit{parent}, m_inlet{&inlet}, m_context{ctx}, m_filter{inlet.filters()}
  {
  }
private:
  void dragEnterEvent(QDragEnterEvent* e) override
  {
    if(m_filter.accepts(*e->mimeData()))
      e->acceptProposedAction();
    else if(!e->mimeData()->hasUrls())
      QLineEdit::dragEnterEvent(e);
  }
  void dragMoveEvent(QDragMoveEvent* e) override
  {
    if(m_filter.accepts(*e->mimeData()))
      e->acceptProposedAction();
    else if(!e->mimeData()->hasUrls())
      QLineEdit::dragMoveEvent(e);
  }
  void dropEvent(QDropEvent* e) override
  {
    if(m_inlet && m_filter.drop(*e->mimeData(), *this, m_context, [this](QString path) {
         if(m_inlet)
           CommandDispatcher<>{m_context.commandStack}.submit<SetControlValue>(
               *m_inlet, score::relativizeFilePath(path, m_context).toStdString());
       }))
      e->acceptProposedAction();
    else if(!e->mimeData()->hasUrls())
      QLineEdit::dropEvent(e);
  }
  QPointer<const FileChooserBase> m_inlet;
  const score::DocumentContext& m_context;
  FileChooserDrop m_filter;
};
}

QLineEdit* makeFileChooserEdit(
    const FileChooserBase& inlet, const score::DocumentContext& ctx, QWidget* parent)
{
  return new FileChooserEdit{inlet, ctx, parent};
}
}
