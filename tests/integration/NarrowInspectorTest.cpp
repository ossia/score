// The inspector of an interval fits in a narrow panel: its names and comments
// take the width there is.

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Inspector/InspectorWidgetList.hpp>

#include <core/document/Document.hpp>

#include <QHBoxLayout>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>

TEST_CASE("The names and comments fit in a narrow panel", "[scenario][inspector][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    QWidget window;
    auto widgets = ctx.interfaces<Inspector::InspectorWidgetList>().make(
        doc->context(), {&score::test::base_interval(*doc)}, &window);
    QWidget* names{};
    for(auto w : widgets)
      for(auto c : w->findChildren<QWidget*>())
        if(c->metaObject()->className() == QByteArrayView{"Scenario::MetadataWidget"})
          names = c;
    REQUIRE(names);

    QWidget panel;
    auto* lay = new QHBoxLayout{&panel};
    lay->setContentsMargins(0, 0, 0, 0);
    lay->addWidget(names);
    CAPTURE(names->sizeHint().width());
    CHECK(panel.minimumSizeHint().width() <= 200);

    panel.resize(200, 300);
    panel.show();
    CHECK(names->width() == 200);
    panel.resize(600, 300);
    CHECK(names->width() == 600);
  });
}
