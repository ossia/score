#include "RowRangeEdit.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QSpinBox>

#include <algorithm>
#include <limits>

namespace Dataset
{
namespace
{
constexpr int maxRow = std::numeric_limits<int>::max();

//! A row; the largest number, shown while the count of rows is not known, is
//! the last one.
class RowSpinBox final : public QSpinBox
{
public:
  using QSpinBox::QSpinBox;

  static QString lastText() { return QObject::tr("last"); }

protected:
  QString textFromValue(int v) const override
  {
    return v == maxRow ? lastText() : QSpinBox::textFromValue(v);
  }
  int valueFromText(const QString& t) const override
  {
    return t.trimmed() == lastText() ? maxRow : QSpinBox::valueFromText(t);
  }
  QValidator::State validate(QString& t, int& pos) const override
  {
    const auto s = t.trimmed();
    if(s == lastText())
      return QValidator::Acceptable;
    if(!s.isEmpty() && lastText().startsWith(s))
      return QValidator::Intermediate;
    return QSpinBox::validate(t, pos);
  }
};
}

RowRangeEdit::RowRangeEdit(QWidget* parent)
    : QWidget{parent}
{
  auto* lay = new QHBoxLayout{this};
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(4);
  const auto spin = [this](const QString& name) {
    auto* s = new RowSpinBox{this};
    s->setObjectName(name);
    s->setRange(1, maxRow);
    // A number typed is one change, when entered
    s->setKeyboardTracking(false);
    return s;
  };
  m_from = spin(QStringLiteral("rowFrom"));
  m_to = spin(QStringLiteral("rowTo"));
  m_from->setToolTip(tr("First row imported, from 1"));
  m_to->setToolTip(tr("Last row imported; the count of rows: up to the end"));
  lay->addWidget(m_from);
  lay->addWidget(new QLabel{tr("to"), this});
  lay->addWidget(m_to);
  lay->addStretch(1);
  setToolTip(tr("In the order the rows play: in time order for By time"));
  showRange();

  connect(m_from, &QSpinBox::valueChanged, this, [this](int v) {
    m_wanted.first = v - 1;
    edited();
  });
  connect(m_to, &QSpinBox::valueChanged, this, [this](int v) {
    // The count of rows is the end, an estimated one as well: there may be
    // more rows than that
    const bool end = m_rows > 0 ? (m_estimated ? v == m_rows : v >= m_rows) : v == maxRow;
    m_wanted.last = end ? -1 : int64_t(v) - 1;
    edited();
  });
  for(auto* s : {m_from, m_to})
    connect(s, &QSpinBox::editingFinished, this, [this] { committed(); });
}

void RowRangeEdit::setRows(int64_t rows, bool estimated)
{
  m_rows = rows;
  m_estimated = estimated;
  showRange();
}

RowRange RowRangeEdit::value() const noexcept
{
  RowRange r = m_wanted;
  if(m_rows > 0 && !m_estimated)
  {
    r.first = std::min(r.first, m_rows - 1);
    // The end, whatever the file gains
    if(r.last >= m_rows - 1)
      r.last = -1;
  }
  return r;
}

void RowRangeEdit::setValue(RowRange r)
{
  m_wanted.first = std::max<int64_t>(r.first, 0);
  m_wanted.last = r.last < 0 ? -1 : std::max(r.last, m_wanted.first);
  showRange();
  m_committed = value();
}

void RowRangeEdit::showRange()
{
  const RowRange r = value();
  const QSignalBlocker b1{m_from}, b2{m_to};
  const auto row = [](int64_t v) { return int(std::min<int64_t>(v, maxRow)); };
  const bool counted = m_rows > 0 && !m_estimated;
  const int limit = counted ? row(m_rows) : maxRow;
  const int from = std::min(row(r.first + 1), limit);
  const int to = std::max(
      from, r.last >= 0 ? std::min(row(r.last + 1), limit) : m_rows > 0 ? row(m_rows) : maxRow);
  // Each bounds the other: never a range of no row. An estimated count
  // bounds nothing.
  m_from->setRange(1, r.last >= 0 ? to : limit);
  m_to->setRange(from, limit);
  m_from->setValue(from);
  m_to->setValue(to);
}

void RowRangeEdit::edited()
{
  showRange();
  if(onEdited)
    onEdited(value());
}

void RowRangeEdit::committed()
{
  const auto v = value();
  if(v == m_committed)
    return;
  m_committed = v;
  if(onCommitted)
    onCommitted(v);
}
}
