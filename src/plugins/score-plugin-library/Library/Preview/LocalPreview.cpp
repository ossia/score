#include "LocalPreview.hpp"
#include "Scene.hpp"
#include "TimeMedia.hpp"

#include <Library/LocalMediaFile.hpp>
#include <Library/LibraryInterface.hpp>
#include <Library/LibraryWidget.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPromise>
#include <QPushButton>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>

#include <stop_token>

namespace Library::Preview
{
namespace
{
constexpr qint64 maxRaster = 16 * 1024 * 1024;
constexpr int maxJson = 2 * 1024 * 1024;
QThreadPool& pool()
{
  struct Workers : QThreadPool { Workers() { setMaxThreadCount(1); } };
  static Workers p;
  return p;
}
Result raster(QByteArray bytes, QByteArray type)
{
  QBuffer buf{&bytes};
  buf.open(QIODevice::ReadOnly);
  QImageReader reader{&buf, type};
  reader.setAutoDetectImageFormat(false);
  reader.setAutoTransform(true);
  const QSize size = reader.size();
  if(!size.isValid() || size.isEmpty() || qint64(size.width()) * size.height() > 16 * 1024 * 1024)
    return {.blocker = QObject::tr("No safe decoder or image exceeds the 16-megapixel preview limit.")};
  auto target = size;
  if(target.width() > 320 || target.height() > 160)
    target.scale(320, 160, Qt::KeepAspectRatio);
  reader.setScaledSize(target);
  auto image = reader.read();
  if(image.isNull())
    return {.blocker = reader.errorString()};
  return {.description = QObject::tr("%1, %2 × %3 pixels").arg(QString::fromLatin1(type.toUpper())).arg(size.width()).arg(size.height()),
          .image = std::move(image)};
}
Result inspect(const QString& path, score::FileKind kind, bool excerpt, std::stop_token stop)
{
  const QFileInfo info{path};
  if(stop.stop_requested() || !info.isFile() || !info.isAbsolute() || !info.isReadable())
    return {.blocker = QObject::tr("Not a readable local file.")};
  if(kind == score::FileKind::Midi)
    return inspectMidi(path, stop);
  if(kind == score::FileKind::Video)
    return inspectVideo(path, excerpt, stop);
  if(kind == score::FileKind::Model3D)
    return inspectScene(path, stop);
  const auto ext = info.suffix().toLower();
  if(kind == score::FileKind::Image)
  {
    QByteArray format = ext == u"jpg" ? QByteArray{"jpeg"} : ext.toLatin1();
    if(format != "jpeg" && format != "png" && format != "webp" && format != "gif" && format != "bmp")
      return {.blocker = QObject::tr("No bounded raster preview for this format.")};
    if(info.size() > maxRaster)
      return {.blocker = QObject::tr("Image exceeds the 16 MiB preview limit.")};
    QFile f{path};
    if(!openLocalMedia(f, maxRaster))
      return {.blocker = QObject::tr("Cannot open a regular local image file.")};
    auto bytes = f.read(maxRaster + 1);
    if(stop.stop_requested() || bytes.size() > maxRaster)
      return {.blocker = QObject::tr("Image changed or preview cancelled.")};
    return raster(std::move(bytes), format);
  }
  if(ext == u"scp" || ext == u"scenario")
  {
    QFile f{path};
    if(!openLocalMedia(f, maxJson))
      return {.blocker = QObject::tr("Metadata unavailable (2 MiB preview limit).")};
    const auto data = f.read(maxJson + 1);
    if(data.size() > maxJson || stop.stop_requested())
      return {.blocker = QObject::tr("Metadata changed or preview cancelled.")};
    const auto obj = QJsonDocument::fromJson(data).object();
    if(obj.isEmpty())
      return {.blocker = QObject::tr("Invalid or empty score metadata.")};
    if(ext == u"scp")
    {
      const auto key = obj.value("Key").toObject();
      QStringList fields{
          QObject::tr("Process preset: %1").arg(obj.value("Name").toString().left(180)),
          QObject::tr("Factory: %1").arg(key.value("Uuid").toString().left(80))};
      const auto effect = key.value("Effect").toString().left(240);
      if(!effect.isEmpty())
        fields.push_back(QObject::tr("Effect: %1").arg(effect));
      return {.description = fields.join('\n'),
              .blocker = QObject::tr("Preview only. The preset is not applied.")};
    }
    const auto snippet = obj.value("Snippet").toObject();
    Result r;
    const auto thumb = snippet.value("Thumbnail").toString().toLatin1();
    if(!thumb.isEmpty())
      r = raster(QByteArray::fromBase64(thumb), "png");
    QStringList tags;
    for(auto t : snippet.value("Tags").toArray())
      if(tags.size() < 12 && t.isString())
        tags.push_back(t.toString().left(40));
    r.description = QObject::tr("Timeline snippet");
    if(!tags.isEmpty())
      r.description += '\n' + tags.join(", ");
    const auto description = snippet.value("Description").toString().left(320);
    if(!description.isEmpty())
      r.description += '\n' + description;
    if(r.image.isNull() && r.blocker.isEmpty())
      r.blocker = QObject::tr("No thumbnail in this snippet.");
    return r;
  }
  if(kind == score::FileKind::Script || kind == score::FileKind::Shader)
    return {.blocker = QObject::tr("Source file. No code is run.")};
  return {.blocker = QObject::tr("No preview for this file type.")};
}

class Panel final : public QWidget
{
public:
  Panel(QString path, score::FileKind k, QWidget* parent)
      : QWidget{parent}, file{std::move(path)}, kind{k}
  {
    setObjectName("localMediaPreview");
    auto* layout = new QVBoxLayout{this};
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(&picture);
    layout->addWidget(&summary);
    picture.setAlignment(Qt::AlignCenter);
    picture.hide();
    summary.setObjectName("localPreviewStatus");
    summary.setTextFormat(Qt::PlainText);
    summary.setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    summary.setWordWrap(true);
    summary.setTextInteractionFlags(Qt::TextSelectableByMouse);
    if(kind == score::FileKind::Model3D)
    {
      auto* toggle = new QPushButton{tr("Mesh details"), this};
      toggle->setObjectName(QStringLiteral("localMeshDetails"));
      toggle->setCheckable(true);
      toggle->hide();
      layout->addWidget(toggle, 0, Qt::AlignLeft);
      meshDetails = new QPlainTextEdit{this};
      meshDetails->setReadOnly(true);
      meshDetails->setAccessibleName(tr("Mesh details"));
      meshDetails->setMaximumHeight(meshDetails->fontMetrics().lineSpacing() * 7);
      meshDetails->hide();
      layout->addWidget(meshDetails);
      connect(toggle, &QPushButton::toggled, meshDetails, &QWidget::setVisible);
      detailsButton = toggle;
    }
    if(kind == score::FileKind::Video)
    {
      play = new QPushButton{tr("Play muted excerpt"), this};
      play->setObjectName("localVideoExcerpt");
      play->setEnabled(false);
      layout->addWidget(play, 0, Qt::AlignLeft);
      connect(play, &QPushButton::clicked, this, [this] { start(true); });
    }
    debounce.setSingleShot(true);
    connect(&debounce, &QTimer::timeout, this, [this] { start(false); });
    connect(&animate, &QTimer::timeout, this, [this] {
      if(index >= frames.size())
      {
        animate.stop();
        frames.clear();
        return;
      }
      picture.setPixmap(QPixmap::fromImage(frames[index++]));
    });
  }
  ~Panel() override { stop.request_stop(); }
private:
  void showEvent(QShowEvent*) override
  {
    summary.setText(tr("Reading local preview…"));
    debounce.start(70);
  }
  void hideEvent(QHideEvent*) override
  {
    debounce.stop();
    animate.stop();
    stop.request_stop();
    frames.clear();
    picture.clear();
    picture.hide();
    if(play) play->setEnabled(false);
  }
  void start(bool excerpt)
  {
    stop.request_stop();
    stop = {};
    animate.stop();
    if(play) play->setEnabled(false);
    auto token = stop.get_token();
    auto* watcher = new QFutureWatcher<Result>{this};
    connect(watcher, &QFutureWatcherBase::finished, this, [this, token, watcher] {
      watcher->deleteLater();
      if(token.stop_requested() || !isVisible() || !watcher->future().resultCount())
        return;
      auto r = watcher->result();
      const QFileInfo info{file};
      QStringList details;
      if(meshDetails)
      {
        const auto lines = r.description.indexOf('\n');
        if(lines >= 0)
        {
          meshDetails->setPlainText(r.description.mid(lines + 1));
          r.description.truncate(lines);
        }
        detailsButton->setVisible(lines >= 0);
        meshDetails->setVisible(lines >= 0 && detailsButton->isChecked());
      }
      if(!r.description.isEmpty()) details << r.description;
      if(!r.companions.isEmpty()) details << tr("Related files: %1").arg(r.companions.mid(0, 8).join(", "));
      if(!r.blocker.isEmpty()) details << r.blocker;
      summary.setText(details.join('\n'));
      summary.setToolTip(tr("%1 (%2)").arg(info.fileName(), QLocale{}.formattedDataSize(info.size())));
      if(!r.image.isNull())
      {
        picture.setPixmap(QPixmap::fromImage(r.image));
        picture.show();
      }
      if(play) play->setEnabled(!r.image.isNull());
      if(!r.excerpt.isEmpty())
      {
        frames = std::move(r.excerpt);
        picture.setPixmap(QPixmap::fromImage(frames.front()));
        picture.show();
        index = 1;
        animate.start(250);
      }
    });
    QPromise<Result> promise;
    watcher->setFuture(promise.future());
    pool().start([p = std::move(promise), path = file, k = kind, excerpt, token]() mutable {
      p.start();
      if(!token.stop_requested())
        p.addResult(inspect(path, k, excerpt, token));
      p.finish();
    });
  }
  QString file;
  score::FileKind kind;
  std::stop_source stop;
  QLabel picture{this}, summary{this};
  QPushButton* play{};
  QPushButton* detailsButton{};
  QPlainTextEdit* meshDetails{};
  QTimer debounce, animate;
  QList<QImage> frames;
  qsizetype index{};
};
}

QWidget* makeLocalPreview(const QString& path, QWidget* parent)
{
  auto kind = score::guessFileKind(path);
  const auto ext = QFileInfo{path}.suffix().toLower();
  if(ext == u"y4m") kind = score::FileKind::Video;
  else if(ext == u"gm") kind = score::FileKind::Midi;
  else if(ext == u"usd" || ext == u"usda" || ext == u"usdz") kind = score::FileKind::Model3D;
  if(kind == score::FileKind::Audio)
    for(const auto* lib : libraryInterface(path))
      if(auto* w = lib->previewWidget(path, parent))
        return w;
  return new Panel{path, kind, parent};
}
}
