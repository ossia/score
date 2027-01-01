// Layer views that take drops of their own: the drags their presenter reads
// are accepted and dropped on them, a preset goes to the preset handler, and
// any other drag is left to what is under the view. Through the scene, as a
// drag from the explorer or a file manager goes.
#include <State/Message.hpp>
#include <State/MessageListSerialization.hpp>

#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Automation/AutomationModel.hpp>
#include <Gfx/Video/Process.hpp>
#include <Midi/MidiProcess.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/Tempo/TempoProcess.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/serialization/MimeVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QMimeData>
#include <QPointer>
#include <QUrl>

#include <core/command/CommandStack.hpp>

#include <catch2/catch_test_macros.hpp>
#include <libremidi/writer.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

#include <sstream>
#include <vector>

namespace
{
struct rig
{
  score::Document* doc{};
  QGraphicsScene* scene{};
  Process::ProcessModel* proc{};
  QPointer<Process::LayerView> view;
  int drops{};
  int presetDrops{};

  rig(const score::GUIApplicationContext& ctx, UuidKey<Process::ProcessModel> key)
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    scene = &presenter->view().scene();
    score::test::settle();

    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      proc = m.createProcessInNewSlot(score::test::base_interval(*doc), key, {});
      m.commit();
    }
    REQUIRE(proc);
    score::test::settle();

    auto& root = score::test::base_interval(*doc);
    int slot = -1;
    for(std::size_t i = 0; i < root.fullView().size(); i++)
      if(root.fullView()[i].process == proc->id())
        slot = int(i);
    REQUIRE(slot >= 0);

    const Scenario::IntervalPresenter* full{};
    for(auto* item : scene->items())
      if(auto* v = dynamic_cast<Scenario::IntervalView*>(item);
         v && &v->presenter().model() == &root)
        full = &v->presenter();
    REQUIRE(full);
    REQUIRE(int(full->getSlots().size()) > slot);
    auto* layers = ossia::get_if<Scenario::LayerSlotPresenter>(&full->getSlots()[slot]);
    REQUIRE(layers);
    REQUIRE(layers->layers.size() == 1);
    view = layers->layers.front().mainView();
    REQUIRE(view);
    REQUIRE(view->boundingRect().width() > 4.);
    REQUIRE(view->boundingRect().height() > 4.);

    QObject::connect(
        view.data(), &Process::LayerView::dropReceived, view.data(),
        [this](const QPointF&, const QMimeData&) { drops++; });
    QObject::connect(
        view.data(), &Process::LayerView::presetDropReceived, view.data(),
        [this](const QPointF&, const QMimeData&) { presetDrops++; });
  }

  QPointF center() const { return view->mapToScene(view->boundingRect().center()); }

  //! Whether the view itself takes the drag when it enters it.
  bool entered(QMimeData& mime)
  {
    QGraphicsSceneDragDropEvent e{QEvent::GraphicsSceneDragEnter};
    fill(e, mime);
    e.setPos(view->boundingRect().center());
    scene->sendEvent(view, &e);
    const bool ok = e.isAccepted();
    QGraphicsSceneDragDropEvent leave{QEvent::GraphicsSceneDragLeave};
    fill(leave, mime);
    scene->sendEvent(view, &leave);
    return ok;
  }

  //! A whole drag over the middle of the view, dropped there: the scene picks
  //! the item that takes it.
  void drop(QMimeData& mime)
  {
    for(auto type :
        {QEvent::GraphicsSceneDragEnter, QEvent::GraphicsSceneDragMove,
         QEvent::GraphicsSceneDragMove, QEvent::GraphicsSceneDrop})
    {
      QGraphicsSceneDragDropEvent e{type};
      fill(e, mime);
      QApplication::sendEvent(scene, &e);
    }
    score::test::settle();
  }

private:
  void fill(QGraphicsSceneDragDropEvent& e, QMimeData& mime) const
  {
    e.setScenePos(center());
    e.setMimeData(&mime);
    e.setPossibleActions(Qt::MoveAction | Qt::CopyAction);
    e.setProposedAction(Qt::CopyAction);
    e.setDropAction(Qt::CopyAction);
  }
};

template <typename T>
void set_other_process(QMimeData& mime)
{
  Process::ProcessData data;
  data.key = Metadata<ConcreteKey_k, T>::get();
  data.prettyName = QStringLiteral("other");
  Mime<Process::ProcessData>::Serializer{mime}.serialize(data);
}

void set_preset(QMimeData& mime)
{
  mime.setData(score::mime::processpreset(), QByteArrayLiteral("{}"));
}

void set_address(QMimeData& mime)
{
  State::MessageList ml;
  ml.push_back(State::Message{
      State::AddressAccessor{
          State::Address{QStringLiteral("dev"), {QStringLiteral("a"), QStringLiteral("b")}}},
      ossia::value{1.f}});
  Mime<State::MessageList>::Serializer{mime}.serialize(ml);
}

QByteArray one_bar_of_notes()
{
  libremidi::writer w;
  w.ticksPerQuarterNote = 480;
  w.add_event(0, 0, libremidi::meta_events::time_signature(4, 4, 24, 8));
  for(int pitch : {60, 64, 67})
  {
    w.add_event(0, 1, libremidi::channel_events::note_on(1, pitch, 100));
    w.add_event(480, 1, libremidi::channel_events::note_off(1, pitch, 0));
  }
  w.add_event(480, 1, libremidi::channel_events::control_change(1, 7, 100));
  std::ostringstream out;
  w.write(out);
  const auto s = std::move(out).str();
  return QByteArray(s.data(), qsizetype(s.size()));
}
}

TEST_CASE(
    "An address dragged on an automation is accepted and becomes its address",
    "[drop][layer][automation][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    rig r{ctx, Metadata<ConcreteKey_k, Automation::ProcessModel>::get()};
    auto& autom = static_cast<Automation::ProcessModel&>(*r.proc);

    QMimeData mime;
    set_address(mime);
    CHECK(r.entered(mime));
    r.drop(mime);
    CHECK(r.drops == 1);
    CHECK(r.presetDrops == 0);
    CHECK(autom.address().address.toString() == QStringLiteral("dev:/a/b"));
  });
}

TEST_CASE(
    "A video file dragged on a video process is accepted and becomes its file",
    "[drop][layer][video][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    rig r{ctx, Metadata<ConcreteKey_k, Gfx::Video::Model>::get()};
    auto& video = static_cast<Gfx::Video::Model&>(*r.proc);

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(QStringLiteral("/nowhere/layer-drop-clip.mp4"))});
    CHECK(r.entered(mime));
    r.drop(mime);
    CHECK(r.drops == 1);
    CHECK(r.presetDrops == 0);
    CHECK(video.path().endsWith(QStringLiteral("layer-drop-clip.mp4")));
  });
}

TEST_CASE(
    "A file that is not a video, dragged on a video process, is left to what is under it",
    "[drop][layer][video][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    rig r{ctx, Metadata<ConcreteKey_k, Gfx::Video::Model>::get()};

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(QStringLiteral("/nowhere/layer-drop-notes.txt"))});
    CHECK_FALSE(r.entered(mime));
  });
}

TEST_CASE(
    "MIDI data dragged on a piano roll is accepted and becomes its notes",
    "[drop][layer][midi][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    rig r{ctx, Metadata<ConcreteKey_k, Midi::ProcessModel>::get()};
    auto& roll = static_cast<Midi::ProcessModel&>(*r.proc);
    REQUIRE(roll.notes.size() == 0);

    QMimeData mime;
    mime.setData(QStringLiteral("audio/midi"), one_bar_of_notes());
    CHECK(r.entered(mime));
    r.drop(mime);
    CHECK(r.drops == 1);
    CHECK(r.presetDrops == 0);
    CHECK(roll.notes.size() == 3);
  });
}

TEST_CASE(
    "A MIDI file dragged on a piano roll is accepted",
    "[drop][layer][midi][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    rig r{ctx, Metadata<ConcreteKey_k, Midi::ProcessModel>::get()};

    QMimeData midi;
    midi.setUrls({QUrl::fromLocalFile(QStringLiteral("/nowhere/layer-drop.mid"))});
    CHECK(r.entered(midi));

    QMimeData text;
    text.setUrls({QUrl::fromLocalFile(QStringLiteral("/nowhere/layer-drop-notes.txt"))});
    CHECK_FALSE(r.entered(text));
  });
}

TEST_CASE(
    "A preset dragged on a layer view with drops of its own goes to the preset handler",
    "[drop][layer][preset][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    for(const auto& key :
        {Metadata<ConcreteKey_k, Automation::ProcessModel>::get(),
         Metadata<ConcreteKey_k, Gfx::Video::Model>::get(),
         Metadata<ConcreteKey_k, Midi::ProcessModel>::get(),
         Metadata<ConcreteKey_k, Scenario::TempoProcess>::get()})
    {
      rig r{ctx, key};
      INFO(r.proc->metaObject()->className());

      QMimeData mime;
      set_preset(mime);
      CHECK(r.entered(mime));
      r.drop(mime);
      CHECK(r.presetDrops == 1);
      CHECK(r.drops == 0);
    }
  });
}

TEST_CASE(
    "A preset dropped on a host is added, one of its own kind too",
    "[drop][layer][preset][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    const UuidKey<Process::ProcessModel> nodal{"f5678806-c431-45c5-ae3a-fae5183380fb"};
    const auto automation = Metadata<ConcreteKey_k, Automation::ProcessModel>::get();
    const auto nodes = [](Process::ProcessModel& p) {
      auto res = p.findChildren<Process::ProcessModel*>(Qt::FindDirectChildrenOnly);
      res.removeIf([](const auto* child) { return child->madeByParent(); });
      return res;
    };
    const auto dropped = [](const QByteArray& preset) {
      auto mime = std::make_unique<QMimeData>();
      mime->setData(score::mime::processpreset(), preset);
      return mime;
    };

    QByteArray other, own;
    other = rig{ctx, automation}.proc->savePreset().toJson();
    {
      rig source{ctx, nodal};
      const auto mime = dropped(other);
      CHECK(source.entered(*mime));
      auto& stack = source.doc->commandStack();
      const auto before = stack.currentIndex();
      source.drop(*mime);
      REQUIRE(nodes(*source.proc).size() == 1);
      CHECK(nodes(*source.proc).front()->concreteKey() == automation);
      CHECK(stack.currentIndex() == before + 1);
      own = source.proc->savePreset().toJson();
    }

    rig r{ctx, nodal};
    REQUIRE(nodes(*r.proc).empty());
    auto& stack = r.doc->commandStack();
    const auto before = stack.currentIndex();
    r.drop(*dropped(own));
    REQUIRE(nodes(*r.proc).size() == 1);
    auto& inside = *nodes(*r.proc).front();
    REQUIRE(inside.concreteKey() == nodal);
    REQUIRE(nodes(inside).size() == 1);
    CHECK(nodes(inside).front()->concreteKey() == automation);
    CHECK(stack.currentIndex() == before + 1);
    stack.undo();
    CHECK(nodes(*r.proc).empty());
  });
}

TEST_CASE(
    "Another process dragged on a layer view with drops of its own is left to what is under it",
    "[drop][layer][process][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    {
      rig r{ctx, Metadata<ConcreteKey_k, Automation::ProcessModel>::get()};
      QMimeData mime;
      set_other_process<Midi::ProcessModel>(mime);
      CHECK_FALSE(r.entered(mime));
    }
    {
      rig r{ctx, Metadata<ConcreteKey_k, Gfx::Video::Model>::get()};
      QMimeData mime;
      set_other_process<Midi::ProcessModel>(mime);
      CHECK_FALSE(r.entered(mime));
    }
    {
      rig r{ctx, Metadata<ConcreteKey_k, Midi::ProcessModel>::get()};
      QMimeData mime;
      set_other_process<Automation::ProcessModel>(mime);
      CHECK_FALSE(r.entered(mime));
    }
    {
      rig r{ctx, Metadata<ConcreteKey_k, Scenario::TempoProcess>::get()};
      QMimeData mime;
      set_other_process<Midi::ProcessModel>(mime);
      CHECK_FALSE(r.entered(mime));
    }
  });
}

TEST_CASE(
    "Another process dropped over a layer view with drops of its own does not reach it",
    "[drop][layer][process][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    rig r{ctx, Metadata<ConcreteKey_k, Midi::ProcessModel>::get()};
    auto& roll = static_cast<Midi::ProcessModel&>(*r.proc);
    int drops = 0, presets = 0;
    QObject ctx_obj;
    QObject::connect(
        r.view.data(), &Process::LayerView::dropReceived, &ctx_obj,
        [&](const QPointF&, const QMimeData&) { drops++; });
    QObject::connect(
        r.view.data(), &Process::LayerView::presetDropReceived, &ctx_obj,
        [&](const QPointF&, const QMimeData&) { presets++; });

    QMimeData mime;
    set_other_process<Automation::ProcessModel>(mime);
    r.drop(mime);
    CHECK(drops == 0);
    CHECK(presets == 0);
    CHECK(roll.notes.size() == 0);
  });
}
