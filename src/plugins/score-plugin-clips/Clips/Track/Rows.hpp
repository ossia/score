#pragma once
#include <Process/TimeValue.hpp>

#include <cstdint>
#include <score_plugin_clips_export.h>
#include <span>
#include <vector>

namespace Clips
{
class TrackClip;
struct Placement;
}
namespace Clips::Track
{
class Model;

//! A clip as it is laid out on a track.
struct RowItem
{
  const TrackClip* clip{};
  TimeVal start{}, end{};
  TimeVal fadeIn{}, fadeOut{};
  //! What a cut took from its fades
  TimeVal fadeInBefore{}, fadeInAfter{}, fadeOutBefore{}, fadeOutAfter{};
  int32_t id{};
  int32_t layer{};

  //! From the top, among those which share the height of the track there
  int32_t row{};
  int32_t rows{1};
  //! Those which overlap one after the other have the same
  int32_t cluster{};
  //! Which ones it crossfades with, in its row: indices, -1 for none
  int32_t previous{-1};
  int32_t next{-1};
  //! A piece of a clip cut inside of the crossfade, which hides nothing else of
  //! the one it crosses with
  bool inside{};
  //! It is being moved: the others keep the places that they had with it
  bool moves{};
};

[[nodiscard]] SCORE_PLUGIN_CLIPS_TEST_EXPORT RowItem
rowItem(const Placement& p, int32_t id, const TrackClip* clip = nullptr) noexcept;

//! From the bottom to the top, as clips are composed: the most recent is above
//! the others of its layer.
[[nodiscard]] SCORE_PLUGIN_CLIPS_TEST_EXPORT bool
isBelow(const RowItem& lhs, const RowItem& rhs) noexcept;
[[nodiscard]] SCORE_PLUGIN_CLIPS_TEST_EXPORT bool
overlap(const RowItem& lhs, const RowItem& rhs) noexcept;

/**
 * @brief Gives the clips which overlap in time a row each.
 *
 * As few rows as possible, a clip being above all those it overlaps which are
 * under it. Two clips which crossfade stay in the same row, and so do the pieces
 * of a clip which was cut inside of its fades.
 */
class SCORE_PLUGIN_CLIPS_TEST_EXPORT RowLayout
{
public:
  //! Sorts them, from the bottom to the top; pieces are with the lowest of them.
  void operator()(std::vector<RowItem>& items);

private:
  void layout(std::vector<RowItem>& items);
  [[nodiscard]] bool findPieces(const std::vector<RowItem>& items);
  void joinPieces(const std::vector<RowItem>& items);
  [[nodiscard]] bool separate(const std::vector<RowItem>& items);
  void placePieces(std::vector<RowItem>& items);

  void findCrossfades(std::vector<RowItem>& items);
  void findClusters(std::vector<RowItem>& items);

  void clear(int32_t value);
  void raise(int32_t from, int32_t to, int32_t value);
  [[nodiscard]] int32_t highest(int32_t from, int32_t to) const;

  struct Cell
  {
    int32_t highest;
    int32_t whole;
  };
  std::vector<Cell> m_tree;
  int32_t m_leaves{};
  std::vector<TimeVal> m_dates;
  std::vector<std::pair<int32_t, int32_t>> m_spans;
  std::vector<int32_t> m_levels;
  std::vector<int32_t> m_byStart;
  std::vector<int32_t> m_byFade;
  std::vector<int32_t> m_fading;

  //! For each item, the piece after it, and the clip that they make
  std::vector<int32_t> m_after;
  std::vector<int32_t> m_wholeOf;
  std::vector<int32_t> m_order;
  std::vector<RowItem> m_wholes;
  std::vector<RowItem> m_sorted;
  std::vector<bool> m_joined;
};

//! Something which is moved, and where it was
struct Restacked
{
  int32_t id{};
  TimeVal start{}, end{};
};

/**
 * @brief Changes the layers so that what is moved goes `up` that many rows.
 *
 * What is moved stays below what it was already below of, and goes above the
 * rest. The layers of the others only change when there is no room for it.
 * False if nothing passes above or below anything.
 */
SCORE_PLUGIN_CLIPS_TEST_EXPORT bool
restack(std::vector<RowItem>& items, std::span<const Restacked> moved, int up);
}
