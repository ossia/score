#pragma once
#include <State/Message.hpp>

#include <Scenario/Palette/ScenarioPoint.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/model/Identifier.hpp>

#include <QObject>

#include <score_plugin_scenario_export.h>

#include <verdigris>

class QMenu;

W_REGISTER_ARGTYPE(State::MessageList)

namespace Scenario
{
class ScenarioInterface;
class ProcessModel;
class StateModel;
class IntervalModel;

/**
 * @brief API for the various elements that we can execute.
 *
 * This is used for instance by the "Play" tool, PlayToolState.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT ScenarioExecution : public QObject
{
  W_OBJECT(ScenarioExecution)
public:
  ScenarioExecution();
  ~ScenarioExecution();
  //! Play a single state
  void playState(const ScenarioInterface* arg_1, Id<StateModel> arg_2)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, playState, arg_1, arg_2)

  //! Sends messages at once, as playing a state which holds them
  void playMessages(const State::MessageList& arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, playMessages, arg_1)

  //! Stop a single IntervalModel
  void playInterval(IntervalModel* arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, playInterval, arg_1)
  void stopInterval(IntervalModel* arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, stopInterval, arg_1)

  /**
   * @brief Play from a given point in a IntervalModel.
   *
   * The other branches of the Scenario will be discarded, i.e. all the
   * IntervalModel that aren't originating from this one.
   */
  void playFromIntervalAtDate(
      const ScenarioInterface* arg_1, Id<IntervalModel> arg_2, const TimeVal& arg_3)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, playFromIntervalAtDate, arg_1, arg_2, arg_3)

  //! Plays the whole document from its start, unless it plays already.
  void playDocument() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, playDocument)
  //! Goes on with what is paused, if anything is.
  void resumeDocument() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, resumeDocument)
  //! Stops what plays.
  void stopDocument() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, stopDocument)

  //! A stop of the interval is asked: a launch of it still waiting, for the
  //! document or for its scenario to start, is not carried out.
  void launchDropped(IntervalModel* arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, launchDropped, arg_1)

  //! "Play from here" algorithm.
  void playAtDate(const TimeVal& arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, playAtDate, arg_1)

  //! "Play from here" at a date relative to the given interval, not the score.
  void playIntervalAtDate(IntervalModel* arg_1, const TimeVal& arg_2)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, playIntervalAtDate, arg_1, arg_2)

  //! Same, once the interval gets to the next point of its musical grid, if it plays:
  //! a rate, as for the launches. 0: at once. Less than the last argument after such a
  //! point, in seconds, it is as if it had been asked in time.
  void jumpInInterval(
      IntervalModel* arg_1, const TimeVal& arg_2, double arg_3, double arg_4)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, jumpInInterval, arg_1, arg_2, arg_3, arg_4)

  void transport(const TimeVal& arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, transport, arg_1)

  void beginScrub(const TimeVal& arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, beginScrub, arg_1)
  void scrub(const TimeVal& arg_1) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, scrub, arg_1)
  void endScrub(const TimeVal& arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, endScrub, arg_1)
};

//! "Play from here", which plays this interval alone from this date in it, and in
//! one that is not the whole score, "Play the score from here".
SCORE_PLUGIN_SCENARIO_EXPORT
void addPlayFromHereActions(QMenu& menu, const IntervalModel& interval, TimeVal date);
}
