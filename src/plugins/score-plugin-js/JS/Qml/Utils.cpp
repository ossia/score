
#include <JS/Qml/Utils.hpp>
#include <JS/Qml/ParseDuration.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>
#include <score/tools/Cuda.hpp>
#include <score/tools/File.hpp>
#include <score/tools/MDMEnrollmentDetection.hpp>
#include <score/tools/ThreadPool.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QColorDialog>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFontMetrics>
#include <QImageReader>
#include <QJSEngine>
#include <QMainWindow>
#include <QProcess>
#include <QTemporaryFile>
#include <QUrl>
#include <QWindow>
#if __has_include(<PackageManager/Model.hpp>)
#include <PackageManager/Model.hpp>
#endif
#include <rnd/random.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(JS::JsUtils)
W_OBJECT_IMPL(JS::JsSystem)
W_OBJECT_IMPL(JS::JsLibrary)
namespace JS
{

QObject* JsUtils::settings(QString key)
{
  auto uuid = key.toLatin1();
  if(uuid.length() != 36)
    return nullptr;
  auto uid = score::uuids::string_generator::compute(uuid.begin(), uuid.end());
  if(uid.is_nil())
    return nullptr;
  auto k = UuidKey<score::SettingsDelegateFactory>{uid};
  for(auto& s : score::GUIAppContext().allSettings())
  {
    if(s->concreteKey() == k)
      return s.get();
  }
  return nullptr;
}

bool JsUtils::fileExists(QString path)
{
  return QFileInfo::exists(path);
}
bool JsUtils::isFile(QString path)
{
  return QFileInfo(path).isFile();
}
bool JsUtils::isDir(QString path)
{
  return QFileInfo(path).isDir();
}
bool JsUtils::canReadFile(QString path)
{
  return QFile(path).open(QIODevice::ReadOnly);
}
bool JsUtils::canWriteFile(QString path)
{
  return QFile(path).open(QIODevice::ReadOnly);
}

QJSValue JsUtils::include(QString path)
{
  auto engine = qjsEngine(this);
  if(!engine)
    return {};
  const auto source = readFile(path);
  if(source.isNull())
  {
    engine->throwError(
        QJSValue::URIError, QStringLiteral("Util.include: cannot read %1").arg(path));
    return {};
  }
  auto res = engine->evaluate(QString::fromUtf8(source), path);
  if(res.isError())
    engine->throwError(res);
  return res;
}

QByteArray JsUtils::readFile(QString path)
{
  const QString requested = path;
  if(auto doc = score::AppContext().currentDocument())
    path = score::locateFilePath(path, *doc);
  else
    path = score::locateFilePath(path);

  QFile f(path);
  if(f.open(QIODevice::ReadOnly))
    return f.readAll();

  // An empty return is otherwise indistinguishable from an empty file, and a
  // script doing eval(readFile(...)) on a path that does not resolve simply
  // does nothing and reports success. Say which path was tried, resolved and
  // unresolved: the two differ exactly when a <LIBRARY>:/<PROJECT>: prefix is
  // pointing somewhere unexpected.
  if(requested == path)
    qWarning().noquote() << "Score.readFile: cannot read" << path;
  else
    qWarning().noquote() << "Score.readFile: cannot read" << requested << "->" << path;
  return {};
}

void JsUtils::writeFile(QString path, QByteArray content)
{
  if(auto doc = score::AppContext().currentDocument())
    path = score::locateFilePath(path, *doc);

  QFile f(path);
  if(f.open(QIODevice::WriteOnly))
    f.write(content);
}

bool JsUtils::makeDir(QString path)
{
  if(auto doc = score::AppContext().currentDocument())
    path = score::locateFilePath(path, *doc);
  return QDir{}.mkpath(path);
}

bool JsUtils::removeFile(QString path)
{
  if(auto doc = score::AppContext().currentDocument())
    path = score::locateFilePath(path, *doc);

  // exists() and isFile() follow links: a broken symlink does not "exist" but
  // is still there to unlink, and a link to a folder is not a folder to refuse.
  const QFileInfo fi{path};
  if(fi.isSymLink())
    return QFile::remove(path);
  if(!fi.exists())
    return true;
  if(fi.isDir())
    return false;
  return QFile::remove(path);
}

QStringList JsUtils::listFiles(QString path, QString filters)
{
  if(auto doc = score::AppContext().currentDocument())
    path = score::locateFilePath(path, *doc);

  QDir dir(path);
  if(!dir.exists())
    return {};

  QStringList nameFilters;
  if(!filters.isEmpty())
    nameFilters = filters.split(';', Qt::SkipEmptyParts);

  QStringList res;
  const auto entries = dir.entryInfoList(nameFilters, QDir::Files, QDir::Name);
  res.reserve(entries.size());
  for(const auto& fi : entries)
    res.push_back(fi.absoluteFilePath());
  return res;
}

QStringList JsUtils::listDirectories(QString path)
{
  if(auto doc = score::AppContext().currentDocument())
    path = score::locateFilePath(path, *doc);

  QDir dir(path);
  if(!dir.exists())
    return {};

  QStringList res;
  const auto entries
      = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  res.reserve(entries.size());
  for(const auto& fi : entries)
    res.push_back(fi.absoluteFilePath());
  return res;
}

void JsUtils::shell(QString cmd, QJSValue onFinish)
{
#if QT_CONFIG(process)
  const QString sh = "bash";

  QString filename;

  {
    QTemporaryFile f;
    f.setAutoRemove(false);
    if(!f.open())
      return;
    filename = f.fileName();
    f.setPermissions(
        QFileDevice::WriteOwner | QFileDevice::ReadOwner | QFileDevice::ExeOwner);
    f.write(cmd.toUtf8());
    f.close();
  }

  auto& tp = score::TaskPool::instance();
  tp.post([onFinish = std::make_shared<QJSValue>(onFinish), filename, sh] {
    QList<QByteArray> strs;
    int code{};

    QProcess p;
    p.setProgram(sh);
    p.setArguments({"-c", filename});
    p.start();
    p.waitForStarted();
    p.waitForFinished();
    code = p.exitCode();
    strs.push_back(p.readAllStandardOutput());
    strs.push_back(p.readAllStandardError());

    QMetaObject::invokeMethod(qApp, [=] {
      QFile::remove(filename);

      if(onFinish->isCallable())
        onFinish->call(
            QJSValueList() << code << QString::fromUtf8(strs[0])
                           << QString::fromUtf8(strs[1]));
    });
  });
  //Util.shell("echo toto", (code, stdout, stderr) => { console.log(code, stdout, stderr); })
#endif
}

// Capture ownership before constructing a dialog: a focused Quick window may
// be a native child of an embedded or detached QWidget editor, or a standalone
// output window with no QWidget at all.
struct DialogOwner
{
  QWidget* widget{};
  QWindow* window{};
};

static DialogOwner activeDialogOwner()
{
  auto* window = QGuiApplication::focusWindow();
  while(window)
  {
    if(auto* parent = window->parent())
      window = parent;
    else if(
        (window->type() == Qt::Popup || window->type() == Qt::ToolTip)
        && window->transientParent())
      window = window->transientParent();
    else
      break;
  }
  if(window)
    return {QWidget::find(window->winId()), window};

  auto* widget = QApplication::activeWindow();
  if(!widget)
    widget = score::GUIAppContext().mainWindow;
  return {widget, nullptr};
}

static void showDialog(QDialog* dialog, DialogOwner owner)
{
  if(!owner.widget && owner.window)
  {
    // Do not give a standalone QWindow's dialog a main-window QWidget parent:
    // Qt's native dialog helper prefers that over the explicit transient parent.
    dialog->winId();
    dialog->windowHandle()->setTransientParent(owner.window);
    // Transient parenting controls stacking, not QObject lifetime. Like widget
    // parent destruction, owner teardown deletes without invoking the callback.
    QObject::connect(owner.window, &QObject::destroyed, dialog, &QObject::deleteLater);
  }
  dialog->setWindowModality(
      owner.widget || owner.window ? Qt::WindowModal : Qt::ApplicationModal);
  // show() preserves explicit modality; open() forces WindowModal even if no
  // owner exists. Neither show() nor the finished callback nests an event loop.
  dialog->show();
}

// Async native dialogs delete themselves on close. Acceptance and cancellation
// invoke the callback (empty string on cancel); destruction alone does not.
// Invocation, owner capture and callbacks run on the GUI thread, and the JS
// engine must remain alive until the dialog finishes or is destroyed.
static void runFileDialog(
    QFileDialog* dialog, DialogOwner owner, std::shared_ptr<QJSValue> onAccept)
{
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  QObject::connect(
      dialog, &QFileDialog::finished, dialog, [dialog, onAccept](int result) {
    QString path;
    if(result == QDialog::Accepted)
    {
      const auto files = dialog->selectedFiles();
      if(!files.isEmpty())
        path = files.front();
    }
    if(onAccept->isCallable())
      onAccept->call(QJSValueList{} << path);
  });
  showDialog(dialog, owner);
}

QColor JsUtils::imagePixelColor(const QImage& image, int x, int y)
{
  if(!image.valid(x, y))
    return Qt::transparent;
  return image.pixelColor(x, y);
}

void JsUtils::openFileDialog(
    QString title, QString filters, QString folder, QJSValue onAccept)
{
  const auto owner = activeDialogOwner();
  auto* dialog = new QFileDialog(owner.widget, title, folder, filters);
  dialog->setAcceptMode(QFileDialog::AcceptOpen);
  dialog->setFileMode(QFileDialog::ExistingFile);
  runFileDialog(dialog, owner, std::make_shared<QJSValue>(std::move(onAccept)));
}

void JsUtils::saveFileDialog(
    QString title, QString filters, QString folder, QString defaultName,
    QJSValue onAccept)
{
  const auto owner = activeDialogOwner();
  auto* dialog = new QFileDialog(owner.widget, title, folder, filters);
  dialog->setAcceptMode(QFileDialog::AcceptSave);
  dialog->setFileMode(QFileDialog::AnyFile);
  if(!defaultName.isEmpty())
    dialog->selectFile(defaultName);
  runFileDialog(dialog, owner, std::make_shared<QJSValue>(std::move(onAccept)));
}

void JsUtils::openColorDialog(
    QString title, QString initialColor, QJSValue onAccept)
{
  const auto owner = activeDialogOwner();
  auto* dialog = new QColorDialog(QColor{initialColor}, owner.widget);
  dialog->setWindowTitle(title);
  dialog->setOption(QColorDialog::ShowAlphaChannel);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  QObject::connect(
      dialog, &QColorDialog::finished, dialog,
      [dialog, callback = std::move(onAccept)](int result) mutable {
        if(callback.isCallable())
          callback.call({result == QDialog::Accepted
                             ? dialog->selectedColor().name(QColor::HexArgb)
                             : QString{}});
      });
  showDialog(dialog, owner);
}

QString JsUtils::layoutTextLines(QString text, QString font, int pointSize, int maxWidth)
{
  if(text.isEmpty())
    return text;
  if(ossia::all_of(text, [](const QChar& c) { return c.isLetterOrNumber(); }))
    return text;
  if(pointSize <= 0)
    return text;
  if(maxWidth <= 0)
    maxWidth = 0;

  QString cur = text;
  QFontMetrics m{QFont(font, pointSize)};

  if(m.boundingRect(cur).width() < maxWidth)
    return cur;

  int last_inserted_linebreak = 0;
  while(true)
  {
    // Go to the last line break
    int start_search_index = last_inserted_linebreak;
    int last_line_break = cur.lastIndexOf('\n', last_inserted_linebreak);
    if(last_line_break != -1)
    {
      start_search_index = last_line_break + 1;
      if(start_search_index >= (cur.size() - 1))
        break;
    }

    int min_index_for_break = start_search_index;
    int last_breakable_char = -1;
    bool broken = false;
    // Try to find the most characters that fit in maxWidth
    for(int j = start_search_index; j < cur.size(); j++)
    {
      if(!cur[j].isLetterOrNumber())
        last_breakable_char = j;

      QString line = cur.mid(start_search_index, j - start_search_index);
      if(m.boundingRect(line).width() < maxWidth)
      {
        min_index_for_break++;
      }
      else
      {
        // We have to break.
        if(last_breakable_char == -1)
        {
          break; // Go to the "No more characters to break" loop
        }
        else
        {
          cur.insert(last_breakable_char + 1, '\n');
          last_inserted_linebreak = last_breakable_char + 1;
          broken = true;
          break;
        }
      }
    }
    if(broken)
      continue;

    // We're actually good
    if(m.boundingRect(cur.mid(start_search_index)).width() < maxWidth)
      break;

    // No more characters to break, we continue until the next one
    if(last_breakable_char == -1)
    {
      for(int j = min_index_for_break; j < cur.size(); j++)
      {
        if(!cur[j].isLetterOrNumber())
        {
          // Insert a break after it
          cur.insert(j + 1, '\n');
          last_inserted_linebreak = j + 1;
          broken = true;
          break;
        }
      }
      if(broken)
        continue;

      // No more characters to break at all, end there
      break;
    }

    // To make sure that we eventually terminate:
    last_inserted_linebreak++;
    if(last_inserted_linebreak >= cur.size() - 1)
      break;
  }

  return cur;
}

QString JsUtils::uuid()
{
  static std::random_device rd;
  static thread_local rnd::pcg gen{rd};

  union {
    uint8_t data[16];
    uint32_t rand[4];
  } uid;
  for(int i = 0; i < 4; i++)
    uid.rand[i] = gen();

  score::uuids::uuid u{uid.data};
  return score::uuids::toByteArray(u);
}

QString JsUtils::urlToLocalFile(QString url)
{
  return QUrl(url).toLocalFile();
}

QVariantMap JsUtils::imageSize(QString path)
{
  QImageReader reader(path);
  auto sz = reader.size();
  return {{"width", sz.width()}, {"height", sz.height()}};
}

QString JsUtils::environmentVariable(QString name)
{
  return qEnvironmentVariable(name.toStdString().c_str());
}

QTime JsUtils::toTime(TimeVal v)
{
  return v.toQTime();
}
double JsUtils::toMilliseconds(TimeVal v)
{
  return v.msec();
}

double JsUtils::toSeconds(TimeVal v)
{
  return v.impl / double(ossia::flicks_per_second<int64_t>);
}
bool JsUtils::isInfinite(TimeVal v)
{
  return v.infinite();
}

TimeVal JsUtils::timevalFromMilliseconds(double ms)
{
  return saturatedTime(ms * ossia::flicks_per_millisecond<double>);
}

double JsUtils::timestamp() const noexcept
{
  using namespace std::chrono;
  const auto now = steady_clock::now().time_since_epoch();
  return duration_cast<nanoseconds>(now).count() / 1e9;
}

bool JsSystem::isDeviceMDMEnrolled()
{
  return score::detectSystemEnrolment();
}

int JsSystem::availableCudaDevice()
{
  const auto [major, minor] = score::availableCudaDevice();
  return 10 * major + minor;
}

int JsSystem::availableCudaToolkitDylibs(int major, int minor)
{
  return score::availableCudaToolkitDylibs(major, minor);
}

QVariantList JsLibrary::installedPackages()
{
  QVariantList res;

#if __has_include(<PackageManager/Model.hpp>)
  auto& m = score::GUIAppContext().settings<PM::PluginSettingsModel>();
  for(auto& plug : m.localPlugins.m_vec)
  {
    QVariantMap obj;
    obj["uuid"] = QString::fromUtf8(score::uuids::toByteArray(plug.key.impl()));
    obj["name"] = plug.name;
    obj["raw_name"] = plug.raw_name;
    obj["version"] = plug.version;
    res.push_back(obj);
  }
#endif

  return res;
}

void JsLibrary::refreshAvailablePackages()
{
#if __has_include(<PackageManager/Model.hpp>)
  auto& m = score::GUIAppContext().settings<PM::PluginSettingsModel>();
  m.refresh();
#endif
}

QVariantList JsLibrary::availablePackages()
{
  QVariantList res;

#if __has_include(<PackageManager/Model.hpp>)
  auto& m = score::GUIAppContext().settings<PM::PluginSettingsModel>();
  for(auto& plug : m.remotePlugins.m_vec)
  {
    QVariantMap obj;
    obj["uuid"] = QString::fromUtf8(score::uuids::toByteArray(plug.key.impl()));
    obj["name"] = plug.name;
    obj["raw_name"] = plug.raw_name;
    obj["version"] = plug.version;
    res.push_back(obj);
  }
#endif

  return res;
}
void JsLibrary::installPackage(const QString& uid)
{
#if __has_include(<PackageManager/Model.hpp>)
  if(uid.length() < 36)
    return;
  auto res = UuidKey<PM::Package>::fromString(uid);
  auto& m = score::GUIAppContext().settings<PM::PluginSettingsModel>();
  for(const PM::Package& pkg : m.remotePlugins.m_vec)
  {
    if(pkg.key.impl() == res.impl())
    {
      m.installLibrary(pkg);
      return;
    }
  }
#endif
}
}
