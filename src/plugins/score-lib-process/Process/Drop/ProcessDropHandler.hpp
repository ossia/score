#pragma once
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/TimeValue.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/tools/FilePath.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QByteArray>
#include <QMimeData>

#include <score_lib_process_export.h>

#include <functional>
#include <string>
#include <vector>

class QMenu;
namespace Process
{
class ProcessModel;

class SCORE_LIB_PROCESS_EXPORT ProcessDropHandler : public score::InterfaceBase
{
  SCORE_INTERFACE(ProcessDropHandler, "e0908e4a-9e88-4029-9a61-7658cc695152")
public:
  struct ProcessDrop
  {
    ProcessData creation;
    std::optional<TimeVal> duration;
    std::function<void(Process::ProcessModel&, score::Dispatcher&)> setup;
    //! In a clip, when it is not `duration`.
    std::optional<TimeVal> clipDuration;
    //! Once set up, the process loops if and only if what is dropped is a loop.
    bool knowsLoop{};
  };

  struct DroppedFile
  {
    score::FilePath filename;
    QByteArray data;
  };

  ProcessDropHandler();
  ~ProcessDropHandler() override;

  void getCustomDrops(
      std::vector<ProcessDrop>& drops, const QMimeData& mime,
      const score::DocumentContext& ctx) const noexcept;

  void getMimeDrops(
      std::vector<ProcessDrop>& drops, const QMimeData& mime, const QString& fmt,
      const score::DocumentContext& ctx) const noexcept;

  void getFileDrops(
      std::vector<ProcessDrop>& drops, const QMimeData& mime,
      const score::FilePath& path, const score::DocumentContext& ctx) const noexcept;

  virtual QSet<QString> mimeTypes() const noexcept;
  virtual QSet<QString> fileExtensions() const noexcept;

  //! Whether this handler makes something of `path`, one of its extensions.
  //! Asked of every handler of the extension before anyone chooses between
  //! them, so: no UI, no more I/O than the head of the file. By default, any
  //! file of the extension. A handler that tells its files apart by their
  //! content (shader families, pattern files) says no to the others.
  virtual bool accepts(const score::FilePath& path) const noexcept;

  //! The handlers this one takes the place of for a file that both accept: a
  //! video handler supersedes the sound handler for a video container, which
  //! brings its sound along. Not transitive through a handler that does not
  //! accept the file.
  virtual std::vector<ConcreteKey> supersedes() const noexcept;

  //! All it makes of a file is made by dropPath: when that makes nothing (the
  //! user cancelled its dialog, the file cannot be read), the drop is over.
  //! The file is not read for dropData, and no other handler of the drop asks
  //! again. By default a file goes to dropData then.
  virtual bool onlyDropsPaths() const noexcept;

  //! How many of the processes that it makes of `path` are each a track of it,
  //! as those of a MIDI file. 1 for what is a single thing.
  virtual int
  tracksIn(const score::FilePath& path, const score::DocumentContext& ctx) const noexcept;

  //! The kind of process made from a file: its name and icon are what the
  //! user chooses from when several handlers accept the file.
  virtual UuidKey<Process::ProcessModel> processKey() const noexcept;

protected:
  virtual void dropCustom(
      std::vector<ProcessDrop>& drops, const QMimeData& mime,
      const score::DocumentContext& ctx) const;

  virtual void dropPath(
      std::vector<ProcessDrop>& drops, const score::FilePath& path,
      const score::DocumentContext& ctx) const noexcept;

  virtual void dropData(
      std::vector<ProcessDrop>& drops, const DroppedFile& data,
      const score::DocumentContext& ctx) const noexcept;
};

//! Files of one extension that several handlers accept, after supersession
struct DropQuestion
{
  //! In lower case, without the dot
  QString extension;
  //! How many of the dropped files are of the extension
  int files{};
  //! Ordered by handler key; the menu orders them by name
  std::vector<const ProcessDropHandler*> candidates;
};

//! Which candidate makes the files of the question, or nullptr: the user
//! cancelled, and the whole drop does nothing.
using DropChooser = std::function<const ProcessDropHandler*(const DropQuestion&)>;

//! A menu at the mouse cursor listing the processes the files can become, by
//! their name and icon. Escape or a click away cancels.
SCORE_LIB_PROCESS_EXPORT DropChooser
dropChooserMenu(const score::DocumentContext& ctx);

//! The menu dropChooserMenu shows, not yet shown; the data of each action is
//! the index of its candidate in the question.
SCORE_LIB_PROCESS_EXPORT QMenu*
makeDropChooserMenu(const DropQuestion& q, const score::DocumentContext& ctx);

class SCORE_LIB_PROCESS_EXPORT ProcessDropHandlerList final
    : public score::InterfaceList<ProcessDropHandler>
{
public:
  ~ProcessDropHandlerList() override;

  //! Whether a handler takes files with this extension, without reading one
  bool supportsFileExtension(const QString& suffix) const;

  /**
   * @brief The processes a drop makes.
   *
   * Drops of a MIME type go to its handler. A file goes to the handlers of its
   * extension that accept it, less the ones another of them supersedes. When
   * several remain for the files of an extension, `choose` is asked once for
   * that extension, whatever the number of files; it cancelling cancels the
   * whole drop. Without `choose` (recordings, scripts, no GUI), every one of
   * them makes its processes, as before there was a choice.
   *
   * Each handler runs once, on its own files: a handler that reads the drop
   * as a whole sees only the URLs given to it. The processes come in the
   * order of the files.
   *
   * `cancelled`, when given, says whether an empty result is the user's
   * cancellation, or that of a handler that decided on its files
   * (onlyDropsPaths), which ends the drop, rather than files nobody takes.
   */
  std::vector<ProcessDropHandler::ProcessDrop> getDrop(
      const QMimeData& mime, const score::DocumentContext& ctx,
      const DropChooser& choose = {}, bool* cancelled = nullptr) const noexcept;

  //! Whether getDrop has something to ask for these data. Files are only
  //! looked at as candidates does.
  bool canDrop(const QMimeData& mime, const score::DocumentContext& ctx) const noexcept;

  //! The handlers that would be asked for `path`, after supersession,
  //! ordered by handler key. No I/O beyond the handlers' accepts().
  std::vector<const ProcessDropHandler*>
  candidates(const score::FilePath& path) const noexcept;

  static std::optional<TimeVal>
  getMaxDuration(const std::vector<ProcessDropHandler::ProcessDrop>&);

private:
  void initCaches() const;
  mutable ossia::hash_map<std::string, ProcessDropHandler*> m_perMimeTypes{};
  // Several handlers legitimately claim one extension -- four shader families
  // share ".fs" and tell each other apart by reading the file header -- so each
  // of them gets its turn and the ones the file does not belong to say nothing.
  mutable ossia::hash_map<std::string, std::vector<ProcessDropHandler*>>
      m_perFileExtension{};
  mutable std::size_t m_lastCacheSize{};
};
}
