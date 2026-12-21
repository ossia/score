// The About window's tabs show their whole text
#include <core/presenter/AboutWidget.hpp>
#include <score/model/Skin.hpp>

#include <QFontInfo>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>

TEST_CASE("The About window's tabs are as wide as their text is drawn", "[integration][gui][about]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    // The fonts score ships, as the application registers them
    score::registerApplicationFonts();
    score::AboutWidget about{score::AboutWidget::defaultStyle()};
    about.show();
    score::test::settle();
    const auto tabs = about.findChildren<QWidget*>(QStringLiteral("AboutTab"));
    REQUIRE(tabs.size() >= 4);
    int spaced = 0;
    for(QWidget* tab : tabs)
    {
      const QString text = tab->accessibleName();
      INFO(text.toStdString());
      // The tabs in Montserrat, spaced: the links in Ubuntu
      if(QFontInfo{tab->font()}.family() == QStringLiteral("Montserrat"))
        spaced++;
      // The text drawn with room to spare: where its ink ends
      // Opaque, as the window is: its text may be antialiased by subpixels,
      // a column wider than on a transparent image
      QImage img{tab->width() + 40, tab->height(), QImage::Format_RGB32};
      img.fill(Qt::black);
      {
        QPainter p{&img};
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setFont(tab->font());
        p.setPen(Qt::white);
        p.drawText(img.rect(), Qt::AlignLeft | Qt::AlignVCenter, text);
      }
      int inkRight = -1;
      for(int x = 0; x < img.width(); x++)
        for(int y = 0; y < img.height(); y++)
          if((img.pixel(x, y) & 0xffffff) != 0)
            inkRight = x;
      REQUIRE(inkRight >= 0);
      CHECK(inkRight < tab->width());
      // Where the font says it reaches, whatever the antialiasing here
      CHECK(QFontMetricsF{tab->font()}.boundingRect(text).right() <= tab->width());
    }
    // Support, licenses, authors, About Qt
    CHECK(spaced >= 4);
  });
}
