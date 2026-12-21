#pragma once
#include <Process/Drop/ProcessDropHandler.hpp>

#include <Library/LibraryInterface.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/ProcessesItemModel.hpp>

#include <QFile>
#include <QFileInfo>
#include <QTimer>

#include <Patternist/Commands/PatternProperties.hpp>
#include <Patternist/PatternFactory.hpp>
#include <Patternist/PatternModel.hpp>
#include <Patternist/PatternParsing.hpp>

namespace Patternist
{
class LibraryHandler final
    : public QObject
    , public Library::LibraryInterface
{
  SCORE_CONCRETE("81375b6a-2172-49e5-bbf9-0d2eecc30677")

  QSet<QString> acceptedFiles() const noexcept override { return {"pat"}; }

  Library::CategoryPaths categories;

  void setup(Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
      override
  {
    categories.init(
        Metadata<PrettyName_k, Patternist::ProcessModel>::get().toStdString(), ctx);
  }

  std::optional<Library::ProcessEntry> scanPath(std::string_view path) override
  {
    score::PathInfo file{path};
    Library::ProcessData pdata;
    pdata.prettyName
        = QString::fromUtf8(file.completeBaseName.data(), file.completeBaseName.size());
    pdata.key = Metadata<ConcreteKey_k, Patternist::ProcessModel>::get();
    pdata.customData
        = QString::fromUtf8(file.absoluteFilePath.data(), file.absoluteFilePath.size());

    return Library::ProcessEntry{pdata.key, categories(file), {std::move(pdata), {}}};
  }
};

class DropHandler final : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("6ba4246f-45cd-49f5-a103-8718ec52576b")

  // Pattern files are plain text: as when dropped on a pattern, a .txt that
  // reads as patterns is one.
  QSet<QString> fileExtensions() const noexcept override { return {"pat", "txt"}; }

  //! Whether the head of the file reads as patterns: a pattern file is a few
  //! lines; a text file that is something else is left to other handlers.
  bool accepts(const score::FilePath& path) const noexcept override
  {
    QFile f{path.absolute};
    if(!f.open(QIODevice::ReadOnly))
      return false;
    return !parsePatterns(f.read(64 * 1024)).empty();
  }

  UuidKey<Process::ProcessModel> processKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, Patternist::ProcessModel>::get();
  }

  void dropData(
      std::vector<ProcessDrop>& vec, const DroppedFile& data,
      const score::DocumentContext& ctx) const noexcept override
  {
    const auto& [filename, content] = data;

    auto pat = parsePatterns(content);
    if(!pat.empty())
    {
      Process::ProcessDropHandler::ProcessDrop p;
      p.creation.key = Metadata<ConcreteKey_k, Patternist::ProcessModel>::get();
      p.creation.prettyName = filename.basename;
      p.setup = [pat = std::move(pat)](
                    Process::ProcessModel& m, score::Dispatcher& disp) mutable {
        auto& proc = static_cast<Patternist::ProcessModel&>(m);
        disp.submit(new Patternist::UpdatePatterns{proc, std::move(pat)});
      };
      vec.push_back(std::move(p));
    }
  }
};

}
