// The list of the ports of a process, in its inspector: a change of the ports only
// touches the rows of those that came, went or moved.

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessMetadata.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/widgets/ArrowButton.hpp>
#include <score/widgets/InspectorSection.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QPointer>
#include <QVBoxLayout>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <wobjectimpl.h>

#include <cstdio>
#include <memory>
#include <vector>

namespace score::test
{
class ListedPorts;
}
PROCESS_METADATA(
    , score::test::ListedPorts, "5a0d6a3c-6a0f-4d43-8a68-7e1f6a5b9c21", "ListedPorts", "Listed ports",
    Process::ProcessCategory::Other, "Test", "", "ossia team", {}, {}, {}, {},
    Process::ProcessFlags::SupportsAll)

namespace score::test
{
class ListedPorts final : public Process::ProcessModel
{
  PROCESS_METADATA_IMPL(score::test::ListedPorts)
public:
  ListedPorts(int inlets, int outlets, QObject* parent)
      : Process::ProcessModel{
            TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{12345}, "ListedPorts",
            parent}
  {
    for(int i = 0; i < inlets; i++)
      m_inlets.push_back(inlet(QStringLiteral("in %1").arg(i)));
    for(int i = 0; i < outlets; i++)
      m_outlets.push_back(outlet(QStringLiteral("out %1").arg(i)));
  }

  Process::Inlet* inlet(const QString& name)
  {
    return new Process::ValueInlet{name, Id<Process::Port>{m_last++}, this};
  }
  Process::Outlet* outlet(const QString& name)
  {
    return new Process::AudioOutlet{name, Id<Process::Port>{m_last++}, this};
  }

  using Process::ProcessModel::m_inlets;
  using Process::ProcessModel::m_outlets;

private:
  int32_t m_last{};
};
}

// It is never saved
template <>
void DataStreamReader::read(const score::test::ListedPorts&)
{
}
template <>
void DataStreamWriter::write(score::test::ListedPorts&)
{
}
template <>
void JSONReader::read(const score::test::ListedPorts&)
{
}
template <>
void JSONWriter::write(score::test::ListedPorts&)
{
}

namespace
{
using score::test::ListedPorts;

struct Listed
{
  ListedPorts process;
  QWidget window;
  Process::PortListWidget* list{};

  Listed(int inlets, int outlets, const score::DocumentContext& ctx, QObject& parent)
      : process{inlets, outlets, &parent}
  {
    process.setParent(nullptr);
    auto lay = new QVBoxLayout{&window};
    list = new Process::PortListWidget{process, ctx, &window};
    lay->addWidget(list);
    lay->addStretch(1);
    window.resize(300, 900);
    window.show();
    score::test::settle();
  }

  Inspector::Section* section(const char* name) const
  {
    return window.findChild<Inspector::Section*>(name);
  }

  Inspector::RowLabel* label(const QString& name) const
  {
    for(auto l : window.findChildren<Inspector::RowLabel*>())
      if(l->text() == name)
        return l;
    return nullptr;
  }

  //! From top to bottom
  QStringList shown(const QString& like) const
  {
    std::vector<std::pair<int, QString>> rows;
    for(auto l : window.findChildren<Inspector::RowLabel*>())
      if(l->isVisible() && l->text().startsWith(like))
        rows.emplace_back(l->mapTo(&window, QPoint{}).y(), l->text());
    std::ranges::sort(rows);
    QStringList res;
    for(auto& [y, name] : rows)
      res.push_back(name);
    return res;
  }

  //! The ports from the first one, with Tab
  QStringList tabbed() const
  {
    const auto name = [](const QWidget* w) {
      return static_cast<const Inspector::RowLabel*>(w->parentWidget())->text();
    };
    const auto is = [](const QWidget* w) {
      return w->objectName() == "PortDrawerButton" && w->isVisible();
    };
    QStringList res;
    const QWidget* first = section("PortListInputs")
                               ? section("PortListInputs")->header()
                               : section("PortListOutputs")->header();
    for(auto w = first->nextInFocusChain(); w != first; w = w->nextInFocusChain())
      if(is(w))
        res.push_back(name(w));
    return res;
  }

  score::ArrowButton* drawer(const QString& name) const
  {
    auto l = label(name);
    REQUIRE(l);
    auto b = l->findChild<score::ArrowButton*>("PortDrawerButton");
    REQUIRE(b);
    return b;
  }
};

void in_app(auto f)
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    f(*doc);
  });
}
}

TEST_CASE("The rows of the ports that stay are kept", "[inspector][ports][gui]")
{
  in_app([](score::Document& doc) {
    Listed l{6, 3, doc.context(), doc};
    REQUIRE(l.shown("in ") == QStringList{"in 0", "in 1", "in 2", "in 3", "in 4", "in 5"});
    l.drawer("in 2")->click();
    score::test::settle();
    REQUIRE(l.drawer("in 2")->arrowType() == Qt::DownArrow);
    l.section("PortListOutputs")->setExpanded(false);

    std::vector<QPointer<QWidget>> before;
    for(auto w : l.window.findChildren<QWidget*>())
      before.push_back(w);
    const auto kept = [&] {
      return ossia::all_of(before, [](const auto& w) { return !w.isNull(); });
    };
    const int height = l.section("PortListInputs")->height();

    auto& in = l.process.m_inlets;
    SECTION("the first one goes last")
    {
      std::rotate(in.begin(), in.begin() + 1, in.end());
    }
    SECTION("the last one goes first")
    {
      std::rotate(in.begin(), in.end() - 1, in.end());
    }
    SECTION("an open one moves")
    {
      std::swap(in[2], in[4]);
    }
    SECTION("all of them")
    {
      std::reverse(in.begin(), in.end());
    }
    QStringList names;
    for(auto p : in)
      names.push_back(p->name());
    l.process.inletsChanged();
    score::test::settle();
    CHECK(l.shown("in ") == names);
    CHECK(kept());
    CHECK(l.section("PortListInputs")->height() == height);
    // Open or closed as it was
    for(const auto& name : names)
    {
      INFO(name.toStdString());
      CHECK((l.drawer(name)->arrowType() == Qt::DownArrow) == (name == "in 2"));
    }
    CHECK(l.shown("out ").empty());
    CHECK(!l.section("PortListOutputs")->isExpanded());

    CHECK(l.tabbed() == names);
  });
}

TEST_CASE("Tab goes down the lists of ports", "[inspector][ports][gui]")
{
  in_app([](score::Document& doc) {
    Listed l{2, 2, doc.context(), doc};
    REQUIRE(l.tabbed() == QStringList{"in 0", "in 1", "out 0", "out 1"});

    l.process.m_inlets.push_back(l.process.inlet("in last"));
    l.process.inletsChanged();
    score::test::settle();
    CHECK(l.tabbed() == QStringList{"in 0", "in 1", "in last", "out 0", "out 1"});

    l.process.m_outlets.push_back(l.process.outlet("out last"));
    l.process.outletsChanged();
    score::test::settle();
    CHECK(
        l.tabbed()
        == QStringList{"in 0", "in 1", "in last", "out 0", "out 1", "out last"});

    // The inputs go and come back, over the outputs
    const auto in = std::exchange(l.process.m_inlets, {});
    l.process.inletsChanged();
    score::test::settle();
    CHECK(l.tabbed() == QStringList{"out 0", "out 1", "out last"});
    l.process.m_inlets = in;
    l.process.inletsChanged();
    score::test::settle();
    CHECK(
        l.tabbed()
        == QStringList{"in 0", "in 1", "in last", "out 0", "out 1", "out last"});
    CHECK(
        l.section("PortListInputs")->header()->nextInFocusChain()
        != l.section("PortListOutputs")->header());
  });
}

TEST_CASE("The rows of a port that goes are gone at once", "[inspector][ports][gui]")
{
  in_app([](score::Document& doc) {
    Listed l{4, 2, doc.context(), doc};
    auto& in = l.process.m_inlets;
    const QPointer<QWidget> stays = l.label("in 1"), other = l.label("out 0");
    const QPointer<QWidget> goes = l.label("in 2");

    auto port = in[2];
    in.erase(in.begin() + 2);
    l.process.inletsChanged();
    CHECK(goes.isNull());
    CHECK(!stays.isNull());
    delete port;
    score::test::settle();
    CHECK(l.shown("in ") == QStringList{"in 0", "in 1", "in 3"});

    // Another one, in the place of the one that was deleted, and maybe where it was
    in.insert(in.begin() + 1, l.process.inlet("in new"));
    l.process.inletsChanged();
    score::test::settle();
    CHECK(l.shown("in ") == QStringList{"in 0", "in new", "in 1", "in 3"});

    // Replaced, before the list knows: the address can be the same
    auto old = in[1];
    delete old;
    in[1] = l.process.inlet("in newer");
    l.process.inletsChanged();
    score::test::settle();
    CHECK(l.shown("in ") == QStringList{"in 0", "in newer", "in 1", "in 3"});
    CHECK(!stays.isNull());
    CHECK(!other.isNull());
  });
}

TEST_CASE("A section without ports goes and comes back", "[inspector][ports][gui]")
{
  in_app([](score::Document& doc) {
    Listed l{2, 2, doc.context(), doc};
    l.section("PortListInputs")->setExpanded(false);
    const auto in = std::exchange(l.process.m_inlets, {});
    const auto out = std::exchange(l.process.m_outlets, {});
    l.process.outletsChanged();
    l.process.inletsChanged();
    CHECK(!l.section("PortListInputs"));
    CHECK(!l.section("PortListOutputs"));

    l.process.m_outlets = out;
    l.process.outletsChanged();
    l.process.m_inlets = in;
    l.process.inletsChanged();
    score::test::settle();
    REQUIRE(l.section("PortListInputs"));
    REQUIRE(l.section("PortListOutputs"));
    CHECK(l.section("PortListInputs")->y() < l.section("PortListOutputs")->y());
    CHECK(l.shown("out ") == QStringList{"out 0", "out 1"});
    CHECK(!l.section("PortListInputs")->isExpanded());
    CHECK(l.section("PortListOutputs")->isExpanded());
  });
}

TEST_CASE("What a port was given without a signal is shown", "[inspector][ports][gui]")
{
  in_app([](score::Document& doc) {
    Listed l{2, 1, doc.context(), doc};
    const std::unique_ptr<Process::Inlet> from{l.process.inlet("from")};
    from->setAddress(State::AddressAccessor{*State::Address::fromString("dev:/other")});
    l.process.m_inlets[1]->loadData(from->saveData());
    l.process.inletsChanged();
    score::test::settle();
    CHECK(ossia::any_of(l.window.findChildren<QLineEdit*>(), [](auto edit) {
      return edit->text().contains("dev:/other");
    }));
  });
}

TEST_CASE("Cost of moving a port", "[.benchmark][inspector][ports][gui]")
{
  in_app([](score::Document& doc) {
    constexpr int ports = 50;
    Listed l{ports, ports, doc.context(), doc};
    const auto run = [&](const char* what, bool loop) {
      std::vector<double> all;
      for(int i = 0; i < 40; i++)
      {
        auto& in = l.process.m_inlets;
        auto& out = l.process.m_outlets;
        const int from = (i * 7) % ports, to = (i * 13) % ports;
        QElapsedTimer t;
        t.start();
        const auto move = [&](auto& ps) {
          auto p = ps[from];
          ps.erase(ps.begin() + from);
          ps.insert(ps.begin() + to, p);
        };
        move(in);
        l.process.inletsChanged();
        move(out);
        l.process.outletsChanged();
        if(loop)
          QApplication::processEvents();
        all.push_back(t.nsecsElapsed() / 1e6);
      }
      const auto median = [](std::vector<double> v) {
        std::ranges::sort(v);
        return v[v.size() / 2];
      };
      std::printf(
          "BENCH %s: median %.3f ms, first five %.3f ms, last five %.3f ms\n", what,
          median(all), median({all.begin(), all.begin() + 5}),
          median({all.end() - 5, all.end()}));
      std::fflush(stdout);
    };
    run("40 moves, the event loop after each", true);
    run("40 moves, no event loop between", false);
    QElapsedTimer t;
    t.start();
    QApplication::processEvents();
    std::printf("BENCH the event loop after them: %.3f ms\n", t.nsecsElapsed() / 1e6);
    std::fflush(stdout);
  });
}
