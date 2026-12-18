#pragma once

#include <score/tools/FilePath.hpp>
#include <Process/Dataflow/ControlWidgets.hpp>
#include <Process/Drop/FileDrop.hpp>

#include <Media/MediaFileHandle.hpp>

#include <score/tools/ProjectFiles.hpp>

#include <nano_observer.hpp>
#include <score_plugin_media_export.h>
namespace Media::Sound
{
class WaveformRenderer;
}
namespace score
{

class SCORE_PLUGIN_MEDIA_EXPORT QGraphicsWaveformButton final
    : public QObject
    , public QGraphicsItem
    , public Nano::Observer
{
  W_OBJECT(QGraphicsWaveformButton)

  bool m_pressed{};

public:
  QGraphicsWaveformButton(QGraphicsItem* parent);
  ~QGraphicsWaveformButton();

  void pressed() E_SIGNAL(SCORE_PLUGIN_MEDIA_EXPORT, pressed);
  void dropped(QString filename) E_SIGNAL(SCORE_PLUGIN_MEDIA_EXPORT, dropped, filename);
  void bang();

  const QString& text() const noexcept { return m_string; }
  //! Whether there is a waveform to draw, as opposed to the "drop a file here"
  //! placeholder.
  bool hasWaveform() const noexcept;
  //! \p s is what the document stores and what text() returns -- it may be a
  //! "<PROJECT>:" or document-relative path. \p absolute is the same file
  //! resolved against the document, which is the only form the audio file
  //! manager can open: its two-argument get() takes the path as it stands.
  void setFile(const QString& s, const QString& absolute);
  QRectF boundingRect() const override;

private:
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;

  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      final override;
  QRectF m_rect;
  QString m_string;
  std::unique_ptr<Media::Sound::WaveformRenderer> m_waveform;
};

}
namespace Media
{

struct AudioFileChooser : WidgetFactory::FileChooser
{
  template <typename T, typename Control_T>
  static score::QGraphicsWaveformButton* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto bt = new score::QGraphicsWaveformButton{parent};
    Process::setAcceptedFiles(*bt, inlet);
    // As the file dialog does: the path relativized, the process's own
    // command when it has one (a Sound's file brings its tempo...)
    auto on_set = [&inlet, &ctx](const QString& filename) {
      if(filename.isEmpty())
        return;
      if(auto* cmd = Process::setFileInletCommand(inlet, filename, ctx))
        CommandDispatcher<>{ctx.commandStack}.submit(cmd);
    };
    auto on_open = [&inlet, &ctx, on_set] {
      const auto current = QString::fromStdString(ossia::convert<std::string>(inlet.value()));
      WidgetFactory::openFileToImport(
          inlet.filters(), score::pickerStartFolder(current, ctx), on_set);
    };
    QObject::connect(bt, &score::QGraphicsWaveformButton::pressed, &inlet, on_open);
    // Queued: the command may rebuild the item that is handling the drop
    QObject::connect(
        bt, &score::QGraphicsWaveformButton::dropped, &inlet, on_set,
        Qt::QueuedConnection);
    auto set = [bt, &ctx](const ossia::value& val) {
      auto str = QString::fromStdString(ossia::convert<std::string>(val));
      if(str != bt->text())
      {
        if(!str.isEmpty())
          bt->setFile(str, score::locateFilePath(str, ctx));
        else
          bt->setFile({}, {});
      }
    };

    set(slider.value());
    QObject::connect(&inlet, &Control_T::valueChanged, bt, set);

    return bt;
  }
};
}
