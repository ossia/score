#include "DropHandler.hpp"

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/FilePath.hpp>

#include <QApplication>
#include <QDebug>
#include <QFileInfo>
#include <QMessageBox>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/ImportDialog.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Settings/Model.hpp>

namespace Dataset
{
namespace
{
bool hasGui()
{
  return qobject_cast<QApplication*>(qApp) != nullptr;
}
}

QSet<QString> DropHandler::fileExtensions() const noexcept
{
  QSet<QString> ext;
  for(const auto& r : score::AppContext().interfaces<ReaderList>())
    ext.unite(r.extensions());
  return ext;
}

void DropHandler::dropPath(
    std::vector<ProcessDrop>& vec, const score::FilePath& filename,
    const score::DocumentContext& ctx) const noexcept
{
  const QString& file = filename.absolute;
  const auto& readers = ctx.app.interfaces<ReaderList>();
  const Reader* reader = readers.forPath(file);
  if(!reader)
    return;

  QString error;
  auto probe = reader->probe(file, error);
  if(!probe)
  {
    qWarning() << "Dataset:" << error;
    if(hasGui())
      QMessageBox::warning(
          nullptr, QObject::tr("Import"),
          QObject::tr("Could not import %1.\n\n%2")
              .arg(QFileInfo{file}.fileName(), error));
    return;
  }

  auto& settings = ctx.app.settings<Settings::Model>();
  Recipe recipe = probe->suggested;
  bool embed = settings.embedOnDrop();

  // Which sheet or dataset of the file is a choice only the user can make
  const bool ask = settings.getShowImportDialog()
                   || (recipe.timeColumn >= 0 && probe->timeUnitAmbiguous)
                   || probe->headerAmbiguous || probe->parts.size() > 1;
  if(ask && hasGui())
  {
    ImportDialog dialog{*reader, file, std::move(*probe), embed};
    if(dialog.exec() != QDialog::Accepted)
      return;
    recipe = dialog.recipe();
    embed = dialog.embed();
    if(dialog.rememberStorage())
      settings.setDropStorage(
          embed ? Settings::DropStorages{}.embed : Settings::DropStorages{}.reference);
  }

  ProcessDrop drop;
  drop.creation.key = Metadata<ConcreteKey_k, ProcessModel>::get();
  drop.creation.prettyName = filename.basename;
  // Real times: the box lasts as long as the data. Rows at a rate have no
  // duration of their own.
  if(auto span = reader->timeSpan(file, recipe); span && *span > 0)
    drop.duration = TimeVal::fromMsecs(double(*span) / 1e6);

  drop.setup = [source = score::relativizeFilePath(file, ctx), recipe,
                embed](Process::ProcessModel& p, score::Dispatcher& disp) {
    auto& proc = static_cast<ProcessModel&>(p);
    // The recipe first: the source starts the read, with it
    disp.submit(new SetRecipe{proc, recipe});
    disp.submit(new SetSource{proc, source});
    // Keeps the read in flight: the table it gives is the one embedded
    if(embed)
      disp.submit(new SetStorage{proc, StorageMode::Embedded});
  };
  vec.push_back(std::move(drop));
}
}
