#include "FormRows.hpp"

#include <QFormLayout>
#include <QWidget>

#include <algorithm>
#include <memory>
#include <numeric>

namespace Inspector
{
namespace
{
//! A row that is out of its form, with its widgets
struct TakenRow
{
  QWidget* label{};
  QWidget* field{};
  bool spans{};
  bool visible{true};
};

TakenRow takeRow(QFormLayout& form, int row)
{
  TakenRow res;
  res.spans = form.itemAt(row, QFormLayout::SpanningRole);
  const auto widget = [](QLayoutItem* item) {
    const std::unique_ptr<QLayoutItem> owned{item};
    return item ? item->widget() : nullptr;
  };
  const auto items = form.takeRow(row);
  res.label = widget(items.labelItem);
  res.field = widget(items.fieldItem);
  // Not isRowVisible(): the widgets of a new row are only shown later
  const auto hidden = [](const QWidget* w) {
    return w && w->isHidden() && w->testAttribute(Qt::WA_WState_ExplicitShowHide);
  };
  res.visible = !hidden(res.field) && !(hidden(res.label) && !res.field);
  return res;
}

void insertRow(QFormLayout& form, int row, const TakenRow& r)
{
  if(r.spans)
    form.insertRow(row, r.field);
  else
    form.insertRow(row, r.label, r.field);
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
  // The form forgets it with the row
  if(!r.visible)
    form.setRowVisible(row, false);
#endif
}

//! The fields of a row that take the focus, those in others too, in their order
template <typename F>
void forEachField(const QFormLayout& form, int row, F&& f)
{
  // Not the popups of the combo boxes
  const auto visit = [&](QWidget* w) {
    if(w->focusPolicy() != Qt::NoFocus && !w->focusProxy()
       && w->window() == form.parentWidget()->window())
      f(w);
  };
  for(const auto role : {QFormLayout::LabelRole, QFormLayout::FieldRole})
    if(const QLayoutItem* item = form.itemAt(row, role); item && item->widget())
    {
      const QWidget& field = *item->widget();
      visit(item->widget());
      const QList<QWidget*> children = field.findChildren<QWidget*>();
      for(QWidget* child : children)
        visit(child);
    }
}

//! Tab goes down the list: the rows of [first; last[ came in their places.
void setTabOrder(QWidget& header, const QFormLayout& form, int first, int last)
{
  QWidget* previous{};
  for(int row = first - 1; row >= 0 && !previous; row--)
    forEachField(form, row, [&](QWidget* w) { previous = w; });
  if(!previous)
    previous = &header;
  for(int row = first; row < last; row++)
    forEachField(form, row, [&](QWidget* w) {
      QWidget::setTabOrder(previous, w);
      previous = w;
    });
}

//! Of these numbers, all different, the most that are already in order: true for
//! each of them.
std::vector<bool> inOrder(const std::vector<int>& numbers)
{
  const int n = std::ssize(numbers);
  // The last of the best sequence of each length, and what is before each one
  std::vector<int> ends, before(n, -1);
  ends.reserve(n);
  for(int i = 0; i < n; i++)
  {
    const auto it = std::ranges::lower_bound(
        ends, numbers[i], {}, [&](int k) { return numbers[k]; });
    if(it != ends.begin())
      before[i] = *(it - 1);
    if(it == ends.end())
      ends.push_back(i);
    else
      *it = i;
  }
  std::vector<bool> res(n);
  for(int i = ends.empty() ? -1 : ends.back(); i >= 0; i = before[i])
    res[i] = true;
  return res;
}
}

FormRows::FormRows(QFormLayout& form, QWidget& before)
    : m_form{form}
    , m_before{before}
    , m_first{form.rowCount()}
{
}

void FormRows::arrange(
    const std::vector<int>& from, const std::function<void(int)>& make)
{
  const int olds = std::ssize(m_counts), news = std::ssize(from);
  // Where each one goes
  std::vector<int> to(olds, -1);
  for(int i = 0; i < news; i++)
    if(from[i] >= 0)
      to[from[i]] = i;
  std::vector<int> starts(olds);
  std::exclusive_scan(m_counts.begin(), m_counts.end(), starts.begin(), m_first);

  // What they show can be deleted already
  for(int k = olds - 1; k >= 0; k--)
    if(to[k] < 0)
      for(int r = 0; r < m_counts[k]; r++)
        m_form.removeRow(starts[k]);

  std::vector<int> order, kept;
  order.reserve(olds);
  kept.reserve(olds);
  for(int k = 0; k < olds; k++)
    if(to[k] >= 0)
    {
      order.push_back(to[k]);
      kept.push_back(k);
    }
  const auto stays = inOrder(order);

  const auto take = [&](int first, int count) {
    std::vector<TakenRow> taken;
    taken.reserve(count);
    for(int r = 0; r < count; r++)
      taken.push_back(takeRow(m_form, first));
    return taken;
  };
  std::vector<std::vector<TakenRow>> moved(news);
  for(int i = std::ssize(kept) - 1, end = m_form.rowCount(); i >= 0; i--)
  {
    const int count = m_counts[kept[i]];
    end -= count;
    if(!stays[i])
      moved[order[i]] = take(end, count);
  }

  // Everything that is still there is in its order
  std::vector<int> counts(news);
  for(int i = 0, row = m_first; i < news; row += counts[i++])
  {
    if(from[i] >= 0)
    {
      counts[i] = m_counts[from[i]];
    }
    else
    {
      const int end = m_form.rowCount();
      make(i);
      counts[i] = m_form.rowCount() - end;
      if(end != row)
        moved[i] = take(end, counts[i]);
    }
    if(moved[i].empty() && from[i] >= 0)
      continue;
    for(int r = 0; r < std::ssize(moved[i]); r++)
      insertRow(m_form, row + r, moved[i][r]);
    // New rows in their place too: what is made last is the last one for Tab
    setTabOrder(m_before, m_form, row, row + counts[i]);
  }
  m_counts = std::move(counts);
}
}
