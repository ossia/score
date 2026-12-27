#pragma once
#include <ossia/detail/hash_map.hpp>

#include <QObject>

#include <score_plugin_clips_export.h>

#include <cstdint>
#include <functional>
#include <memory>

class QColor;
class QPainter;
class QRectF;
namespace score
{
struct DocumentContext;
}

namespace Clips
{
class ClipModel;

/**
 * @brief The nodes of the clips a view shows, for those which have neither a
 * course nor images to draw.
 *
 * What is drawn of a clip is made once, when it is first painted, and again
 * after its nodes or their cables change. The pictures are kept as long as they
 * would be the same.
 */
class SCORE_PLUGIN_CLIPS_TEST_EXPORT ClipGraphs final : public QObject
{
public:
  //! `changed`: something that was painted is not up to date anymore.
  ClipGraphs(const score::DocumentContext& ctx, std::function<void()> changed);
  ~ClipGraphs() override;

  //! In the body of a clip, of the colour `ground` with a content in `ink`, and in what is in sight of
  //! it as long as there is room. Nothing where it could not be read.
  void paint(
      QPainter& p, const ClipModel& clip, const QRectF& body, const QRectF& sight,
      const QColor& ground, const QColor& ink);

  //! Pictures made since the start
  int64_t drawn() const noexcept { return m_drawn; }
  //! Of those that are kept, in bytes
  int64_t kept() const noexcept { return m_kept; }
  static constexpr int64_t max_kept = 32 * 1024 * 1024;

private:
  struct Graph;
  void forgetPictures();
  ossia::hash_map<const ClipModel*, std::unique_ptr<Graph>> m_graphs;
  const score::DocumentContext& m_context;
  std::function<void()> m_changed;
  int64_t m_drawn{};
  int64_t m_kept{};
};
}
