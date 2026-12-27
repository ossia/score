#include "InspectorHeader.hpp"

#include <score/model/Skin.hpp>
#include <score/widgets/FormColumns.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/TextLabel.hpp>

#include <QAbstractButton>
#include <QEvent>
#include <QHBoxLayout>
#include <QPainter>
#include <QToolButton>

#include <algorithm>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Inspector::Header)
namespace Inspector
{
Header::Header(const QString& kind, QWidget* parent)
    : QWidget{parent}
    , m_icon{new QLabel{this}}
    , m_kind{new TextLabel{kind, this}}
    , m_detail{new TextLabel{this}}
    , m_buttons{new QHBoxLayout}
{
  setObjectName(QStringLiteral("InspectorHeader"));
  auto* lay = new QHBoxLayout{this};
  lay->setSpacing(score::scaledPixels(6));
  lay->addWidget(m_icon);
  lay->addWidget(m_kind);
  lay->addWidget(m_detail, 1);
  lay->addLayout(m_buttons);
  m_buttons->setContentsMargins(0, 0, 0, 0);
  m_buttons->setSpacing(0);
  m_icon->hide();

  // The width goes to the buttons first: the type is elided in what is left
  m_detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  score::onSkinChange(this, [this] {
    layout()->setContentsMargins(sideMargin(), 0, score::scaledPixels(4), 0);
    setFixedHeight(score::scaledPixels(32));
    auto f = font();
    f.setBold(true);
    m_kind->setFont(f);
    setIcon(m_pixmaps);
  });
}

Header::~Header() = default;

void Header::setIcon(const QIcon& icon)
{
  m_pixmaps = icon;
  m_icon->setVisible(!icon.isNull());
  if(!icon.isNull())
    m_icon->setPixmap(icon.pixmap(score::scaledIcon(16), devicePixelRatioF()));
}

void Header::setKind(const QString& kind)
{
  m_kind->setText(kind);
}

void Header::setDetail(const QString& detail)
{
  m_detailText = detail;
  m_detail->setToolTip(detail);
  layoutButtons();
}

QToolButton* Header::makeScriptableButton(QWidget* parent)
{
  auto* b = new QToolButton{parent};
  b->setObjectName(QStringLiteral("Scriptable"));
  b->setIcon(makeIcons(
      QStringLiteral(":/icons/scriptable_on.png"),
      QStringLiteral(":/icons/scriptable_hover.png"),
      QStringLiteral(":/icons/scriptable_off.png"),
      QStringLiteral(":/icons/scriptable_off.png")));
  b->setAutoRaise(true);
  b->setCheckable(true);
  score::setSkinIconSize(b, 28);
  return b;
}

QSize Header::minimumSizeHint() const
{
  return {score::scaledPixels(120), height()};
}

bool Header::event(QEvent* event)
{
  // A button was added, shown or hidden
  if(event->type() == QEvent::LayoutRequest)
    layoutButtons();
  return QWidget::event(event);
}

void Header::resizeEvent(QResizeEvent* event)
{
  QWidget::resizeEvent(event);
  layoutButtons();
}

void Header::layoutButtons()
{
  int count = 0;
  for(int i = 0; i < m_buttons->count(); i++)
    if(const auto* w = m_buttons->itemAt(i)->widget(); w && !w->isHidden())
      count++;

  const int taken = sideMargin() + score::scaledPixels(4 + 16 + 3 * 6)
                    + m_kind->sizeHint().width();
  const int room = width() - taken;
  if(count > 0)
  {
    const int size
        = std::clamp(room / count, score::scaledPixels(18), score::scaledPixels(28));
    for(int i = 0; i < m_buttons->count(); i++)
      if(auto* b = qobject_cast<QAbstractButton*>(m_buttons->itemAt(i)->widget());
         b && b->text().isEmpty())
      {
        // Icons without text: their help names them, for screen readers too
        if(b->accessibleName().isEmpty())
          b->setAccessibleName(b->toolTip().section(QLatin1Char('\n'), 0, 0));
        if(b->maximumWidth() != size)
          b->setFixedSize(size, size);
        if(const int icon = std::min(size, score::scaledPixels(28));
           b->iconSize().width() != icon)
          b->setIconSize({icon, icon});
      }
  }
  m_detail->setText(
      m_detail->fontMetrics().elidedText(m_detailText, Qt::ElideRight, m_detail->width()));
}

void Header::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  p.fillRect(rect(), raised(*this, 0.06));
}
}
