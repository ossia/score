#include "MessageItemDelegate.hpp"

#include <score/widgets/ApplicationStyle.hpp>

#include <QApplication>
#include <QPainter>

#include <algorithm>

namespace Scenario
{
namespace
{
constexpr int margin = 4;

QFont strong(QFont font)
{
  font.setBold(true);
  return font;
}
}

QString
shortenedParents(const QString& parents, const QFontMetrics& metrics, int width)
{
  if(metrics.horizontalAdvance(parents) <= width)
    return parents;
  for(auto cut = parents.indexOf(QLatin1Char('/')); cut >= 0;
      cut = parents.indexOf(QLatin1Char('/'), cut + 1))
  {
    const QString res = QChar{0x2026} + parents.mid(cut);
    if(metrics.horizontalAdvance(res) <= width)
      return res;
  }
  return {};
}

MessageItemDelegate::~MessageItemDelegate() = default;

void MessageItemDelegate::paint(
    QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
  QStyleOptionViewItem opt = option;
  initStyleOption(&opt, index);
  const QString text = std::exchange(opt.text, {});
  const auto* style = opt.widget ? opt.widget->style() : QApplication::style();
  style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);

  const auto& palette = option.palette;
  const bool selected = opt.state & QStyle::State_Selected;
  // ApplicationStyle paints selections over Base on both kinds of row.
  const auto colors = score::selection(palette, palette.color(QPalette::Base));
  const auto row = opt.features & QStyleOptionViewItem::Alternate ? QPalette::AlternateBase
                                                                : QPalette::Base;
  const QColor ground = selected ? colors.fill : palette.color(row);
  const QColor plain = selected ? colors.ink : palette.color(QPalette::Text);

  const bool name = index.column() != valueColumn();
  const bool hasValue
      = index.siblingAtColumn(valueColumn()).data(Qt::DisplayRole).isValid();
  // One of the model is a warning
  const auto brush = index.data(Qt::ForegroundRole).value<QBrush>();
  const QColor ink = brush.style() != Qt::NoBrush
                         ? score::readable(brush.color(), ground, 4.5)
                     : hasValue ? score::readable(plain, ground, 11.)
                                : plain;

  QRect room = option.rect.adjusted(margin, 0, -margin, 0);
  const auto cut = name ? text.lastIndexOf(QLatin1Char('/')) + 1 : 0;
  const QString end = text.mid(cut);
  const QFont font = name ? option.font : strong(option.font);
  const QFontMetrics metrics{font};

  painter->save();
  if(cut > 0)
  {
    const QString parents = shortenedParents(
        text.left(cut), option.fontMetrics,
        room.width() - metrics.horizontalAdvance(end));
    painter->setFont(option.font);
    painter->setPen(score::readable(score::mix(ground, plain, 0.55), ground, 4.5));
    painter->drawText(room, Qt::AlignVCenter | Qt::AlignLeft, parents);
    room.setLeft(room.left() + option.fontMetrics.horizontalAdvance(parents));
  }
  painter->setFont(font);
  painter->setPen(ink);
  painter->drawText(
      room, Qt::AlignVCenter | Qt::AlignLeft,
      metrics.elidedText(end, name ? Qt::ElideMiddle : Qt::ElideRight, room.width()));
  painter->restore();
}

QSize MessageItemDelegate::sizeHint(
    const QStyleOptionViewItem& option, const QModelIndex& index) const
{
  const QString text = displayText(index.data(), option.locale);
  const bool name = index.column() != valueColumn();
  return {
      QFontMetrics{name ? option.font : strong(option.font)}.horizontalAdvance(text) + 2 * margin + 2,
      option.fontMetrics.height() + padding};
}
}
