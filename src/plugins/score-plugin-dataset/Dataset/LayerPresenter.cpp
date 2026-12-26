#include "LayerPresenter.hpp"

#include <Process/Dataflow/WidgetInlets.hpp>

#include <score/tools/Bind.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/FilePath.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/BarGrid.hpp>
#include <Scenario/Document/TimeRuler/TimeRuler.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <QFileInfo>

#include <Dataset/LayerView.hpp>
#include <Dataset/Model.hpp>

namespace Dataset
{
LayerPresenter::LayerPresenter(
    const ProcessModel& model, LayerView* view, const Process::Context& ctx,
    QObject* parent)
    : Process::LayerPresenter{model, view, ctx, parent}
    , m_model{model}
    , m_view{view}
{
  const auto rebuild = [this] {
    m_view->rebuild();
    updateScale();
  };
  con(model, &ProcessModel::tableChanged, this, rebuild);
  con(model, &ProcessModel::tableChanged, this, [this] { updateMessage(); });
  con(model, &ProcessModel::selectedColumnsChanged, this, rebuild);
  con(model, &ProcessModel::rangeChanged, this, rebuild);
  // The outlets follow the columns: also those a table loaded again changes
  con(model, &Process::ProcessModel::outletsChanged, this, rebuild);

  con(model, &ProcessModel::timingChanged, this, [this] { updateScale(); });
  // On the calendar or not, the rows move: drawn again
  const auto calendarChanged = [this] {
    if(m_view->calendar() != m_model.calendar())
      m_view->rebuild();
    updateScale();
  };
  con(model, &ProcessModel::timeScaleChanged, this, calendarChanged);
  con(model, &ProcessModel::recipeChanged, this, calendarChanged);
  con(model, &Process::ProcessModel::startOffsetChanged, this, [this] { updateWidth(); });
  con(model.speed(), &Process::ControlInlet::valueChanged, this, [this] { updateScale(); });
  con(model.loop(), &Process::ControlInlet::valueChanged, this, [this] { updateScale(); });

  con(model, &ProcessModel::statusChanged, this, [this] { updateMessage(); });
  con(model, &ProcessModel::sourceChanged, this, [this] { updateMessage(); });
  con(model, &ProcessModel::streamMissesChanged, this, [this] { m_view->update(); });

  connect(m_view, &LayerView::pressed, this, [this] { requestFocus(); });

  m_bars = new Scenario::BarGrid{
      model, ctx.app.settings<Scenario::Settings::Model>(), this};
  m_bars->setLoopIndex(view->loopIndex);
  connect(m_bars, &Scenario::BarGrid::changed, m_view, [this] { m_view->update(); });
  m_view->setGrid([this](double left, double right, std::vector<double>& out) {
    grid(left, right, out);
  });

  updateScale();
  updateMessage();
}

LayerPresenter::~LayerPresenter() = default;

void LayerPresenter::setWidth(qreal width, qreal defaultWidth)
{
  m_width = width;
  updateWidth();
}

void LayerPresenter::updateWidth()
{
  // Moved left by the start offset in the timeline, not in a node
  double offset = 0.;
  if(!m_view->inNode() && m_zoom > 0.)
    offset = std::max(0., m_model.startOffset().toPixels(m_zoom));
  m_view->setWidth(m_width + offset);
  updateScale();
}

void LayerPresenter::setHeight(qreal height)
{
  m_view->setHeight(height);
}

void LayerPresenter::putToFront()
{
  m_view->setOpacity(1.);
}

void LayerPresenter::putBehind()
{
  m_view->setOpacity(0.2);
}

void LayerPresenter::on_zoomRatioChanged(ZoomRatio r)
{
  m_zoom = r;
  m_bars->setZoom(r);
  updateWidth();
}

void LayerPresenter::grid(double left, double right, std::vector<double>& out)
{
  out.clear();
  if(!(m_zoom > 0.) || !(right > left))
    return;

  // Wide enough around what is drawn to hold the ticks before and after it
  const double margin = std::max(400., right - left);
  const auto& lines = m_bars->lines(left - margin, right - left + 2. * margin);
  if(!lines.bars.empty())
  {
    out.reserve(lines.bars.size() + lines.subdivisions.size());
    std::merge(
        lines.bars.begin(), lines.bars.end(), lines.subdivisions.begin(),
        lines.subdivisions.end(), std::back_inserter(out));
    out.erase(std::unique(out.begin(), out.end()), out.end());
  }
  else
  {
    // The time ruler's graduations, where the ruler has them: from the date
    // of the layer's left edge in the root interval. A node has its own time.
    const auto g = Scenario::timeRulerGraduations(705'600'000. / m_zoom);
    if(!(g.spacing > 0.))
      return;
    double origin = 0.;
    if(!m_view->inNode())
    {
      TimeVal date = TimeVal::zero();
      for(auto itv = Scenario::closestParentInterval(m_model.parent()); itv;
          itv = Scenario::closestParentInterval(itv->parent()))
        date += itv->date();
      date = date - m_model.startOffset();
      origin = double(date.impl) / m_zoom;
    }
    const double step = g.spacing;
    const double k0 = std::floor((left + origin) / step) - 1.;
    const double k1 = std::ceil((right + origin) / step) + 1.;
    if(k1 - k0 > 20000.)
      return;
    out.reserve(std::size_t(k1 - k0 + 1.));
    for(double k = k0; k <= k1; k += 1.)
      out.push_back(k * step - origin);
    return;
  }

  // One tick before and one after what is drawn
  auto first = std::upper_bound(out.begin(), out.end(), left);
  if(first != out.begin())
    --first;
  auto last = std::lower_bound(out.begin(), out.end(), right);
  if(last != out.end())
    ++last;
  out.erase(last, out.end());
  out.erase(out.begin(), first);
}

void LayerPresenter::parentGeometryChanged() { }

void LayerPresenter::updateScale()
{
  const int64_t data = m_view->dataNs();
  if(m_model.timing() == Timing::FollowsParent)
  {
    // The span over the parent's duration, as it plays. All the rows at one
    // time: at its start.
    m_view->setScale(data > 0 ? m_width / double(data) : 1., 0.);
    return;
  }

  // Internal: the rows at their own times in score, as fast as the speed says
  float speed = ossia::convert<float>(m_model.speed().value());
  if(!(speed > 0.f))
    speed = 1.f;
  const double px = m_zoom > 0. ? Playback::internalFlicksPerNs(
                                      speed, m_model.timeScale().ratio())
                                      / m_zoom
                                : 0.;
  const bool loop = ossia::convert<bool>(m_model.loop().value());
  const int64_t period = m_view->loopNs();
  m_view->setScale(px, loop && period > 0 ? double(period) * px : 0.);
}

void LayerPresenter::updateMessage()
{
  const QString name = QFileInfo{m_model.source()}.fileName();
  switch(m_model.status())
  {
    case ProcessModel::Status::Loading:
      m_view->setMessage(tr("Loading %1...").arg(name));
      break;
    case ProcessModel::Status::Error: {
      const QString path = score::locateFilePath(m_model.source(), m_context.context);
      if(!m_model.source().isEmpty() && !QFileInfo::exists(path))
        m_view->setMessage(tr("Missing file: %1").arg(m_model.source()));
      else if(m_model.wholeFileSize() > 0)
        m_view->setMessage(
            m_model.loadError() + QStringLiteral("\n")
            + tr("Open the editor to load it anyway"));
      else if(m_model.changedColumns())
        m_view->setMessage(
            m_model.loadError() + QStringLiteral("\n")
            + tr("Open the editor to make the outlets of the file's columns"));
      else
        m_view->setMessage(m_model.loadError());
      break;
    }
    case ProcessModel::Status::Empty:
      m_view->setMessage(
          m_model.table() ? QString{} : tr("Drop a data file here"));
      break;
    case ProcessModel::Status::Ready:
      // Nothing to show of the outlets there: said, rather than an empty layer
      if(const auto& t = m_model.table(); t && t->columns.empty() && m_model.changedColumns())
        m_view->setMessage(
            m_model.columnChangeText() + QStringLiteral("\n")
            + tr("Open the editor to make the outlets of the file's columns"));
      else
        m_view->setMessage({});
      break;
  }
}
}
