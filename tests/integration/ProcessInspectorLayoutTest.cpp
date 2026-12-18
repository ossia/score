// The inspector of a process, as the inspector panel shows it, at a narrow, a
// default and a wide width and at a short and a tall height: its rows never
// overlap, none is crushed below its minimum or stretched taller than it asks
// to be, and the list of ports can always be reached, also under a process
// with long sections of its own.

#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/Process.hpp>

#include <Inspector/InspectorWidgetList.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/widgets/CollapsibleSection.hpp>

#include <core/document/Document.hpp>

#include <QAbstractButton>
#include <QFile>
#include <QFormLayout>
#include <QLayout>
#include <QPointer>
#include <QScrollArea>
#include <QSpacerItem>
#include <QTemporaryDir>
#include <QVBoxLayout>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

#include <cmath>
#include <string>
#include <vector>

namespace
{
const QString datasetUuid = QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a");
const QString automationUuid = QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f");
// Nodes::LFO v3, an Avendish object with many controls
const QString lfoUuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");
const QString jsUuid = QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0");
const QString faustUuid = QStringLiteral("5354c61a-1649-4f59-b952-5c2f1b79c1bd");

const QString jsScript = QStringLiteral(R"_(import Score 1.0
Script {
  ValueInlet { id: in1; objectName: "Value In" }
  FloatSlider { id: sl; min: 10; max: 100; objectName: "Gain" }
  IntSlider { objectName: "Count"; min: 0; max: 10 }
  Toggle { objectName: "Enabled" }
  ValueOutlet { id: out1; objectName: "Value Out" }
  tick: function(token, state) { }
}
)_");

const QString faustScript = QStringLiteral(R"_(import("stdfaust.lib");
freq = hslider("freq", 440, 20, 2000, 1);
gain = hslider("gain", 0.5, 0, 1, 0.01);
cutoff = hslider("cutoff", 1000, 20, 20000, 1);
q = hslider("q", 1, 0.1, 10, 0.1);
process = os.osc(freq) * gain : fi.resonlp(cutoff, q, 1) <: _,_;
)_");

//! A process can show a row a little taller than it asks, aligned in a form
constexpr int stretchMargin = 12;

QString describe(const QWidget* w)
{
  QString s = QString::fromLatin1(w->metaObject()->className());
  if(!w->objectName().isEmpty())
    s += QStringLiteral(" '%1'").arg(w->objectName());
  for(auto p = w->parentWidget(); p; p = p->parentWidget())
    if(!p->objectName().isEmpty())
    {
      s += QStringLiteral(" in '%1'").arg(p->objectName());
      break;
    }
  return s;
}

//! A scroll area whose content ends with a spacer fills its room on purpose:
//! the room past its rows is that spacer, at the bottom.
bool fillsWithTrailingSpacer(const QWidget* w)
{
  if(!w)
    return false;
  auto sa = qobject_cast<const QScrollArea*>(w);
  if(!sa || !sa->widget() || !sa->widget()->layout())
    return false;
  auto lay = sa->widget()->layout();
  return lay->count() > 0 && lay->itemAt(lay->count() - 1)->spacerItem();
}

//! The height a layout item asks for
int asked(QLayoutItem& it)
{
  if(auto w = it.widget())
    return std::max(
        {w->sizeHint().height(), w->minimumSizeHint().height(), w->minimumHeight()});
  return std::max(it.sizeHint().height(), it.minimumSize().height());
}

QString describe(QLayoutItem& it)
{
  if(auto w = it.widget())
    return describe(w);
  return QStringLiteral("a layout");
}

/**
 * Walks the layouts under a widget. A row is an item of a vertical layout, a
 * row of a form, or a whole horizontal layout: its cells share its height, so
 * a label beside a taller field is not stretched, a row taller than all of
 * its cells ask is.
 */
struct LayoutCheck
{
  const QWidget& root;
  std::vector<std::string> overlaps;
  std::vector<std::string> stretched;
  std::vector<std::string> crushed;
  int rows{};

  void widget(QWidget* w)
  {
    if(auto l = w->layout())
      layout(*l);
    if(auto sa = qobject_cast<QScrollArea*>(w); sa && sa->widget())
      widget(sa->widget());
  }

  bool shown(QLayoutItem& it) const
  {
    if(auto w = it.widget())
      return w->isVisibleTo(&root) && !w->geometry().isEmpty();
    if(it.spacerItem())
      return false;
    return !it.isEmpty() && !it.geometry().isEmpty();
  }

  void row(std::initializer_list<QLayoutItem*> cells)
  {
    int height = 0, ask = 0;
    QString what;
    for(auto it : cells)
    {
      if(!it || !shown(*it))
        continue;
      if(fillsWithTrailingSpacer(it->widget()))
        return;
      height = std::max(height, it->geometry().height());
      ask = std::max(ask, asked(*it));
      what += describe(*it) + QStringLiteral("; ");
    }
    if(height == 0)
      return;
    rows++;
    if(height > ask + stretchMargin)
      stretched.push_back(QStringLiteral("%1%2 px for %3 asked")
                              .arg(what)
                              .arg(height)
                              .arg(ask)
                              .toStdString());
  }

  void layout(QLayout& lay)
  {
    std::vector<std::pair<QRect, QString>> items;
    for(int i = 0; i < lay.count(); i++)
    {
      auto it = lay.itemAt(i);
      if(auto w = it->widget(); w && w->isVisibleTo(&root)
                                && w->sizePolicy().verticalPolicy() != QSizePolicy::Ignored)
      {
        // A fixed or bounded height is what the widget asks for
        const int least = std::min(
            std::max(w->minimumSizeHint().height(), w->minimumHeight()),
            w->maximumHeight());
        if(w->height() < least)
          crushed.push_back(QStringLiteral("%1: %2 px for at least %3")
                                .arg(describe(w))
                                .arg(w->height())
                                .arg(least)
                                .toStdString());
      }
      if(!shown(*it))
        continue;
      items.emplace_back(it->geometry(), describe(*it));
      if(auto w = it->widget())
        widget(w);
      else if(auto l = it->layout())
        layout(*l);
    }

    if(auto form = qobject_cast<QFormLayout*>(&lay))
    {
      for(int r = 0; r < form->rowCount(); r++)
        row({form->itemAt(r, QFormLayout::LabelRole),
             form->itemAt(r, QFormLayout::FieldRole),
             form->itemAt(r, QFormLayout::SpanningRole)});
    }
    else if(auto box = qobject_cast<QBoxLayout*>(&lay);
            box
            && (box->direction() == QBoxLayout::LeftToRight
                || box->direction() == QBoxLayout::RightToLeft))
    {
      int height = 0, ask = 0;
      for(int i = 0; i < lay.count(); i++)
        if(auto it = lay.itemAt(i); shown(*it))
        {
          height = std::max(height, it->geometry().height());
          ask = std::max(ask, asked(*it));
        }
      if(height > ask + stretchMargin)
        stretched.push_back(QStringLiteral("a row of %1 items: %2 px for %3 asked")
                                .arg(lay.count())
                                .arg(height)
                                .arg(ask)
                                .toStdString());
    }
    else
    {
      for(int i = 0; i < lay.count(); i++)
        row({lay.itemAt(i)});
    }

    for(std::size_t i = 0; i < items.size(); i++)
      for(std::size_t j = i + 1; j < items.size(); j++)
        if(const auto r = items[i].first.intersected(items[j].first); !r.isEmpty())
          overlaps.push_back(QStringLiteral("%1 at y %2 and %3 at y %4")
                                 .arg(items[i].second)
                                 .arg(items[i].first.y())
                                 .arg(items[j].second)
                                 .arg(items[j].first.y())
                                 .toStdString());
  }
};

//! PortListWidget has no QObject metadata for findChild
Process::PortListWidget* portList(QWidget& root)
{
  for(auto w : root.findChildren<QWidget*>())
    if(auto p = dynamic_cast<Process::PortListWidget*>(w))
      return p;
  return nullptr;
}

QScrollArea* scrollAreaAbove(QWidget* w)
{
  for(auto p = w->parentWidget(); p; p = p->parentWidget())
    if(auto sa = qobject_cast<QScrollArea*>(p))
      return sa;
  return nullptr;
}

//! The inspector of `proc` in a widget laid out as the inspector panel lays it
struct Panel
{
  QWidget window;
  QWidget* inspector{};

  Panel(const score::GUIApplicationContext& ctx, score::Document& doc,
        Process::ProcessModel& proc, QSize size)
  {
    auto lay = new QVBoxLayout{&window};
    auto widgets = ctx.interfaces<Inspector::InspectorWidgetList>().make(
        doc.context(), {&proc}, &window);
    REQUIRE(widgets.size() == 1);
    inspector = widgets.front();
    lay->addWidget(inspector);
    // A dock is as wide as its content needs, but its height is the window's
    window.setFixedHeight(size.height());
    window.resize(size);
    window.show();
    score::test::settle();
  }
};

void checkInspector(
    const score::GUIApplicationContext& ctx, score::Document& doc,
    Process::ProcessModel& proc)
{
  for(const QSize size : {QSize{260, 640}, QSize{320, 640}, QSize{600, 640},
                          QSize{320, 360}, QSize{600, 360}})
  {
    INFO(proc.prettyName().toStdString() << " at " << size.width() << "x"
                                         << size.height());
    Panel panel{ctx, doc, proc, size};
    auto& window = panel.window;

    // As narrow as the default panel when asked to be narrower
    CHECK(window.width() <= std::max(size.width(), 320));

    // The inspector fills the panel; the rows are inside it
    LayoutCheck check{window};
    check.widget(panel.inspector);
    CHECK(check.rows > 5);
    for(const auto& o : check.overlaps)
      UNSCOPED_INFO("overlap: " << o);
    CHECK(check.overlaps.empty());
    for(const auto& s : check.stretched)
      UNSCOPED_INFO("stretched: " << s);
    CHECK(check.stretched.empty());
    for(const auto& c : check.crushed)
      UNSCOPED_INFO("crushed: " << c);
    CHECK(check.crushed.empty());

    // Nothing wider than the room it is shown in
    for(auto sa : window.findChildren<QScrollArea*>())
      if(sa->isVisibleTo(&window) && sa->widget())
        CHECK(sa->widget()->width() <= sa->viewport()->width());

    // The list of ports: there, and brought into view by its scroll area
    auto ports = portList(window);
    REQUIRE(ports);
    REQUIRE(ports->isVisibleTo(&window));
    std::vector<score::CollapsibleSection*> sections;
    for(auto name : {"PortListInputs", "PortListOutputs"})
      if(auto sec = ports->findChild<score::CollapsibleSection*>(name))
        sections.push_back(sec);
    CHECK(!sections.empty());
    for(auto sec : sections)
    {
      if(auto sa = scrollAreaAbove(sec))
        sa->ensureWidgetVisible(sec);
      score::test::settle(2);
      CHECK(sec->isVisibleTo(&window));
      CHECK(!sec->visibleRegion().isEmpty());
    }
  }
}

Process::ProcessModel* addDataset(score::Document& doc, const QString& path)
{
  auto proc = dynamic_cast<Dataset::ProcessModel*>(
      score::test::add_process(doc, datasetUuid, {}));
  REQUIRE(proc);
  Dataset::Recipe r;
  r.format = "csv";
  r.timeColumn = 0;
  CommandDispatcher<> disp{doc.context().commandStack};
  disp.submit(new Dataset::SetRecipe{*proc, r});
  disp.submit(new Dataset::SetSource{*proc, path});
  REQUIRE(score::test::wait_until(
      [&] { return proc->status() == Dataset::ProcessModel::Status::Ready; }));
  return proc;
}

QString writeCsv(const QTemporaryDir& dir, int columns, int rows)
{
  const QString path = dir.filePath(QStringLiteral("many.csv"));
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  QByteArray csv = "time";
  for(int c = 1; c < columns; c++)
    csv += ",sensor_" + QByteArray::number(c);
  csv += '\n';
  for(int r = 0; r < rows; r++)
  {
    csv += QByteArray::number(r * 0.1);
    for(int c = 1; c < columns; c++)
      csv += ',' + QByteArray::number(std::sin(r * 0.05 * c));
    csv += '\n';
  }
  f.write(csv);
  return path;
}
}

TEST_CASE(
    "process inspectors keep every row at its height and their ports reachable",
    "[integration][inspector][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    SECTION("a dataset with many columns")
    {
      auto proc = addDataset(*doc, writeCsv(dir, 24, 50));
      REQUIRE(proc->outlets().size() == 23);
      checkInspector(ctx, *doc, *proc);
    }
    SECTION("an automation")
    {
      auto proc = score::test::add_process(*doc, automationUuid, {});
      REQUIRE(proc);
      checkInspector(ctx, *doc, *proc);
    }
    SECTION("an Avendish object with many controls")
    {
      auto proc = score::test::add_process(*doc, lfoUuid, {});
      REQUIRE(proc);
      REQUIRE(proc->inlets().size() >= 8);
      checkInspector(ctx, *doc, *proc);
    }
    SECTION("a script")
    {
      auto proc = score::test::add_process(*doc, jsUuid, jsScript);
      REQUIRE(proc);
      REQUIRE(proc->inlets().size() >= 4);
      checkInspector(ctx, *doc, *proc);
    }
    SECTION("a Faust process")
    {
      auto proc = score::test::add_process(*doc, faustUuid, faustScript);
      REQUIRE(proc);
      checkInspector(ctx, *doc, *proc);
    }
  });
}

TEST_CASE(
    "a section of the port list folded by the user stays folded when the ports change",
    "[integration][inspector][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto proc = score::test::add_process(*doc, lfoUuid, {});
    REQUIRE(proc);

    Panel panel{ctx, *doc, *proc, QSize{320, 640}};
    auto ports = portList(panel.window);
    REQUIRE(ports);

    auto rowsOf = [&](const char* name) {
      return ports->findChild<QWidget*>(QString::fromLatin1(name) + "Rows");
    };
    auto sectionOf = [&](const char* name) {
      return ports->findChild<score::CollapsibleSection*>(QString::fromLatin1(name));
    };
    QPointer<score::CollapsibleSection> inputs = sectionOf("PortListInputs");
    REQUIRE(inputs);
    REQUIRE(sectionOf("PortListOutputs"));
    // The rows are the content of the section
    REQUIRE(rowsOf("PortListInputs") == inputs->content());
    REQUIRE(inputs->isExpanded());
    REQUIRE(rowsOf("PortListInputs")->isVisibleTo(&panel.window));
    const int unfolded = ports->sizeHint().height();

    inputs->header()->click();
    score::test::settle();
    CHECK(!inputs->isExpanded());
    CHECK(inputs->header()->isVisibleTo(&panel.window));
    CHECK(!rowsOf("PortListInputs")->isVisibleTo(&panel.window));
    CHECK(ports->sizeHint().height() < unfolded);
    CHECK(sectionOf("PortListOutputs")->isExpanded());
    CHECK(rowsOf("PortListOutputs")->isVisibleTo(&panel.window));

    ports->reload();
    score::test::settle();
    // Rebuilt: a new section, folded as the old one was
    CHECK(!inputs);
    REQUIRE(sectionOf("PortListInputs"));
    REQUIRE(rowsOf("PortListInputs"));
    CHECK(!sectionOf("PortListInputs")->isExpanded());
    CHECK(!rowsOf("PortListInputs")->isVisibleTo(&panel.window));
    CHECK(sectionOf("PortListOutputs")->isExpanded());
    CHECK(rowsOf("PortListOutputs")->isVisibleTo(&panel.window));

    sectionOf("PortListInputs")->header()->click();
    score::test::settle();
    CHECK(sectionOf("PortListInputs")->isExpanded());
    CHECK(rowsOf("PortListInputs")->isVisibleTo(&panel.window));
  });
}
