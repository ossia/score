// The image covers only the span it was asked for, so every way the view can
// move has to end in a new request. The timeline pans its content rather than
// moving a scrollbar, which leaves the layer's scrollbar signal silent.

#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ZoomHelper.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Media/Sound/SoundModel.hpp>
#include <Media/Sound/SoundView.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/flicks.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPainter>
#include <QTemporaryDir>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

using namespace score::test;

namespace
{
constexpr double file_seconds = 180.;
constexpr double layer_width = 8000.;

void pump(int ms)
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < ms)
    QApplication::processEvents(QEventLoop::AllEvents, 5);
}
} // namespace

TEST_CASE(
    "A panned sound layer keeps a waveform under the view", "[integration][waveform]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir mediaDir;
    REQUIRE(mediaDir.isValid());
    const QString wav = mediaDir.path() + "/long.wav";
    write_wav(wav, file_seconds);

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* sound = qobject_cast<Media::Sound::ProcessModel*>(
        add_process(*doc, sound_process_uuid, wav));
    REQUIRE(sound != nullptr);

    // A view narrower than the layer, so there is something to pan through.
    QGraphicsScene scene;
    QGraphicsView view{&scene};
    view.resize(800, 300);
    view.show();
    pump(200);

    // LayerView's constructor reaches through its parent to find the view.
    auto* parent = new QGraphicsRectItem{};
    scene.addItem(parent);
    auto* layer = new Media::Sound::LayerView{*sound, parent};
    layer->setPos(0, 0);
    layer->setHeight(200.);
    layer->setWidth(layer_width);
    layer->setData(sound->file());
    layer->recompute(
        sound->duration().impl / double(ossia::flicks_per_second<double>) * 1000.
        / layer_width);
    scene.setSceneRect(0, 0, layer_width, 300);
    pump(1500);

    const auto visible_span = [&] {
      const double x0 = layer->mapFromScene(view.mapToScene(0, 0)).x();
      const double xf
          = layer->mapFromScene(view.mapToScene(view.viewport()->width(), 0)).x();
      return QPair<double, double>{std::max(0., x0), std::min(layer_width, xf)};
    };

    int uncovered = 0, checked = 0;
    for(int step = 0; step < 12; step++)
    {
      // Panned, not scrolled: no scrollbar signal is emitted at all.
      parent->setPos(-step * 600., 0.);
      pump(400);

      const auto [vx0, vxf] = visible_span();
      if(vxf - vx0 < 10.)
        continue;
      ++checked;

      const QRectF span = layer->renderedSpan();
      INFO(
          "step " << step << ": visible [" << vx0 << ", " << vxf << "], rendered ["
                  << span.left() << ", " << span.right() << "]");
      if(span.isEmpty() || span.left() > vx0 + 4. || span.right() < vxf - 4.)
        ++uncovered;
    }

    REQUIRE(checked > 6);
    CHECK(uncovered == 0);

    delete parent;
  });
}

TEST_CASE(
    "Stretch changes the displayed offset even at equal tempos",
    "[integration][waveform]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    const QString wav = dir.filePath("step.wav");
    write_wav(wav, 2., 0);
    QFile file{wav};
    REQUIRE(file.open(QIODevice::ReadWrite));
    REQUIRE(file.seek(file.size() - 88200));
    REQUIRE(file.write(QByteArray(88200, 0x55)) == 88200);
    file.close();
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    base_interval(*doc).duration.setSpeed(2.);
    auto* sound = qobject_cast<Media::Sound::ProcessModel*>(
        add_process(*doc, sound_process_uuid, wav));
    REQUIRE(sound);
    using Mode = ossia::audio_stretch_mode;
    sound->setNativeTempo(240.);
    sound->setStretchMode(Mode::None);
    sound->setLoops(false);
    sound->setStartOffset(TimeVal::fromMsecs(1000));
    REQUIRE(sound->fileTempoRatio() == 0.5);

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};
    QGraphicsScene scene{0., 0., 300., 100.};
    QGraphicsView view{&scene};
    view.resize(400, 200);
    view.show();
    auto* parent = new QGraphicsRectItem{};
    scene.addItem(parent);
    auto* layer = new Media::Sound::LayerView{*sound, parent};
    const auto* factory
        = ctx.interfaces<Process::LayerFactoryList>().findDefaultFactory(*sound);
    REQUIRE(factory);
    std::unique_ptr<Process::LayerPresenter> presenter{
        factory->makeLayerPresenter(*sound, layer, pctx, nullptr)};
    REQUIRE(presenter);
    presenter->setWidth(300., 300.);
    presenter->setHeight(100.);
    presenter->on_zoomRatioChanged(ossia::flicks_per_millisecond<double>);
    const auto image = [&] {
      QImage out{300, 100, QImage::Format_ARGB32_Premultiplied};
      out.fill(Qt::transparent);
      QPainter painter{&out};
      scene.render(&painter);
      painter.end();
      return out;
    };
    // A nonzero constant signal has a line away from the zero axis, while
    // silence draws only at the centre. Sample interior pixels, not borders.
    const auto showsSignal = [&] {
      const auto pixels = image();
      const auto background = pixels.pixel(150, 3);
      for(int y = 5; y < 95; ++y)
        if(std::abs(y - 50) > 5 && pixels.pixel(150, y) != background)
          return true;
      return false;
    };
    REQUIRE(
        wait_until([&] { return !layer->renderedSpan().isEmpty() && showsSignal(); }));
    sound->setStretchMode(Mode::Repitch);
    REQUIRE(sound->fileTempoRatio() == 0.5);
    REQUIRE(sound->materialTimeRatio() == 0.5);
    // The displayed range now starts in the silent half.
    REQUIRE(wait_until([&] { return !showsSignal(); }));
    sound->setStretchMode(Mode::None);
    CHECK(wait_until([&] { return showsSignal(); }));
  });
}
