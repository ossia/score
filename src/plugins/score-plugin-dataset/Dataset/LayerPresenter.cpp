#include "LayerPresenter.hpp"

#include <Process/Dataflow/WidgetInlets.hpp>

#include <score/tools/Bind.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/FilePath.hpp>

#include <ossia/network/value/value_conversion.hpp>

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
  con(model, &ProcessModel::selectedColumnsChanged, this, rebuild);
  con(model, &ProcessModel::rangeChanged, this, rebuild);
  // The outlets follow the columns: also those a table loaded again changes
  con(model, &Process::ProcessModel::outletsChanged, this, rebuild);

  con(model, &ProcessModel::timingChanged, this, [this] { updateScale(); });
  con(model.speed(), &Process::ControlInlet::valueChanged, this, [this] { updateScale(); });
  con(model.loop(), &Process::ControlInlet::valueChanged, this, [this] { updateScale(); });

  con(model, &ProcessModel::statusChanged, this, [this] { updateMessage(); });
  con(model, &ProcessModel::sourceChanged, this, [this] { updateMessage(); });
  con(model, &ProcessModel::playheadChanged, this, [this] { updatePlayhead(); });
  con(model, &ProcessModel::streamMissesChanged, this, [this] { m_view->update(); });

  connect(m_view, &LayerView::pressed, this, [this] { requestFocus(); });

  updateScale();
  updateMessage();
  updatePlayhead();
}

LayerPresenter::~LayerPresenter() = default;

void LayerPresenter::setWidth(qreal width, qreal defaultWidth)
{
  m_view->setWidth(width);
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
  updateScale();
}

void LayerPresenter::parentGeometryChanged() { }

void LayerPresenter::updateScale()
{
  const int64_t data = m_view->dataNs();
  if(m_model.timing() == Timing::FollowsParent)
  {
    // The span over the whole layer. All the rows at one time: at its start.
    m_view->setScale(data > 0 ? m_view->width() / double(data) : 1., 0.);
    return;
  }

  // Internal: the rows at their own times, as fast as the speed says
  float speed = ossia::convert<float>(m_model.speed().value());
  if(!(speed > 0.f))
    speed = 1.f;
  const double px = m_zoom > 0. ? Playback::flicksPerNs / speed / m_zoom : 0.;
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
      else
        m_view->setMessage(m_model.loadError());
      break;
    }
    case ProcessModel::Status::Empty:
      m_view->setMessage(
          m_model.table() ? QString{} : tr("Drop a data file here"));
      break;
    case ProcessModel::Status::Ready:
      m_view->setMessage({});
      break;
  }
}

void LayerPresenter::updatePlayhead()
{
  m_view->setPlayhead(
      m_model.playheadRow() >= 0 ? m_model.playheadTime() * 1e9 : -1.,
      m_model.playheadRepetition());
}
}
