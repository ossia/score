#pragma once
#include <score_lib_process_export.h>

#include <score/model/Identifier.hpp>

#include <algorithm>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

class QMenu;

namespace Process
{
struct StepPattern;
//! The pattern that the views of a step sequencer show and edit: the one that
//! was asked, or the last that started to play. It is not in the document.
//!
//! What plays never replaces it under a gesture or a menu: both hold it.
class SCORE_LIB_PROCESS_EXPORT ShownPattern
{
public:
  using Hold = std::shared_ptr<void>;

  explicit ShownPattern(std::function<void(int)> changed);
  ShownPattern(const ShownPattern&) = delete;
  ShownPattern& operator=(const ShownPattern&) = delete;
  ~ShownPattern();

  //! Of so many patterns
  [[nodiscard]] int index(int count = std::numeric_limits<int>::max()) const noexcept;
  //! Without telling it, when loading
  void reset(int n) noexcept;
  //! Asked by the user
  void show(int n);
  //! Just added: the one shown until now comes back once it is gone
  void showAdded(int n);
  //! The one to show once the present one is gone, which comes back with an undo
  void showOnceGone(int n);
  //! The patterns are others, or in another order. With the scenes the one that is shown
  //! stays, in a list of its own its place does. Without telling it: that the patterns
  //! changed is told.
  template <typename Pattern>
  void setPatterns(const std::vector<Pattern>& patterns, bool followsScenes)
  {
    if(std::ranges::equal(patterns, ids(), {}, &Pattern::id))
      return;
    std::vector<Id<StepPattern>> now;
    now.reserve(patterns.size());
    for(const auto& p : patterns)
      now.push_back(p.id);
    setIds(std::move(now), followsScenes);
  }
  //! It started to play: shown now, or when nothing holds it anymore
  void follow(int n);

  [[nodiscard]] Hold hold() const;
  //! As long as the menu exists
  void hold(const QMenu& menu) const;

private:
  const std::vector<Id<StepPattern>>& ids() const noexcept;
  void setIds(std::vector<Id<StepPattern>> ids, bool followsScenes);

  struct State;
  std::shared_ptr<State> m_state;
};
}
