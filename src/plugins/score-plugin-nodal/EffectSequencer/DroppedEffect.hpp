#pragma once
#include <Process/Drop/ProcessDropHandler.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <EffectSequencer/LaneChain.hpp>

#include <optional>
#include <vector>

class QMimeData;

namespace EffectSequencer
{
//! What is dropped in a lane or on a pad, as what they are made of.

//! The process of this document that is dragged, or null.
[[nodiscard]] const Process::ProcessModel*
draggedProcess(const QMimeData& mime, const score::DocumentContext& ctx);

//! Whether `host` can take what is dragged.
[[nodiscard]] bool canDropIn(
    const Process::ProcessModel& host, const QMimeData& mime,
    const score::DocumentContext& ctx);

//! A file. When it is one that plays by itself it starts again when it ends.
//! \p name: of the process, if it gets no better one.
[[nodiscard]] NewEffect fromFile(
    const Process::ProcessDropHandler::ProcessDrop& drop,
    const QString& name, bool (*playsByItself)(const Process::ProcessModel&));

//! A copy of what is dragged from another document or from a preset button.
[[nodiscard]] std::optional<NewEffect> fromLayer(rapidjson::Value& layer);

//! It moves, without the cables of these ports: what it goes in gives it others.
//! Those around it are linked together.
[[nodiscard]] NewEffect fromHere(
    const Process::ProcessModel& proc, std::vector<const Process::Port*> ports,
    const score::DocumentContext& ctx);
}
