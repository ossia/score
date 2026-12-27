#pragma once
#include <score_lib_process_export.h>

#include <functional>
#include <limits>
#include <memory>

class QMenu;

namespace Process
{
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
  //! It started to play: shown now, or when nothing holds it anymore
  void follow(int n);

  [[nodiscard]] Hold hold() const;
  //! As long as the menu exists
  void hold(const QMenu& menu) const;

private:
  struct State;
  std::shared_ptr<State> m_state;
};
}
