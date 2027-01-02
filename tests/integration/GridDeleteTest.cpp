// Delete after a click in a grid (the lanes of an effect sequencer, the pads of
// a note rack, the steps of a pattern sequencer), with the mouse and the key of
// the window system: whatever was selected before stays, wherever the grid is.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddLayerInNewSlot.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QGraphicsScene>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QPointer>
#include <QWindow>

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/View.hpp>
#include <Nodal/Process.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/View.hpp>
#include <Patternist/Commands/PatternProperties.hpp>
#include <Patternist/PatternModel.hpp>
#include <Patternist/PatternView.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <qpa/qwindowsysteminterface.h>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>

using score::test::settle;

namespace
{
enum class Place
{
  Node,
  Slot,
  FullView
};

struct Grid
{
  score::Document& doc;
  Scenario::ScenarioDocumentPresenter& pres;
  Scenario::ProcessGraphicsView& gv;
  Process::ProcessModel* process{};
  QPointer<Process::LayerView> view;
  Place place{};

  explicit Grid(score::Document& d)
      : doc{d}
      , pres{*score::IDocument::try_presenterDelegate<
            Scenario::ScenarioDocumentPresenter>(d)}
      , gv{pres.view().view()}
  {
  }

  template <typename Model>
  Model& make(Place where)
  {
    place = where;
    const auto& key = Metadata<ConcreteKey_k, Model>::get();
    if(place == Place::Slot)
    {
      auto& scenar = score::test::base_scenario(doc);
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box
          = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(60000), 0.1});
      process = m.createProcessInNewSlot(box, key, {});
      REQUIRE(process);
      m.submit(new Scenario::Command::AddLayerInNewSlot{box, process->id()});
      m.commit();
    }
    else if(place == Place::FullView)
    {
      process = score::test::add_process(
          doc, QString::fromUtf8(score::uuids::toByteArray(key.impl())), {});
      REQUIRE(process);
    }
    else
    {
      auto& graph = safe_cast<Nodal::Model&>(*score::test::add_process(
          doc,
          QString::fromUtf8(score::uuids::toByteArray(
              Metadata<ConcreteKey_k, Nodal::Model>::get().impl())),
          {}));
      CommandDispatcher<>{doc.context().commandStack}.submit(
          new Scenario::Command::AddChildProcess{graph, key, {}, QPointF{10., 10.}});
      REQUIRE(graph.nodes.size() == 1);
      process = &*graph.nodes.begin();
    }
    return safe_cast<Model&>(*process);
  }

  void find()
  {
    if(place == Place::Node)
      pres.setDisplayedProcess(qobject_cast<Process::ProcessModel*>(process->parent()));
    else if(place == Place::FullView)
      pres.setDisplayedProcess(process);
    score::test::run_events_for(300);
    view = nullptr;
    for(auto item : pres.view().scene().items())
      if(auto v = dynamic_cast<Process::LayerView*>(item))
        if(v->editor() && &v->editor()->model() == process)
          if(bool(qobject_cast<Process::NodeItem*>(v->editor()->parent()))
             == (place == Place::Node))
            view = v;
    REQUIRE(view);
  }

  void click(QPointF pos)
  {
    const auto scene = view->mapToScene(pos);
    gv.ensureVisible(QRectF{scene, QSizeF{1., 1.}});
    settle();
    const auto at = gv.mapFromScene(view->mapToScene(pos));
    REQUIRE(gv.viewport()->rect().contains(at));
    score::test::mouseClick(*gv.viewport(), at);
    settle();
  }

  void del()
  {
    gv.setFocus();
    auto w = gv.window()->windowHandle();
    for(auto type : {QEvent::KeyPress, QEvent::KeyRelease})
      QWindowSystemInterface::handleKeyEvent(w, type, Qt::Key_Delete, Qt::NoModifier);
    QWindowSystemInterface::flushWindowSystemEvents();
    settle();
  }
};

template <typename F>
void in_place(F f)
{
  const auto place = GENERATE(Place::Node, Place::Slot, Place::FullView);
  INFO("place " << int(place));
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Grid g{*doc};
    if(!score::test::showAndActivate(*g.gv.window()))
      SKIP("the window cannot be activated here");
    const QPointer other{score::test::add_process(
        *doc,
        QString::fromUtf8(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Nodal::Model>::get().impl())),
        {})};
    REQUIRE(other);
    // What was clicked before
    const auto select = [&] {
      doc->context().selectionStack.pushNewSelection({other.data()});
      settle();
    };
    f(g, place, select);
    CHECK(other);
    CHECK(g.process->parent());
    CHECK(
        doc->context().selectionStack.currentSelection()
        == Selection{const_cast<Process::ProcessModel*>(g.process)});
  });
}
}

TEST_CASE("Delete after a click in a lane of an effect sequencer", "[integration][ui][gui]")
{
  using namespace EffectSequencer;
  using Part = EffectSequencer::View::Part;
  in_place([](Grid& g, Place place, auto select) {
    auto& dc = g.doc.context();
    auto& m = g.make<EffectSequencer::Model>(place);
    const auto a = addLane(m, -1, laneGraphKey(), {}, dc);
    const auto b = addLane(m, -1, laneGraphKey(), {}, dc);
    const auto c = addLane(m, -1, laneGraphKey(), {}, dc);
    g.find();
    auto& view = dynamic_cast<EffectSequencer::View&>(*g.view);

    select();
    g.click(view.rect({Part::Name, 1}).center());
    g.del();
    CHECK(!m.lane(b));
    CHECK(m.lane(a));
    CHECK(m.lane(c));
    // A key held down
    g.del();
    CHECK(m.lanes().size() == 2);
    // The view it was in is still there
    CHECK(g.view);

    select();
    g.find();
    g.click(dynamic_cast<EffectSequencer::View&>(*g.view).rect({Part::Step, 0, 2}).center());
    g.del();
    CHECK(!m.lane(a));
    CHECK(m.lane(c));
  });
}

TEST_CASE("Delete after a click in a pad of a note rack", "[integration][ui][gui]")
{
  using namespace NoteRack;
  using Part = NoteRack::View::Part;
  in_place([](Grid& g, Place place, auto select) {
    auto& dc = g.doc.context();
    auto& m = g.make<NoteRack::Model>(place);
    const auto a = addPad(m, -1, 36, dc), b = addPad(m, -1, 37, dc);
    g.find();
    auto& view = dynamic_cast<NoteRack::View&>(*g.view);

    select();
    g.click(view.rect({Part::Pad, 37, b}).topLeft() + QPointF{10., 6.});
    g.del();
    CHECK(!m.pad(b));
    CHECK(m.pad(a));
    g.del();
    CHECK(m.pads().size() == 1);
  });
}

TEST_CASE("Delete after a click in the steps of a pattern sequencer", "[integration][ui][gui]")
{
  in_place([](Grid& g, Place place, auto select) {
    auto& m = g.make<Patternist::ProcessModel>(place);
    // Else little more than the names of the lanes is seen
    g.gv.window()->resize(1400, 800);
    g.find();
    const auto lanes = m.patterns()[0].lanes.size();
    const auto inSteps = [&g] {
      const auto& view = dynamic_cast<Patternist::View&>(*g.view);
      const QPointF pos{std::min(view.width() * 0.6, 300.), 30.};
      REQUIRE(view.headerLaneAt(pos) < 0);
      return pos;
    };

    select();
    g.click(inSteps());
    // No lane is shown as selected there: nothing goes
    g.del();
    CHECK(m.patterns()[0].lanes.size() == lanes);

    select();
    g.find();
    g.click(inSteps());
    dynamic_cast<Patternist::View&>(*g.view).selectAll();
    g.del();
    CHECK(std::ranges::all_of(m.patterns()[0].lanes, [](const auto& l) {
      return std::ranges::all_of(
          l.pattern, [](auto n) { return n == Patternist::Note::Rest; });
    }));
  });
}

TEST_CASE("Delete after a click on the name of a lane of a pattern", "[integration][ui][gui]")
{
  in_place([](Grid& g, Place place, auto select) {
    auto& m = g.make<Patternist::ProcessModel>(place);
    g.find();
    const auto lanes = m.patterns()[0].lanes;
    REQUIRE(lanes.size() > 1);
    const auto click = [&](int lane) {
      auto& view = dynamic_cast<Patternist::View&>(*g.view);
      double y = 0.;
      while(y < view.height() && view.headerLaneAt({10., y}) != lane)
        y += 1.;
      REQUIRE(y < view.height());
      g.click({10., y + 3.});
      CHECK(view.selectedLanes() == std::vector{lane});
    };

    select();
    const int n = g.doc.commandStack().currentIndex();
    click(1);
    g.del();
    auto left = lanes;
    left.erase(left.begin() + 1);
    CHECK(m.patterns()[0].lanes == left);
    CHECK(g.doc.commandStack().currentIndex() == n + 1);
    // A key held down
    g.del();
    CHECK(m.patterns()[0].lanes == left);
    CHECK(g.view);
    g.doc.commandStack().undo();
    CHECK(m.patterns()[0].lanes == lanes);
  });
}

namespace
{
//! A lane and a step, repeats included, from the middle of the step
using Steps = std::vector<std::pair<int, double>>;

struct PatternSteps
{
  Patternist::ProcessModel& m;
  const Patternist::View& view;

  static Patternist::ProcessModel& make(Grid& g, int secondLane)
  {
    auto& m = g.make<Patternist::ProcessModel>(Place::FullView);
    auto p = m.patterns()[0];
    p.length = 16;
    p.division = 16;
    REQUIRE(p.lanes.size() >= 2);
    p.lanes.resize(2);
    for(auto& l : p.lanes)
    {
      l.pattern.assign(16, Patternist::Note::Rest);
      l.params.assign(16, {});
      l.length = 0;
    }
    p.lanes[1].length = secondLane;
    CommandDispatcher<>{g.doc.context().commandStack}.submit(
        new Patternist::UpdatePattern{m, 0, p});
    return m;
  }
  QPointF at(int lane, double step) const
  {
    double header = 0., y = 0.;
    while(y < view.height() && view.headerLaneAt({2., y}) != lane)
      y += 1.;
    while(view.headerLaneAt({header, y}) >= 0)
      header += 0.5;
    return {header + (step + 0.5) * (view.width() - 2. - header) / 16., y + 8.};
  }
  QString row(int lane) const
  {
    QString res;
    const auto& l = m.patterns()[0].lanes[lane];
    for(int i = 0; i < 16; i++)
      res += l.pattern[i] == Patternist::Note::Note     ? '1'
             : l.pattern[i] == Patternist::Note::Legato ? '2'
                                                        : '-';
    return res;
  }
};

struct EffectSteps
{
  EffectSequencer::Model& m;
  const EffectSequencer::View& view;

  static EffectSequencer::Model& make(Grid& g, int secondLane)
  {
    using namespace EffectSequencer;
    auto& m = g.make<EffectSequencer::Model>(Place::FullView);
    auto& dc = g.doc.context();
    addLane(m, -1, laneGraphKey(), {}, dc);
    const auto second = addLane(m, -1, laneGraphKey(), {}, dc);
    auto patterns = m.patterns();
    patterns[0].length = 16;
    patterns[0].division = 16;
    patterns[0].lane(second).length = secondLane;
    normalize(patterns[0]);
    CommandDispatcher<>{dc.commandStack}.submit(new EditPatterns{m, patterns});
    return m;
  }
  QPointF at(int lane, double step) const
  {
    const auto r = view.rect({EffectSequencer::View::Part::Step, lane, 0});
    return {r.x() + (step + 0.5) * r.width(), r.center().y()};
  }
  QString row(int lane) const
  {
    QString res(16, '-');
    if(const auto l = m.pattern().find(m.lanes()[lane].id))
      for(int i = 0; i < 16; i++)
        if(l->steps[i] != Process::StepState::Off)
          res[i] = l->steps[i] == Process::StepState::On ? '1' : '2';
    return res;
  }
};

template <typename Sequencer>
void in_steps(int secondLane, auto f)
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Grid g{*doc};
    g.gv.window()->resize(1400, 800);
    auto& m = Sequencer::make(g, secondLane);
    g.find();
    using View = std::remove_cvref_t<decltype(std::declval<Sequencer>().view)>;
    const Sequencer s{m, dynamic_cast<View&>(*g.view)};
    const auto drag = [&](const Steps& path, Qt::KeyboardModifiers mods = {}) {
      const auto mouse = [&](QEvent::Type t, QPointF pos) {
        QGraphicsSceneMouseEvent ev{t};
        ev.setPos(pos);
        ev.setScenePos(g.view->mapToScene(pos));
        ev.setButton(Qt::LeftButton);
        ev.setButtons(Qt::LeftButton);
        ev.setModifiers(mods);
        g.view->scene()->sendEvent(g.view, &ev);
      };
      const auto at = [&](std::size_t i) { return s.at(path[i].first, path[i].second); };
      mouse(QEvent::GraphicsSceneMousePress, at(0));
      for(std::size_t i = 1; i < path.size(); i++)
        mouse(QEvent::GraphicsSceneMouseMove, at(i));
      mouse(QEvent::GraphicsSceneMouseRelease, at(path.size() - 1));
      settle();
    };
    f(s, doc->commandStack(), drag);
  });
}
}

TEMPLATE_TEST_CASE(
    "The end of a note is dragged in the sequencers", "[integration][ui][gui]",
    PatternSteps, EffectSteps)
{
  in_steps<TestType>(0, [](auto& s, auto& stack, auto drag) {
    int n = stack.currentIndex();
    const auto check = [&](const QString& row, int commands = 1) {
      CHECK(s.row(0) == row);
      n += commands;
      CHECK(stack.currentIndex() == n);
    };
    drag({{0, 1}, {0, 2}, {0, 3}, {0, 4}});
    check("-1111-----------");
    // The next ones are joined, then left when it comes back
    drag({{0, 1.47}, {0, 2.}, {0, 3.4}});
    check("-1221-----------");
    drag({{0, 3.47}, {0, 5.}, {0, 6.6}, {0, 1.4}, {0, 4.6}});
    check("-1222-----------");
    drag({{0, 4.47}, {0, 2.4}});
    check("-12-------------");
    // Not before its own start, nor past the pattern
    drag({{0, 2.47}, {0, -2.}});
    check("-1--------------");
    drag({{0, 1.47}, {0, 20.}});
    check("-122222222222222");
    // The middle of a block is not its end, and a click is one on the step
    drag({{0, 3.47}});
    CHECK(s.row(0).startsWith("-12-"));
    CHECK(stack.currentIndex() == n + 1);
    stack.undo();
    check("-122222222222222", 0);
    drag({{0, 15.47}});
    check("-12222222222222-");
    // Back where it was: no edit
    drag({{0, 14.47}, {0, 12.}, {0, 14.47}});
    check("-12222222222222-", 0);
    // Shift still ties, from there too
    drag({{0, 14.47}, {0, 15.}}, Qt::ShiftModifier);
    CHECK(s.row(0).endsWith('2'));

    const auto cursor = [&](double step, Qt::KeyboardModifiers mods = {}) {
      auto& view = const_cast<std::remove_cvref_t<decltype(s.view)>&>(s.view);
      QGraphicsSceneHoverEvent ev{QEvent::GraphicsSceneHoverMove};
      ev.setPos(s.at(0, step));
      ev.setModifiers(mods);
      view.scene()->sendEvent(&view, &ev);
      const QCursor resize = score::Skin::instance().cursor(Qt::SizeHorCursor);
      return view.hasCursor() && view.cursor().shape() == resize.shape()
             && view.cursor().pixmap().cacheKey() == resize.pixmap().cacheKey();
    };
    CHECK(cursor(15.47));
    // It is given once: each time would show that of the desktop for a moment
    const_cast<std::remove_cvref_t<decltype(s.view)>&>(s.view).setCursor(Qt::WaitCursor);
    cursor(15.48);
    CHECK(s.view.cursor().shape() == Qt::WaitCursor);
    CHECK(!cursor(15.));
    CHECK(!cursor(15.47, Qt::ShiftModifier));
    CHECK(!cursor(3.47));
    CHECK(!cursor(0.47));
  });
}

TEMPLATE_TEST_CASE(
    "The steps of the sequencers are drawn with the same gestures",
    "[integration][ui][gui]", PatternSteps, EffectSteps)
{
  in_steps<TestType>(0, [](auto& s, auto& stack, auto drag) {
    const auto start = stack.currentIndex();
    std::vector<QString> rows{s.row(0)};
    const auto check = [&](const QString& row) {
      CHECK(s.row(0) == row);
      rows.push_back(row);
      CHECK(stack.currentIndex() == start + int(rows.size()) - 1);
    };
    CHECK(s.row(0) == "----------------");
    // Separate steps, or none from one that is lit
    drag({{0, 1}, {0, 2}, {0, 3}, {0, 4}});
    check("-1111-----------");
    drag({{0, 3}, {0, 4}, {0, 5}});
    check("-11-------------");
    // Shift ties them to the one before
    drag({{0, 3}, {0, 4}}, Qt::ShiftModifier);
    check("-1122-----------");
    drag({{0, 2}}, Qt::ShiftModifier);
    check("-1222-----------");
    drag({{0, 7}, {0, 8}});
    check("-1222--11-------");
    drag({{0, 11}, {0, 10}, {0, 9}}, Qt::ShiftModifier);
    check("-1222--11222----");
    // Those already as asked: not an edit
    drag({{0, 9}, {0, 10}}, Qt::ShiftModifier);
    CHECK(stack.currentIndex() == start + int(rows.size()) - 1);
    // Alt means nothing there
    drag({{0, 14}}, Qt::AltModifier);
    check("-1222--11222--1-");
    drag({{0, 14}});
    check("-1222--11222----");

    // Over several lanes
    drag({{0, 13}, {1, 13}, {1, 14}});
    check("-1222--11222-1--");
    CHECK(s.row(1) == "-------------11-");

    for(std::size_t i = rows.size() - 1; i-- > 0;)
    {
      stack.undo();
      CHECK(s.row(0) == rows[i]);
    }
    for(std::size_t i = 1; i < rows.size(); i++)
    {
      stack.redo();
      CHECK(s.row(0) == rows[i]);
    }
  });
}

TEMPLATE_TEST_CASE(
    "The repeats of a lane are edited as its steps", "[integration][ui][gui]",
    PatternSteps, EffectSteps)
{
  in_steps<TestType>(6, [](auto& s, auto&, auto drag) {
    drag({{1, 7}});
    CHECK(s.row(1) == "-1--------------");
    drag({{1, 14}, {1, 15}}, Qt::ShiftModifier);
    CHECK(s.row(1) == "-122------------");
    drag({{1, 8}, {1, 9}});
    CHECK(s.row(1) == "-1--------------");
  });
}
