// GUI test: the strips of the mixer panel, driven through their widgets. A
// port's name shows the port in the device explorer; the gain readout under a
// fader takes a typed value; the metronome's cue bus says what it is for and
// cannot be removed.

#include <Device/Node/DeviceNode.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>

#include <Audio/AudioDevice.hpp>

#include <score/plugins/panel/PanelDelegate.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/audio/audio_parameter.hpp>
#include <ossia/network/base/node_functions.hpp>

#include <QAbstractButton>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDoubleSpinBox>
#include <QItemSelectionModel>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QTimer>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <cmath>

namespace
{
QWidget* mixerPanel(const score::GUIApplicationContext& ctx)
{
  for(const score::PanelDelegate& panel : ctx.panels())
    if(panel.defaultPanelStatus().prettyName == QObject::tr("Audio"))
      return const_cast<score::PanelDelegate&>(panel).widget();
  return nullptr;
}

//! The strip of a port of the audio device: the parent of its title.
QWidget* portStrip(QWidget& mixer, const QString& address)
{
  for(auto title : mixer.findChildren<QAbstractButton*>())
    if(title->toolTip() == "audio:" + address)
      return title->parentWidget();
  return nullptr;
}

QAbstractButton* titleOf(QWidget& strip, const QString& address)
{
  for(auto title : strip.findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly))
    if(title->toolTip() == "audio:" + address)
      return title;
  return nullptr;
}

bool shownInExplorer(Explorer::DeviceDocumentPlugin& plug)
{
  for(auto& n : plug.rootNode())
    if(n.is<Device::DeviceSettings>() && n.get<Device::DeviceSettings>().name == "audio")
      return true;
  return false;
}

const Device::Node* selectedInExplorer(const score::GUIApplicationContext& ctx)
{
  auto w = Explorer::findDeviceExplorerWidgetInstance(ctx);
  if(!w || !w->model())
    return nullptr;
  const auto rows = w->view()->selectionModel()->selectedRows();
  if(rows.size() != 1)
    return nullptr;
  return &w->model()->nodeFromModelIndex(w->sourceIndex(rows.front()));
}

QDoubleSpinBox* openPopup()
{
  for(auto w : QApplication::topLevelWidgets())
    if(auto spin = qobject_cast<QDoubleSpinBox*>(w); spin && spin->isVisible())
      return spin;
  return nullptr;
}

void settle()
{
  for(int i = 0; i < 4; i++)
    QApplication::processEvents();
}
}

TEST_CASE("A port's name in the mixer shows it in the device explorer", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    REQUIRE(plug.list().audioDevice());
    REQUIRE(!shownInExplorer(plug));

    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    auto strip = portStrip(*mixer, "/out/main");
    REQUIRE(strip);
    auto title = titleOf(*strip, "/out/main");
    REQUIRE(title);

    QMouseEvent press{
        QEvent::MouseButtonPress, QPointF{5., 5.}, title->mapToGlobal(QPointF{5., 5.}),
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(title, &press);
    QMouseEvent dbl{
        QEvent::MouseButtonDblClick, QPointF{5., 5.}, title->mapToGlobal(QPointF{5., 5.}),
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(title, &dbl);
    settle();

    // The device was not in the explorer: it is added, as one undoable step.
    CHECK(shownInExplorer(plug));
    auto node = selectedInExplorer(ctx);
    REQUIRE(node);
    CHECK(Device::address(*node).address.toString() == "audio:/out/main");

    doc->commandStack().undo();
    settle();
    CHECK(!shownInExplorer(plug));
  });
}

TEST_CASE("The gain readout under a fader takes a typed value", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);
    auto master_node
        = ossia::net::find_node(dev->getDevice()->get_root_node(), "/out/main");
    REQUIRE(master_node);
    auto& master = static_cast<ossia::audio_parameter&>(*master_node->get_parameter());
    REQUIRE(master.gain() == Catch::Approx(1.));

    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    auto strip = portStrip(*mixer, "/out/main");
    REQUIRE(strip);
    QLabel* readout{};
    for(auto l : strip->findChildren<QLabel*>())
      if(l->text().endsWith(" dB"))
        readout = l;
    REQUIRE(readout);
    CHECK(readout->text() == "0.0 dB");

    QMouseEvent click{
        QEvent::MouseButtonPress, QPointF{2., 2.}, readout->mapToGlobal(QPointF{2., 2.}),
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(readout, &click);
    settle();

    auto spin = openPopup();
    REQUIRE(spin);
    spin->setValue(-6.);
    settle();
    const double expected = std::pow(10., -6. / 20.);
    CHECK(master.gain() == Catch::Approx(expected).margin(1e-4));
    CHECK(readout->text() == "-6.0 dB");

    // Done typing: one undo step.
    const int before = doc->commandStack().currentIndex();
    Q_EMIT spin->editingFinished();
    settle();
    CHECK(doc->commandStack().currentIndex() == before + 1);

    doc->commandStack().undo();
    settle();
    CHECK(master.gain() == Catch::Approx(1.));
  });
}

TEST_CASE("The cue bus says what it is for and cannot be removed", "[mixer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    settle();

    auto mixer = mixerPanel(ctx);
    REQUIRE(mixer);
    auto strip = portStrip(*mixer, "/out/cue");
    REQUIRE(strip);
    auto title = titleOf(*strip, "/out/cue");
    REQUIRE(title);
    CHECK(title->whatsThis().contains("metronome"));

    bool seen = false;
    bool removable = true;
    QTimer::singleShot(0, [&] {
      if(auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
      {
        for(auto act : menu->actions())
          if(act->text() == QObject::tr("Remove the bus"))
          {
            seen = true;
            removable = act->isEnabled();
          }
        menu->close();
      }
    });
    QContextMenuEvent ev{QContextMenuEvent::Mouse, QPoint{5, 5}, strip->mapToGlobal(QPoint{5, 5})};
    QApplication::sendEvent(strip, &ev);
    settle();

    CHECK(seen);
    CHECK(!removable);
  });
}
