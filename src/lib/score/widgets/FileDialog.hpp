#pragma once
#include <score/document/DocumentContext.hpp>
#include <score/tools/Environment.hpp>
#include <score/tools/File.hpp>

#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QString>
#include <QStringList>

#include <score_lib_base_export.h>

#include <utility>

class QWidget;

namespace score
{
//! True while a file or folder dialog is up. One flag for the whole process:
//! these dialogs are modal and only one should ever be on screen.
inline bool& pickerInFlight() noexcept
{
  static bool b = false;
  return b;
}

/**
 * @brief Ask the user for files to bring into the document.
 *
 * Callback-shaped rather than returning a path, because not every platform can
 * answer immediately: the browser has no synchronous dialog and no filesystem
 * to name, so the bytes arrive later and have to be written somewhere the rest
 * of score can open by path. Callers that returned a path directly did not work
 * there at all.
 *
 * `onPicked(const QString& path)` is called once per chosen file, with a path
 * that can be opened. It is not called if the user cancels.
 *
 * `startDir` is where the picker opens; see score::pickerStartFolder. It has no
 * meaning on a platform with no filesystem to point at, and is ignored there.
 */
template <typename F>
void openFileToImport(
    const score::DocumentContext& ctx, const QString& filters, const QString& startDir,
    F onPicked,
    QWidget* parent = nullptr)
{
  // One picker at a time, process-wide.
  //
  // getOpenFileName runs a nested event loop, and that loop keeps delivering
  // clicks to the widget underneath the dialog: clicking a file control a
  // second time while its dialog was up opened another one the instant the
  // first closed. The wasm branch is asynchronous rather than nested, and has
  // the same problem for the same reason, so the flag is cleared from its
  // callback instead of on the way out.
  //
  // The flag lives outside this template on purpose. A static inside it would
  // be one flag per callable type, so only a repeat click on the SAME control
  // would be caught, and two different controls could still stack dialogs.
  if(pickerInFlight())
    return;
  pickerInFlight() = true;

#if defined(__EMSCRIPTEN__)
  QFileDialog::getOpenFileContent(
      filters,
      [&ctx, onPicked = std::move(onPicked)](
          const QString& name, const QByteArray& data) mutable {
    pickerInFlight() = false;
    if(name.isEmpty() || data.isEmpty())
      return;
    if(QString imported = score::importFile(name, data, ctx.environment());
       !imported.isEmpty())
      onPicked(imported);
  });
#else
  const QString fn
      = QFileDialog::getOpenFileName(
          parent, QObject::tr("Open File"), startDir, filters);
  pickerInFlight() = false;
  // A path chosen here names nothing on the machine running the score, so when
  // that is not this one the bytes go with it.
  if(QString imported = score::importPickedFile(fn, ctx.environment());
     !imported.isEmpty())
    onPicked(imported);
#endif
}

/**
 * @brief The same, for a set of files.
 *
 * On the browser the picker yields one file per call, so `onPicked` is invoked
 * as each arrives rather than once with the whole list.
 */
template <typename F>
void openFilesToImport(
    const score::DocumentContext& ctx, const QString& title, const QString& filters,
    const QString& startDir, F onPicked, QWidget* parent = nullptr)
{
#if defined(__EMSCRIPTEN__)
  openFileToImport(ctx, filters, startDir, std::move(onPicked), parent);
#else
  if(pickerInFlight())
    return;
  pickerInFlight() = true;
  const QStringList files
      = QFileDialog::getOpenFileNames(parent, title, startDir, filters);
  pickerInFlight() = false;
  for(const auto& fn : files)
  {
    if(QString imported = score::importPickedFile(fn, ctx.environment());
       !imported.isEmpty())
      onPicked(imported);
  }
#endif
}

/**
 * @brief Ask the user for a directory on this machine.
 *
 * Unlike the file pickers this has no meaning where there is no filesystem to
 * point at, so it reports that rather than quietly behaving as a cancellation.
 * Returns false when no directory could be asked for or the user cancelled.
 */
SCORE_LIB_BASE_EXPORT bool selectExistingDirectory(
    QWidget* parent, const QString& title, const QString& startDir, QString& out);
}
