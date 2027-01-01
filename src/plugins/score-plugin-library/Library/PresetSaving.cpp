#include "PresetSaving.hpp"

#include <Process/Process.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Library/LibrarySettings.hpp>
#include <Library/PresetFile.hpp>
#include <Library/PresetItemModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/File.hpp>
#include <score/tools/FilePath.hpp>
#include <score/widgets/MessageBox.hpp>
#include <score/widgets/Pixmap.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QMainWindow>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QTimer>

namespace Library
{
static constexpr auto copyFiles = "Copy";
static constexpr auto keepFiles = "Keep";

static Settings::Model& settings()
{
  return score::GUIAppContext().settings<Settings::Model>();
}

//! What its name gives, whether or not it is taken
static QString fileOf(const NewPreset& p)
{
  // Any text for a pad or a lane; and a file the library does not take for hidden
  auto name = p.preset.name;
  name.replace('/', '_').replace('\\', '_');
  if(name.startsWith('.'))
    name[0] = '_';
  return p.folder + "/" + score::sanitizeFileName(name) + ".scp";
}

static Process::PresetFilesElsewhere elsewhere(const NewPreset& p)
{
  return Process::presetFilesElsewhere(p.preset, fileOf(p), p.files, p.roots);
}

static Process::PresetFilesElsewhere elsewhere(const NewContent& c)
{
  Process::Preset content;
  content.data = c.json;
  return Process::presetFilesElsewhere(content, c.file, c.files, c.roots);
}

static bool canAsk()
{
#if defined(__EMSCRIPTEN__)
  // The answer cannot be waited for there: see score::question
  return false;
#else
  const auto mode = settings().getPresetFiles();
  return mode != QLatin1String(copyFiles) && mode != QLatin1String(keepFiles)
         && score::interactiveSession();
#endif
}

static Process::PresetFileMode modeWithoutAsking()
{
  return settings().getPresetFiles() == QLatin1String(copyFiles)
             ? Process::PresetFileMode::Copy
             : Process::PresetFileMode::Keep;
}

//! `preset`: rather than a snippet or a layer
static std::optional<Process::PresetFileMode> askAboutFiles(
    const QString& name, const Process::PresetFilesElsewhere& files, bool preset)
{
  const auto last = QStringLiteral("Library/LastPresetFiles");
  QSettings set;

  QMessageBox box{score::GUIAppContext().mainWindow};
  box.setIconPixmap(score::get_pixmap(QStringLiteral(":/icons/message_question.png")));
  box.setWindowTitle(
      preset ? QObject::tr("Files of this preset")
             : QObject::tr("Files of \"%1\"").arg(name));
  const bool one = files.count == 1;
  const auto size = QLocale{}.formattedDataSize(files.size);
  box.setText(
      one ? QObject::tr("\"%1\" uses a file that is not in the library (%2).")
                .arg(name, size)
          : QObject::tr("\"%1\" uses %2 files that are not in the library (%3).")
                .arg(name, QString::number(files.count), size));
  box.setInformativeText(
      preset ? QObject::tr(
                   "Copies go in a folder beside the preset. What is kept where it is "
                   "is only found as long as neither it nor the preset is moved.")
             : QObject::tr("Copies go in a folder beside it. What is kept where it is "
                           "is only found as long as it is not moved."));
  const auto copyText = [&] {
    if(preset)
      return one ? QObject::tr("Copy it with the preset")
                 : QObject::tr("Copy them with the preset");
    return one ? QObject::tr("Copy it") : QObject::tr("Copy them");
  };
  auto* copy = box.addButton(copyText(), QMessageBox::AcceptRole);
  copy->setObjectName(QStringLiteral("copyPresetFiles"));
  auto* keep = box.addButton(
      one ? QObject::tr("Keep it where it is") : QObject::tr("Keep them where they are"),
      QMessageBox::AcceptRole);
  keep->setObjectName(QStringLiteral("keepPresetFiles"));
  auto* cancel = box.addButton(QMessageBox::Cancel);
  auto* always = new QCheckBox{QObject::tr("Always do this")};
  always->setToolTip(QObject::tr("Can be changed in the settings, under Library."));
  box.setCheckBox(always);
  box.setDefaultButton(
      set.value(last).toString() == QLatin1String(keepFiles) ? keep : copy);
  box.setEscapeButton(cancel);
  box.exec();

  if(box.clickedButton() != copy && box.clickedButton() != keep)
    return {};
  const bool copied = box.clickedButton() == copy;
  const auto answer = QString::fromLatin1(copied ? copyFiles : keepFiles);
  set.setValue(last, answer);
  if(always->isChecked())
    settings().setPresetFiles(answer);
  return copied ? Process::PresetFileMode::Copy : Process::PresetFileMode::Keep;
}

bool asksAboutFiles(const NewPreset& p)
{
  return !p.files.empty() && canAsk() && elsewhere(p).count > 0;
}

std::optional<Process::Preset> saveNewPreset(const NewPreset& p)
{
  auto mode = modeWithoutAsking();
  if(!p.files.empty() && canAsk())
    if(const auto files = elsewhere(p); files.count > 0)
    {
      const auto answer = askAboutFiles(p.preset.name, files, true);
      if(!answer)
        return {};
      mode = *answer;
    }

  auto* const window = score::GUIAppContext().mainWindow;
  const auto title = QObject::tr("The preset is not saved");
  Process::PresetCopies copies;
  copies.createFolder(p.folder);
  // Once the question is answered: it may be taken since
  const QString wanted = fileOf(p);
  const QString file = score::addUniqueSuffix(wanted);
  QString error;
  auto stored = Process::storePresetFiles(
      p.preset, file, p.files, mode, p.roots, copies, error);
  if(!stored)
  {
    score::warning(window, title, error);
    return {};
  }

  auto& preset = *stored;
  preset.path = file;
  if(QFileInfo{wanted}.completeBaseName() == preset.name)
    preset.name = QFileInfo{file}.completeBaseName();
  if(!writePresetData(file, preset.toMimeData()))
  {
    score::warning(window, title, QObject::tr("Could not write %1").arg(file));
    return {};
  }
  copies.keep();

  // As it is read from its file: usable in another project
  preset.resolvePaths();
  return stored;
}

bool saveDroppedPreset(
    NewPreset preset, std::function<void(const Process::Preset&)> done)
{
  if(!asksAboutFiles(preset))
  {
    const auto saved = saveNewPreset(preset);
    if(saved)
      done(*saved);
    return saved.has_value();
  }

  QTimer::singleShot(0, qApp, [preset = std::move(preset), done = std::move(done)] {
    if(const auto saved = saveNewPreset(preset))
      done(*saved);
  });
  return true;
}

static bool asksAboutFiles(const NewContent& c)
{
  return !c.files.empty() && canAsk() && elsewhere(c).count > 0;
}

std::optional<QString> saveNewContent(const NewContent& c)
{
  auto mode = modeWithoutAsking();
  if(!c.files.empty() && canAsk())
    if(const auto files = elsewhere(c); files.count > 0)
    {
      const auto answer
          = askAboutFiles(QFileInfo{c.file}.completeBaseName(), files, false);
      if(!answer)
        return {};
      mode = *answer;
    }

  auto* const window = score::GUIAppContext().mainWindow;
  Process::PresetCopies copies;
  if(c.named)
    copies.createFolder(QFileInfo{c.file}.absolutePath());
  // Once the question is answered: it may be taken since
  const QString file = c.named ? c.file : score::addUniqueSuffix(c.file);
  const auto title = QObject::tr("\"%1\" is not saved").arg(QFileInfo{file}.fileName());
  QString error;
  const auto stored = Process::storeContentFiles(
      c.json, file, c.files, mode, c.roots, copies, error);
  if(!stored)
  {
    score::warning(window, title, error);
    return {};
  }
  if(!writePresetData(file, *stored))
  {
    score::warning(window, title, QObject::tr("Could not write %1").arg(file));
    return {};
  }
  copies.keep();
  return file;
}

bool saveDroppedContent(NewContent content)
{
  if(!QFileInfo{content.file}.dir().exists())
    return false;
  if(!asksAboutFiles(content))
    return saveNewContent(content).has_value();
  QTimer::singleShot(
      0, qApp, [content = std::move(content)] { saveNewContent(content); });
  return true;
}

QByteArray newPresetData(const Process::ProcessModel& proc)
{
  JSONReader r;
  r.stream.StartObject();
  r.obj["Path"] = score::IDocument::path(proc);
  r.stream.EndObject();
  return r.toByteArray();
}

const Process::ProcessModel* draggedProcess(const QMimeData& mime)
{
  auto data = mime.data(score::mime::layerdata());
  if(data.isEmpty())
    data = mime.data(PresetItemModel::newPresetMime);
  if(data.isEmpty())
    return nullptr;
  const rapidjson::Document json = readJson(data);
  if(!json.IsObject() || !json.HasMember("Path"))
    return nullptr;
  auto* const doc = score::GUIAppContext().docManager.currentDocument();
  if(!doc)
    return nullptr;
  return JsonValue{json}["Path"].to<Path<Process::ProcessModel>>().try_find(
      doc->context());
}
}
