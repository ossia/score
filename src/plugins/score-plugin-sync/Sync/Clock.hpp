#pragma once
#include <State/Address.hpp>

#include <score/model/path/Path.hpp>

#include <score_plugin_sync_export.h>

#include <QPushButton>

#include <vector>

namespace score
{
struct DocumentContext;
}
namespace Process
{
class ProcessModel;
}
namespace Sync
{
namespace TimelineSync
{
class Model;
}

//! A clock the root interval can follow: a clock endpoint that receives, or
//! a process that publishes a clock
struct ClockSource
{
  QString label;
  State::Address address;
  Path<Process::ProcessModel> process;

  bool operator==(const ClockSource&) const noexcept = default;
};

SCORE_PLUGIN_SYNC_EXPORT
std::vector<ClockSource> clockSources(const score::DocumentContext& ctx);

//! The Follow process of the root interval; null when it follows nothing
SCORE_PLUGIN_SYNC_EXPORT
TimelineSync::Model* rootClock(const score::DocumentContext& ctx);

//! Undoably makes the root follow `source`, or nothing (Internal) when null
SCORE_PLUGIN_SYNC_EXPORT
void setClock(const score::DocumentContext& ctx, const ClockSource* source);

//! The clocks the timeline can be sent to: endpoints that send
SCORE_PLUGIN_SYNC_EXPORT
std::vector<ClockSource> clockTargets(const score::DocumentContext& ctx);

//! Whether a Lead or Peer process of the root interval sends to `target`
SCORE_PLUGIN_SYNC_EXPORT
bool sendsTo(const score::DocumentContext& ctx, const ClockSource& target);

//! Undoably adds or removes the root interval's process that sends to `target`
SCORE_PLUGIN_SYNC_EXPORT
void setSending(const score::DocumentContext& ctx, const ClockSource& target, bool send);

//! What the transport toolbar shows: the clock, and a menu to choose it
class SCORE_PLUGIN_SYNC_EXPORT ClockButton final : public QPushButton
{
public:
  explicit ClockButton(QWidget* parent);

  //! The clock of the current document, and how it is locked
  void refresh();

private:
  void timerEvent(QTimerEvent*) override;
  void fillMenu();
  class QMenu* m_menu{};
};
}
