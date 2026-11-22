#pragma once
#include <Process/TimeValue.hpp>

#include <JS/Qml/QmlObjects.hpp>

#include <QColor>
#include <QImage>
#include <QJSValue>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTime>

#include <verdigris>
namespace JS
{
class SCORE_PLUGIN_JS_TEST_EXPORT JsUtils : public QObject
{
  W_OBJECT(JsUtils)
public:
  bool fileExists(QString path);
  W_SLOT(fileExists)
  bool isFile(QString path);
  W_SLOT(isFile)
  bool isDir(QString path);
  W_SLOT(isDir)
  bool canReadFile(QString path);
  W_SLOT(canReadFile)
  bool canWriteFile(QString path);
  W_SLOT(canWriteFile)

  QByteArray readFile(QString path);
  W_SLOT(readFile)
  //! Runs a .js file in the global scope of the calling engine, found the way
  //! readFile finds it, and returns what its last statement evaluates to.
  //! Its functions and `var`s are then globals.
  QJSValue include(QString path);
  W_SLOT(include)
  void writeFile(QString path, QByteArray content);
  W_SLOT(writeFile)
  // Creates a directory (and missing parents). Returns true if it exists afterwards.
  bool makeDir(QString path);
  W_SLOT(makeDir)
  // Deletes a file. True if it is gone afterwards, including when it was not
  // there to begin with. A directory is not removed: that returns false.
  bool removeFile(QString path);
  W_SLOT(removeFile)

  // Absolute paths of the files in a directory matching the given glob filters
  // (e.g. "*.scp" or "*.scp;*.json"; empty = all files). Empty if the directory
  // does not exist. <LIBRARY>:/<PROJECT>: paths are resolved like readFile.
  QStringList listFiles(QString path, QString filters);
  W_SLOT(listFiles)
  // Absolute paths of the immediate sub-directories of a directory.
  QStringList listDirectories(QString path);
  W_SLOT(listDirectories)

  void shell(QString cmd, QJSValue onFinish);
  W_SLOT(shell)

  // Native, asynchronous file dialogs, modal to the active editor / output
  // window (main-window fallback). Call on the GUI thread with a live JS engine.
  // onAccept receives the chosen path, or an empty string on cancellation;
  // owner destruction deletes the dialog without calling back. No nested event loop.
  void openFileDialog(QString title, QString filters, QString folder, QJSValue onAccept);
  W_SLOT(openFileDialog)
  void saveFileDialog(
      QString title, QString filters, QString folder, QString defaultName,
      QJSValue onAccept);
  W_SLOT(saveFileDialog)

  // Asynchronous RGBA picker, owned by the active editor or output window.
  // Acceptance returns #AARRGGBB; cancellation returns an empty string.
  void openColorDialog(QString title, QString initialColor, QJSValue onAccept);
  W_SLOT(openColorDialog)

  QString layoutTextLines(QString text, QString font, int pointSize, int maxWidth);
  W_SLOT(layoutTextLines)

  QString uuid();
  W_SLOT(uuid)

  QString urlToLocalFile(QString url);
  W_SLOT(urlToLocalFile)

  QVariantMap imageSize(QString path);
  W_SLOT(imageSize)

  // Read a captured image in physical pixels, returning straight RGBA.
  // Null images and out-of-bounds coordinates return transparent.
  QColor imagePixelColor(const QImage& image, int x, int y);
  W_SLOT(imagePixelColor)

  QString environmentVariable(QString name);
  W_SLOT(environmentVariable)

  QTime toTime(TimeVal v);
  W_SLOT(toTime)
  double toMilliseconds(TimeVal v);
  W_SLOT(toMilliseconds)
  //! Seconds, for the common case. Accepts anything that converts to a
  //! TimeVal, including the raw flicks that itv.date and proc.duration give.
  double toSeconds(TimeVal v);
  W_SLOT(toSeconds)
  bool isInfinite(TimeVal v);
  W_SLOT(isInfinite)

  TimeVal timevalFromMilliseconds(double ms);
  W_SLOT(timevalFromMilliseconds)

  QObject* settings(QString uid);
  W_INVOKABLE(settings);

  // In seconds
  double timestamp() const noexcept;
  W_INVOKABLE(timestamp)
};

class JsSystem : public QObject
{
  W_OBJECT(JsSystem)
public:
  bool isDeviceMDMEnrolled();
  W_SLOT(isDeviceMDMEnrolled)

  int availableCudaDevice();
  W_SLOT(availableCudaDevice)

  int availableCudaToolkitDylibs(int major, int minor);
  W_SLOT(availableCudaToolkitDylibs)
};

class JsLibrary : public QObject
{
  W_OBJECT(JsLibrary)
public:
  // On this machine
  QVariantList installedPackages();
  W_SLOT(installedPackages)

  // On the server
  void refreshAvailablePackages();
  W_SLOT(refreshAvailablePackages)

  QVariantList availablePackages();
  W_SLOT(availablePackages)

  // From the server to this machine
  void installPackage(const QString& uid);
  W_SLOT(installPackage)
};
}
