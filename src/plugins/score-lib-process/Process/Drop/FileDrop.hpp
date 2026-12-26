#pragma once
#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/tools/FileDrag.hpp>
#include <score/tools/FilePath.hpp>

#include <QStringList>

#include <score_lib_process_export.h>

class QMimeData;
class QObject;
namespace score
{
class Command;
struct ApplicationContext;
struct DocumentContext;
}

namespace Process
{
class ProcessModel;
struct FileChooserBase;

//! The extensions a file dialog filter names, in lower case:
//! "Sound files (*.wav *.flac)" and "wav flac" both give {wav, flac}.
//! Empty when it names none, i.e. any file.
SCORE_LIB_PROCESS_EXPORT QStringList fileFilterExtensions(const QString& filters);

// The same test as the file controls' widgets
using score::isPlainFileDrag;
using score::singleDroppedFile;

SCORE_LIB_PROCESS_EXPORT bool fileInletAccepts(const FileChooserBase&, const QString& path);

//! What choosing `path` in the control does, path relativized as the file
//! dialog does: the process's own command if it has one, else a
//! SetControlValue.
SCORE_LIB_PROCESS_EXPORT score::Command* setFileInletCommand(
    const FileChooserBase&, const QString& path, const score::DocumentContext&);

//! Makes `item`, the widget of a file control, refuse the files the control
//! does not take: it gets the "acceptedFileSuffixes" property, which
//! score::QGraphicsTextButton and score::QGraphicsWaveformButton read when a
//! drag passes over them.
SCORE_LIB_PROCESS_EXPORT void setAcceptedFiles(QObject& item, const FileChooserBase&);

/**
 * @brief A file dropped on a process that has its own notion of the file it
 * reads, rather than a file control: a Dataset's source, a video's path.
 *
 * Without one, a file dropped on a node goes in its only file control that
 * takes it.
 */
class SCORE_LIB_PROCESS_EXPORT FileDropOnProcessHandler : public score::InterfaceBase
{
  SCORE_INTERFACE(FileDropOnProcessHandler, "0663cf70-d915-4066-acf9-c12650c3280e")
public:
  ~FileDropOnProcessHandler() override;

  //! Whether `path` would go in `proc`. Called while a drag moves: no I/O.
  virtual bool accepts(const ProcessModel& proc, const QString& path) const noexcept = 0;

  //! Puts the file in `proc`, in one undo step. May ask the user, as a drop
  //! on the timeline does, and then do nothing.
  virtual void drop(
      const ProcessModel& proc, const score::FilePath& path,
      const score::DocumentContext& ctx) const = 0;
};

class SCORE_LIB_PROCESS_EXPORT FileDropOnProcessHandlerList final
    : public score::InterfaceList<FileDropOnProcessHandler>
{
public:
  ~FileDropOnProcessHandlerList() override;

  const FileDropOnProcessHandler*
  handlerFor(const ProcessModel& proc, const QString& path) const noexcept;
};

//! What a file dropped on a node, away from its ports, does to its process
struct SCORE_LIB_PROCESS_EXPORT FileDropOnProcess
{
  enum Action
  {
    //! Nothing in the process takes it: the node may be replaced by a
    //! process made from the file, as before
    None,
    //! The process takes it itself
    Handler,
    //! Its only file control that takes the file
    Inlet,
    //! Several file controls take it: which one is the user's to say, by
    //! dropping on it
    Ambiguous
  } action{None};
  const FileDropOnProcessHandler* handler{};
  FileChooserBase* inlet{};

  static FileDropOnProcess
  resolve(const ProcessModel& proc, const QString& path, const score::ApplicationContext&);

  //! Whether a drag over the node of `proc`, away from its ports, would do
  //! anything. Only a single local file is judged here; anything else is left
  //! to the drop, as before.
  static bool
  nodeAccepts(const ProcessModel& proc, const QMimeData& mime, const score::ApplicationContext&);

  //! Whether a drag over a view of `proc` that is not its node, as its layer
  //! on the timeline, goes in it: a single local file that the process takes
  //! itself or in its only file control that takes it. Anything else is left
  //! to what is under the view.
  static bool viewTakes(
      const ProcessModel& proc, const QMimeData& mime, const score::ApplicationContext&);

  //! Puts the file in the process, in one undo step
  void apply(
      const ProcessModel& proc, const QString& path, const score::DocumentContext&) const;

  //! apply, once the drop event that brought the file has returned: the
  //! handler may ask the user, and the command may change the ports and views
  //! of the process, the one dropped on among them. Nothing if `context` is
  //! gone by then, or the process or its control. Whether there is something
  //! to do.
  bool applyLater(
      const ProcessModel& proc, const QString& path, const score::DocumentContext&,
      QObject* context) const;
};
}
