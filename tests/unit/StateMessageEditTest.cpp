// Editing the messages of a state through the views of its inspector.
//
// StateModel::sig_statesUpdated -- what the execution component listens to in
// order to push the new messages to the running graph -- is emitted once for each
// change of the model: its reset, or the values that were replaced in place.

#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/State/RemoveMessageNodes.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/DialogWidget/MessageTreeView.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemDelegate.hpp>
#include <Scenario/Document/State/ItemModel/MessageRows.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <State/MessageListSerialization.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/tree/TreeNode.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Project.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QAbstractItemModel>
#include <QAction>
#include <QCoreApplication>
#include <QImage>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QMimeData>
#include <QPersistentModelIndex>
#include <QScrollBar>
#include <QTreeView>

#include <functional>
#include <memory>

#include <catch2/catch_all.hpp>

namespace
{
using Scenario::MessageItemModel;

//! The scenario the empty document starts with, inside the base interval.
Scenario::ProcessModel& base_scenario(score::Document& doc)
{
  auto& itv = score::test::base_interval(doc);
  for(auto& proc : itv.processes)
    if(auto* s = qobject_cast<Scenario::ProcessModel*>(&proc))
      return *s;
  FAIL("no scenario in the base interval");
  throw;
}

Scenario::StateModel& some_state(score::Document& doc)
{
  auto& scenar = base_scenario(doc);
  REQUIRE(scenar.states.size() > 0);
  return *scenar.states.begin();
}

void addMessage(score::Document& doc, Scenario::StateModel& st, const char* addr, float v)
{
  State::Message m;
  m.address = State::AddressAccessor{State::Address::fromString(addr).value()};
  m.value = v;
  CommandDispatcher<>{doc.context().commandStack}
      .submit<Scenario::Command::AddMessagesToState>(st, State::MessageList{m});
}

//! Depth-first walk to the first index whose node actually carries a value.
QModelIndex firstValued(const MessageItemModel& m, QModelIndex parent = {})
{
  for(int i = 0; i < m.rowCount(parent); i++)
  {
    auto idx = m.index(i, 0, parent);
    const auto& n = m.nodeFromModelIndex(idx);
    if(n.hasValue())
      return idx;
    if(auto sub = firstValued(m, idx); sub.isValid())
      return sub;
  }
  return {};
}

//! Catches the qWarning() Qt prints on an unbalanced reset.
struct WarningCatcher
{
  static inline QStringList messages;
  static inline QtMessageHandler previous{};

  WarningCatcher()
  {
    messages.clear();
    previous = qInstallMessageHandler(
        [](QtMsgType t, const QMessageLogContext& c, const QString& msg) {
      if(t == QtWarningMsg || t == QtCriticalMsg)
        messages.push_back(msg);
      if(previous)
        previous(t, c, msg);
    });
  }
  ~WarningCatcher() { qInstallMessageHandler(previous); }
};
}

TEST_CASE("editing a state message keeps its resets balanced")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    auto& st = some_state(*doc);
    auto& model = st.messages();

    addMessage(*doc, st, "dev:/a/b", 0.25f);

    auto idx = firstValued(model);
    REQUIRE(idx.isValid());
    auto valueIdx = model.index(idx.row(), (int)MessageItemModel::Column::Value,
                                idx.parent());

    int aboutTo{}, done{}, changed{}, updated{};
    QObject::connect(
        &model, &QAbstractItemModel::modelAboutToBeReset, &model, [&] { aboutTo++; });
    QObject::connect(&model, &QAbstractItemModel::modelReset, &model, [&] { done++; });
    QObject::connect(&model, &QAbstractItemModel::dataChanged, &model, [&] { changed++; });
    QObject::connect(
        &st, &Scenario::StateModel::sig_statesUpdated, &st, [&] { updated++; });

    WarningCatcher warnings;
    REQUIRE(model.setData(valueIdx, QVariant::fromValue(0.75), Qt::EditRole));

    // The addresses are the same: only this value is told to the views, and the
    // execution is told once.
    CHECK(aboutTo == 0);
    CHECK(done == 0);
    CHECK(changed == 1);
    CHECK(updated == 1);

    for(const auto& w : WarningCatcher::messages)
      INFO("qWarning: " << w.toStdString());
    CHECK_FALSE(
        WarningCatcher::messages.filter("without calling endResetModel").size() > 0);

    // ... and the edit actually landed.
    const auto& n = model.nodeFromModelIndex(idx);
    REQUIRE(n.hasValue());
    CHECK(ossia::convert<float>(*n.value()) == Catch::Approx(0.75));
  });
}

TEST_CASE("renaming a state message keeps its resets balanced")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    auto& st = some_state(*doc);
    auto& model = st.messages();

    addMessage(*doc, st, "dev:/a/b", 0.25f);

    auto idx = firstValued(model);
    REQUIRE(idx.isValid());

    int aboutTo{}, done{};
    QObject::connect(
        &model, &QAbstractItemModel::modelAboutToBeReset, &model, [&] { aboutTo++; });
    QObject::connect(&model, &QAbstractItemModel::modelReset, &model, [&] { done++; });

    WarningCatcher warnings;
    REQUIRE(model.setData(idx, QStringLiteral("c"), Qt::EditRole));

    // The node is the same one
    CHECK(aboutTo == 0);
    CHECK(done == 0);
    CHECK(idx.data().toString() == "c");
    CHECK_FALSE(
        WarningCatcher::messages.filter("without calling endResetModel").size() > 0);
  });
}

// Dropping a .cues file or a message list on the tree goes through the same
// shape.
TEST_CASE("dropping messages on a state keeps its resets balanced")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    auto& st = some_state(*doc);
    auto& model = st.messages();

    int aboutTo{}, done{}, updated{};
    QObject::connect(
        &model, &QAbstractItemModel::modelAboutToBeReset, &model, [&] { aboutTo++; });
    QObject::connect(&model, &QAbstractItemModel::modelReset, &model, [&] { done++; });
    QObject::connect(
        &st, &Scenario::StateModel::sig_statesUpdated, &st, [&] { updated++; });

    WarningCatcher warnings;
    addMessage(*doc, st, "dev:/a/b", 0.25f);

    CHECK(aboutTo == 1);
    CHECK(done == 1);
    CHECK(updated == 1);
    CHECK_FALSE(
        WarningCatcher::messages.filter("without calling endResetModel").size() > 0);
  });
}

// Removing a message was bound to Backspace only, so the Del key -- the one
// every other tree in the application answers to -- did nothing.
TEST_CASE("the state message tree removes on both Backspace and Del")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    auto& st = some_state(*doc);
    addMessage(*doc, st, "dev:/a/b", 0.25f);

    Scenario::MessageTreeView view{st, nullptr};

    QAction* remove{};
    for(auto* a : view.actions())
      if(a->text().contains("Remove"))
        remove = a;
    REQUIRE(remove);

    const auto keys = remove->shortcuts();
    CHECK(keys.contains(QKeySequence{Qt::Key_Backspace}));
    CHECK(keys.contains(QKeySequence{Qt::Key_Delete}));
  });
}

TEST_CASE("removing a selected message takes it out of the state")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    auto& st = some_state(*doc);
    auto& model = st.messages();
    addMessage(*doc, st, "dev:/a/b", 0.25f);
    REQUIRE(firstValued(model).isValid());

    Scenario::MessageTreeView view{st, nullptr};
    view.selectionModel()->select(
        view.rows().mapFromSource(firstValued(model)),
        QItemSelectionModel::Select | QItemSelectionModel::Rows);
    view.removeSelected();

    CHECK_FALSE(firstValued(model).isValid());
  });
}

TEST_CASE("removing a message keeps a parent that has a value")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    auto& st = some_state(*doc);
    auto& model = st.messages();
    addMessage(*doc, st, "dev:/a", 1.f);
    addMessage(*doc, st, "dev:/a/b/c", 2.f);

    const auto* c = Process::try_getNodeFromAddress(
        model.rootNode(), State::parseAddressAccessor("dev:/a/b/c").value());
    REQUIRE(c);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::RemoveMessageNodes{st, {c}});
    const auto left = Process::flatten(model.rootNode());
    REQUIRE(left.size() == 1);
    CHECK(left[0].address.toString() == "dev:/a");
    doc->commandStack().undo();
    CHECK(Process::flatten(model.rootNode()).size() == 2);
  });
}

TEST_CASE("the device of the messages of a state can be renamed")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    auto& st = some_state(*doc);
    auto& model = st.messages();
    addMessage(*doc, st, "dev:/a", 1.f);
    REQUIRE(model.setData(model.index(0, 0, {}), QStringLiteral("other"), Qt::EditRole));
    const auto messages = Process::flatten(model.rootNode());
    REQUIRE(messages.size() == 1);
    CHECK(messages[0].address.toString() == "other:/a");
    doc->commandStack().undo();
    CHECK(Process::flatten(model.rootNode())[0].address.toString() == "dev:/a");
  });
}

namespace
{
using Scenario::MessageRows;
using Scenario::MessageTreeView;

struct MessagesFixture
{
  score::Document& doc;
  Scenario::StateModel& state = some_state(doc);
  MessageItemModel& model = state.messages();

  void add(const std::vector<std::pair<const char*, ossia::value>>& messages)
  {
    State::MessageList list;
    for(const auto& [address, value] : messages)
      list.push_back(
          {State::parseAddressAccessor(QString::fromUtf8(address)).value(), value});
    CommandDispatcher<>{doc.context().commandStack}.submit(
        new Scenario::Command::AddMessagesToState{state, list});
  }
  int steps() const { return doc.commandStack().currentIndex(); }
  void undo() { doc.commandStack().undo(); }
  void redo() { doc.commandStack().redo(); }
};

//! "  stage/front = 3", indented by level
QStringList textOf(const QAbstractItemModel& m, const QModelIndex& parent = {}, int level = 0)
{
  QStringList res;
  for(int i = 0; i < m.rowCount(parent); i++)
  {
    const auto idx = m.index(i, 0, parent);
    CHECK(idx.parent() == parent);
    CHECK(idx.row() == i);
    CHECK(idx.siblingAtColumn(1).parent() == parent);
    const auto value = idx.siblingAtColumn(1).data();
    res += QString(level * 2, ' ') + idx.data().toString()
           + (value.isValid() ? " = " + value.toString() : QString{});
    res += textOf(m, idx, level + 1);
  }
  return res;
}

QModelIndex rowOf(const QAbstractItemModel& m, const QString& text, const QModelIndex& parent = {})
{
  for(int i = 0; i < m.rowCount(parent); i++)
  {
    const auto idx = m.index(i, 0, parent);
    if(idx.data().toString() == text)
      return idx;
    if(const auto sub = rowOf(m, text, idx); sub.isValid())
      return sub;
  }
  return {};
}

void select(MessageTreeView& view, const QStringList& rows)
{
  view.selectionModel()->clear();
  for(const auto& text : rows)
  {
    const auto idx = rowOf(view.rows(), text);
    INFO(text.toStdString());
    REQUIRE(idx.isValid());
    view.selectionModel()->select(
        idx, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  }
}

QStringList selectedIn(const MessageTreeView& view)
{
  QStringList res;
  for(const auto& idx : view.selectionModel()->selectedRows())
    res += idx.data().toString();
  res.sort();
  return res;
}

template <typename F>
void withMessages(F f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    MessagesFixture fixture{*doc};
    f(fixture);
  });
}

const std::vector<std::pair<const char*, ossia::value>> mixed{
    {"lights:/stage/front/spot.0/intensity", 1},
    {"lights:/stage/front/spot.1/intensity", 2},
    {"lights:/stage/front/spot.1", 3},
    {"sound:/mixer", 4},
    {"sound:/mixer/bus/main/volume", 5},
    {"video:/a/b/c/d/e/f/g/h/i/j", 6}};
}

TEST_CASE("Messages as a tree: parents with nothing of their own share a row", "[messages]")
{
  withMessages([](MessagesFixture& f) {
    f.add(mixed);
    Scenario::MessageTreeRows tree{f.model, nullptr};
    CHECK(
        textOf(tree)
        == QStringList{
            "lights:/stage/front", "  spot.0/intensity = 1", "  spot.1 = 3",
            "    intensity = 2", "sound:/mixer = 4", "  bus/main/volume = 5",
            "video:/a/b/c/d/e/f/g/h/i/j = 6"});
    Scenario::MessageListRows list{f.model, nullptr};
    CHECK(
        textOf(list)
        == QStringList{
            "lights:/stage/front/spot.0/intensity = 1", "lights:/stage/front/spot.1 = 3",
            "lights:/stage/front/spot.1/intensity = 2", "sound:/mixer = 4",
            "sound:/mixer/bus/main/volume = 5", "video:/a/b/c/d/e/f/g/h/i/j = 6"});
    CHECK(
        rowOf(tree, "spot.0/intensity").data(Qt::ToolTipRole).toString().section('\n', 0, 0)
        == "lights:/stage/front/spot.0/intensity");

    // Of each node: to the source and back
    for(const MessageRows* rows : {(const MessageRows*)&tree, (const MessageRows*)&list})
    {
      const std::function<void(const QModelIndex&)> check = [&](const QModelIndex& parent) {
        for(int i = 0; i < rows->rowCount(parent); i++)
        {
          const auto idx = rows->index(i, 1, parent);
          const auto source = rows->mapToSource(idx);
          CHECK(source == f.model.index(source.row(), 1, source.parent()));
          CHECK(rows->mapFromSource(source) == idx);
          check(idx.siblingAtColumn(0));
        }
      };
      check({});
    }

    // Each level has a value: each has its row
    f.undo();
    std::vector<std::pair<const char*, ossia::value>> chain;
    std::vector<std::string> addresses;
    addresses.reserve(10);
    std::string address = "dev:";
    QStringList expected;
    for(char c = 'a'; c <= 'j'; c++)
    {
      address += std::string{"/"} + c;
      chain.emplace_back(addresses.emplace_back(address).c_str(), int(c - 'a'));
      expected += QString((c - 'a') * 2, ' ') + (c == 'a' ? "dev:/" : "") + c
                  + QStringLiteral(" = %1").arg(c - 'a');
    }
    f.add(chain);
    CHECK(textOf(tree) == expected);
  });
}

TEST_CASE("Only the values that change are told to the views", "[messages]")
{
  withMessages([](MessagesFixture& f) {
    f.add(mixed);
    MessageTreeView tree{f.state, nullptr};
    MessageTreeView list{f.state, nullptr, MessageTreeView::Look::List};
    int resets = 0, updated = 0;
    QStringList changed;
    QObject::connect(
        &f.state, &Scenario::StateModel::sig_statesUpdated, &tree, [&] { updated++; });
    for(auto* view : {&tree, &list})
    {
      QObject::connect(
          &view->rows(), &QAbstractItemModel::modelReset, view, [&] { resets++; });
      QObject::connect(
          &view->rows(), &QAbstractItemModel::dataChanged, view,
          [&](const QModelIndex& from, const QModelIndex& to) {
        for(int i = from.row(); i <= to.row(); i++)
          changed += from.sibling(i, 0).data().toString();
      });
    }

    // Edited in place, where the row has several names and where it has a tree below
    const QPersistentModelIndex value
        = rowOf(tree.rows(), "bus/main/volume").siblingAtColumn(1);
    const int steps = f.steps();
    REQUIRE(tree.model()->setData(value, QVariant::fromValue(ossia::value{50}), Qt::EditRole));
    CHECK(f.steps() == steps + 1);
    CHECK(value.data().toInt() == 50);
    CHECK(changed == QStringList{"bus/main/volume", "sound:/mixer/bus/main/volume"});
    CHECK(updated == 1);

    changed.clear();
    f.add({{"lights:/stage/front/spot.1", 30}, {"lights:/stage/front/spot.0/intensity", 1}});
    CHECK(changed == QStringList{"spot.1", "lights:/stage/front/spot.1"});
    CHECK(updated == 2);
    f.undo();
    f.undo();
    CHECK(value.data().toInt() == 5);
    CHECK(resets == 0);
    CHECK(updated == 4);

    // Another address
    f.add({{"sound:/mixer/mute", true}});
    CHECK(resets == 2);
    CHECK(rowOf(tree.rows(), "bus/main/volume").isValid());
  });
}

TEST_CASE("Only the values that change are told to the views", "[messages]")
{
  withMessages([](MessagesFixture& f) {
    f.add(mixed);
    MessageTreeView tree{f.state, nullptr};
    MessageTreeView list{f.state, nullptr, MessageTreeView::Look::List};
    int resets = 0, updated = 0;
    QStringList changed;
    QObject::connect(
        &f.state, &Scenario::StateModel::sig_statesUpdated, &tree, [&] { updated++; });
    for(auto* view : {&tree, &list})
    {
      QObject::connect(
          &view->rows(), &QAbstractItemModel::modelReset, view, [&] { resets++; });
      QObject::connect(
          &view->rows(), &QAbstractItemModel::dataChanged, view,
          [&](const QModelIndex& from, const QModelIndex& to) {
        for(int i = from.row(); i <= to.row(); i++)
          changed += from.sibling(i, 0).data().toString();
      });
    }

    // Edited in place, where the row has several names and where it has a tree below
    const QPersistentModelIndex value
        = rowOf(tree.rows(), "bus/main/volume").siblingAtColumn(1);
    const int steps = f.steps();
    REQUIRE(tree.model()->setData(value, QVariant::fromValue(ossia::value{50}), Qt::EditRole));
    CHECK(f.steps() == steps + 1);
    CHECK(value.data().toInt() == 50);
    CHECK(changed == QStringList{"bus/main/volume", "sound:/mixer/bus/main/volume"});
    CHECK(updated == 1);

    changed.clear();
    f.add({{"lights:/stage/front/spot.1", 30}, {"lights:/stage/front/spot.0/intensity", 1}});
    CHECK(changed == QStringList{"spot.1", "lights:/stage/front/spot.1"});
    CHECK(updated == 2);
    f.undo();
    f.undo();
    CHECK(value.data().toInt() == 5);
    CHECK(resets == 0);
    CHECK(updated == 4);

    // Another address
    f.add({{"sound:/mixer/mute", true}});
    CHECK(resets == 2);
    CHECK(rowOf(tree.rows(), "bus/main/volume").isValid());
  });
}

TEST_CASE("The rows of the messages alternate in dark and light skins", "[messages]")
{
  withMessages([](MessagesFixture& f) {
    f.add(mixed);
    // Give each level of the ten-deep video address its own row.
    f.add({{"video:/a", 1}, {"video:/a/b", 2}, {"video:/a/b/c", 3},
           {"video:/a/b/c/d", 4}, {"video:/a/b/c/d/e", 5}, {"video:/a/b/c/d/e/f", 6},
           {"video:/a/b/c/d/e/f/g", 7}, {"video:/a/b/c/d/e/f/g/h", 8},
           {"video:/a/b/c/d/e/f/g/h/i", 9}});
    for(const auto look : {MessageTreeView::Look::Tree, MessageTreeView::Look::List})
      for(const auto& [base, text] :
          {std::pair{QColor{34, 34, 34}, QColor{240, 240, 240}},
           std::pair{QColor{238, 232, 213}, QColor{0, 43, 54}}})
      {
        CAPTURE(look, base.name().toStdString());
        score::ApplicationStyle style;
        MessageTreeView view{f.state, nullptr, look};
        QPalette palette = view.palette();
        palette.setColor(QPalette::Base, base);
        palette.setColor(QPalette::AlternateBase, base);
        palette.setColor(QPalette::Text, text);
        view.setPalette(palette);
        view.resize(500, 600);
        view.show();
        QCoreApplication::processEvents();
        // The current row gets a focus overlay in some styles.
        view.clearFocus();
        REQUIRE_FALSE(view.hasFocus());
        REQUIRE_FALSE(view.selectionModel()->hasSelection());

        const auto ground = [&](const QImage& image, const QModelIndex& index) {
          const auto y = view.visualRect(index).center().y() * image.devicePixelRatio();
          REQUIRE(y >= 0);
          REQUIRE(y < image.height());
          return image.pixelColor(image.width() - 3, int(y));
        };
        const auto first = view.model()->index(0, 0);
        const auto second = view.indexBelow(first);
        REQUIRE(second.isValid());
        const auto image = view.viewport()->grab().toImage();
        const auto alternate = ground(image, second);
        const double contrast = score::contrast(base, alternate);
        CHECK(contrast >= 1.08);
        CHECK(contrast < 1.25);
        int row = 0;
        for(auto index = first; index.isValid(); index = view.indexBelow(index), ++row)
          CHECK(ground(image, index) == (row % 2 ? alternate : base));
        CHECK(row == (look == MessageTreeView::Look::Tree ? 16 : 15));

        view.setStyle(&style);
        view.setCurrentIndex(second);
        REQUIRE(view.selectionModel()->isSelected(second));
        const auto selected = view.viewport()->grab().toImage();
        CHECK(ground(selected, first) == base);
        CHECK(ground(selected, second).rgb() == score::selection(palette, base).fill.rgb());
        CHECK(ground(selected, view.indexBelow(second)) == base);

        const auto address = second.data().toString();
        const int steps = f.steps();
        view.activateWindow();
        view.setFocus();
        REQUIRE(score::test::wait_until([&] { return view.hasFocus(); }));
        score::test::keyClick(view, Qt::Key_Delete);
        REQUIRE(f.steps() == steps + 1);
        CHECK_FALSE(rowOf(view.rows(), address).isValid());
        f.undo();
        CHECK(rowOf(view.rows(), address).isValid());
      }
  });
}

TEST_CASE("Folding, selection and place are kept when addresses come and go", "[messages]")
{
  withMessages([](MessagesFixture& f) {
    f.add(mixed);
    std::vector<std::string> names;
    names.reserve(60);
    std::vector<std::pair<const char*, ossia::value>> many;
    for(int i = 0; i < 60; i++)
      many.emplace_back(names.emplace_back("video:/list/n" + std::to_string(i)).c_str(), i);
    f.add(many);

    MessageTreeView view{f.state, nullptr};
    view.resize(300, 200);
    view.show();
    score::test::settle();
    view.collapse(rowOf(view.rows(), "spot.1"));
    view.collapse(rowOf(view.rows(), "lights:/stage/front"));
    select(view, {"bus/main/volume", "n3"});
    view.selectionModel()->setCurrentIndex(
        rowOf(view.rows(), "n3"), QItemSelectionModel::NoUpdate);
    view.verticalScrollBar()->setValue(view.verticalScrollBar()->maximum() / 2);
    const int place = view.verticalScrollBar()->value();
    REQUIRE(place > 0);

    const auto check = [&] {
      score::test::settle();
      CHECK_FALSE(view.isExpanded(rowOf(view.rows(), "lights:/stage/front")));
      CHECK(view.isExpanded(rowOf(view.rows(), "sound:/mixer")));
      CHECK(selectedIn(view) == QStringList{"bus/main/volume", "n3"});
      CHECK(view.currentIndex().data().toString() == "n3");
      CHECK(view.verticalScrollBar()->value() == place);
    };
    f.add({{"video:/list/zz", 1}});
    check();
    f.undo();
    check();
    f.redo();
    check();
    // What was folded in it still is
    view.expand(rowOf(view.rows(), "lights:/stage/front"));
    CHECK_FALSE(view.isExpanded(rowOf(view.rows(), "spot.1")));
  });
}

TEST_CASE("Any name of a row can be edited", "[messages]")
{
  withMessages([](MessagesFixture& f) {
    f.add(mixed);
    MessageTreeView tree{f.state, nullptr};
    MessageTreeView list{f.state, nullptr, MessageTreeView::Look::List};
    const auto before = textOf(tree.rows());
    const int steps = f.steps();
    const auto edit = [&](MessageTreeView& view, const char* row, const char* text) {
      const auto idx = rowOf(view.rows(), row);
      REQUIRE(idx.isValid());
      return view.model()->setData(idx, QString{text}, Qt::EditRole);
    };

    // Several at once, in one step, for all that is below
    CHECK(rowOf(tree.rows(), "lights:/stage/front").data(Qt::EditRole) == "lights:/stage/front");
    CHECK(edit(tree, "lights:/stage/front", "lamps:/stage/back"));
    CHECK(f.steps() == steps + 1);
    CHECK(rowOf(list.rows(), "lamps:/stage/back/spot.1/intensity").isValid());
    CHECK(rowOf(list.rows(), "lamps:/stage/back/spot.0/intensity").isValid());
    f.undo();
    CHECK(textOf(tree.rows()) == before);

    // The rows stay the same ones: selected, and folded
    select(tree, {"spot.1"});
    select(list, {"lights:/stage/front/spot.1"});
    tree.collapse(rowOf(tree.rows(), "spot.1"));
    CHECK(edit(tree, "spot.1", "spot.9"));
    CHECK(selectedIn(tree) == QStringList{"spot.9"});
    CHECK(selectedIn(list) == QStringList{"lights:/stage/front/spot.9"});
    CHECK_FALSE(tree.isExpanded(rowOf(tree.rows(), "spot.9")));
    f.undo();
    CHECK(selectedIn(tree) == QStringList{"spot.1"});
    CHECK(selectedIn(list) == QStringList{"lights:/stage/front/spot.1"});
    CHECK_FALSE(tree.isExpanded(rowOf(tree.rows(), "spot.1")));

    CHECK(edit(tree, "bus/main/volume", "bus/main/gain"));
    CHECK(rowOf(list.rows(), "sound:/mixer/bus/main/gain").isValid());
    f.undo();
    CHECK(rowOf(list.rows(), "sound:/mixer/bus/main/volume").data(Qt::EditRole) == "volume");
    CHECK(edit(list, "sound:/mixer/bus/main/volume", "gain"));
    CHECK(rowOf(tree.rows(), "bus/main/gain").isValid());
    f.undo();

    // Nothing to do, or not the same names
    for(const char* text : {"bus/main/volume", "main/volume", "bus//volume", ""})
    {
      INFO(text);
      CHECK_FALSE(edit(tree, "bus/main/volume", text));
    }
    CHECK(f.steps() == steps);
    CHECK(textOf(tree.rows()) == before);
  });
}

TEST_CASE("A row is removed with what is below it, or only its value", "[messages]")
{
  withMessages([](MessagesFixture& f) {
    f.add(mixed);
    MessageTreeView view{f.state, nullptr};
    MessageTreeView list{f.state, nullptr, MessageTreeView::Look::List};
    const auto before = textOf(view.rows());
    const int steps = f.steps();
    const auto undone = [&] {
      CHECK(f.steps() == steps + 1);
      f.undo();
      CHECK(textOf(view.rows()) == before);
    };

    select(view, {"spot.1"});
    view.removeSelected();
    CHECK(textOf(view.rows()).first() == "lights:/stage/front/spot.0/intensity = 1");
    undone();

    select(view, {"spot.1"});
    view.removeValues();
    CHECK(
        textOf(view.rows()).mid(0, 3)
        == QStringList{
            "lights:/stage/front", "  spot.0/intensity = 1", "  spot.1/intensity = 2"});
    undone();

    // Several, one under another
    select(view, {"spot.1", "intensity", "bus/main/volume"});
    view.removeSelected();
    CHECK(
        textOf(view.rows())
        == QStringList{
            "lights:/stage/front/spot.0/intensity = 1", "sound:/mixer = 4",
            "video:/a/b/c/d/e/f/g/h/i/j = 6"});
    undone();

    // There a row is one message: those below it stay
    select(list, {"sound:/mixer", "video:/a/b/c/d/e/f/g/h/i/j"});
    list.removeSelected();
    CHECK(
        textOf(list.rows())
        == QStringList{
            "lights:/stage/front/spot.0/intensity = 1", "lights:/stage/front/spot.1 = 3",
            "lights:/stage/front/spot.1/intensity = 2",
            "sound:/mixer/bus/main/volume = 5"});
    undone();

    view.selectionModel()->clear();
    view.removeSelected();
    view.removeValues();
    CHECK(f.steps() == steps);
  });
}

TEST_CASE("Rows are dragged with what is below them, and dropped", "[messages]")
{
  withMessages([](MessagesFixture& f) {
    f.add(mixed);
    MessageTreeView view{f.state, nullptr};
    auto& rows = view.rows();
    const auto before = textOf(rows);
    const std::unique_ptr<QMimeData> mime{rows.mimeData(
        {rowOf(rows, "spot.1"), rowOf(rows, "spot.1").siblingAtColumn(1),
         rowOf(rows, "bus/main/volume")})};
    REQUIRE(mime);
    const State::MessageList messages
        = Mime<State::MessageList>::Deserializer{*mime}.deserialize();
    CHECK(messages.size() == 3);

    select(view, {"lights:/stage/front", "sound:/mixer"});
    view.removeSelected();
    CHECK(textOf(rows).size() == 1);
    CHECK(rows.canDropMimeData(mime.get(), Qt::CopyAction, -1, -1, {}));
    view.model()->dropMimeData(mime.get(), Qt::CopyAction, -1, -1, rows.index(0, 0, {}));
    CHECK(
        textOf(rows)
        == QStringList{
            "video:/a/b/c/d/e/f/g/h/i/j = 6", "lights:/stage/front/spot.1 = 3",
            "  intensity = 2", "sound:/mixer/bus/main/volume = 5"});
  });
}

TEST_CASE("The end of an address stays, the furthest parents go first", "[messages]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const QFontMetrics fm{QApplication::font()};
    const QString all = "stage/front/spot.0/";
    const auto shortened = [&](const QString& fits) {
      return Scenario::shortenedParents(all, fm, fm.horizontalAdvance(fits));
    };
    CHECK(shortened(all) == all);
    CHECK(shortened(QStringLiteral("…/front/spot.0/")) == QStringLiteral("…/front/spot.0/"));
    CHECK(shortened(QStringLiteral("…/spot.0/")) == QStringLiteral("…/spot.0/"));
    CHECK(shortened(QStringLiteral("…/")) == QStringLiteral("…/"));
    CHECK(Scenario::shortenedParents(all, fm, 1).isEmpty());
  });
}
