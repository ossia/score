// score::CollapsibleSection, the foldable section of the Multi-Window
// settings and of the process inspectors: what folds, what it reports, the
// margins of its content and the triangle of its header.

#include <score/widgets/CollapsibleSection.hpp>

#include <QFormLayout>
#include <QImage>
#include <QLabel>
#include <QVBoxLayout>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

#include <vector>

namespace
{
//! Centre of the triangle drawn in the text colour, left of the title
QPointF triangleCentre(score::FlatHeaderButton& header)
{
  QImage img{header.size(), QImage::Format_ARGB32};
  img.fill(Qt::black);
  header.render(&img, {}, {}, QWidget::DrawChildren);
  double sum = 0, x = 0, y = 0;
  for(int j = 0; j < img.height(); j++)
    for(int i = 0; i < score::FlatHeaderButton::arrowX + 8; i++)
      if(const int g = qGray(img.pixel(i, j)); g > 64)
      {
        sum += g;
        x += i * g;
        y += j * g;
      }
  REQUIRE(sum > 0);
  return {x / sum, y / sum};
}
}

TEST_CASE("A collapsible section folds its content under its header", "[widgets]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QWidget window;
    auto* lay = new QVBoxLayout{&window};
    auto* section = new score::CollapsibleSection{"Title", &window};
    auto* form = new QFormLayout;
    auto* label = new QLabel{"row"};
    form->addRow("Label", label);
    section->setContentLayout(form);
    lay->addWidget(section);
    window.show();

    REQUIRE(section->header()->text() == "Title");
    CHECK(section->header()->height() == 24);
    CHECK(section->content()->layout() == form);
    CHECK(section->content()->isAncestorOf(label));
    CHECK(section->isExpanded());
    CHECK(label->isVisible());

    std::vector<bool> reported;
    QObject::connect(
        section, &score::CollapsibleSection::expandedChanged, section,
        [&](bool b) { reported.push_back(b); });

    section->setExpanded(false);
    CHECK_FALSE(section->isExpanded());
    CHECK_FALSE(section->content()->isVisible());
    CHECK_FALSE(label->isVisible());
    CHECK(section->header()->isVisible());
    CHECK(reported == std::vector<bool>{false});

    // Nothing to report when it does not change
    section->setExpanded(false);
    CHECK(reported.size() == 1);

    // A click on the header unfolds it
    section->header()->click();
    CHECK(section->isExpanded());
    CHECK(label->isVisible());
    CHECK(reported == std::vector<bool>{false, true});

    // Only one content layout
    auto* other = new QVBoxLayout;
    section->setContentLayout(other);
    CHECK(section->content()->layout() == form);
    delete other;
  });
}

TEST_CASE("The margins of a collapsible section's content", "[widgets]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::CollapsibleSection panel{"Panel"};
    auto* a = new QVBoxLayout;
    panel.setContentLayout(a);
    CHECK(a->contentsMargins() == QMargins{10, 8, 10, 8});

    // In a column of rows: under the triangle, up to the right edge
    score::CollapsibleSection column{"Column"};
    auto* b = new QVBoxLayout;
    column.setContentLayout(b, score::CollapsibleSection::Margins::Column);
    CHECK(b->contentsMargins().left() == score::FlatHeaderButton::arrowX);
    CHECK(b->contentsMargins().right() == 0);
  });
}

TEST_CASE(
    "The header's triangle points down when expanded, right when folded", "[widgets]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::CollapsibleSection section{"Title"};
    QPalette pal;
    pal.setColor(QPalette::WindowText, Qt::white);
    pal.setColor(QPalette::Midlight, Qt::black);
    section.header()->setPalette(pal);
    section.header()->resize(200, 24);

    // Pointing down: its weight is in its upper half; pointing right: in
    // its left half
    const auto expanded = triangleCentre(*section.header());
    section.setExpanded(false);
    const auto folded = triangleCentre(*section.header());
    CHECK(expanded.y() < folded.y() - 1);
    CHECK(folded.x() < expanded.x() - 0.5);
  });
}
