#pragma once
#include <Dataset/Calendar.hpp>
#include <Dataset/Table.hpp>

#include <cstdint>
#include <span>

namespace Dataset
{
//! Consecutive rows of a streamed table, in the layout of its schema.
struct Chunk
{
  //! The row of the whole table that is row 0 here; -1: holds nothing.
  int64_t first{-1};
  int64_t count{};
  //! `count` rows; no time column: the times are those of the stream.
  Table data;

  bool contains(int64_t row) const noexcept
  {
    return row >= first && row < first + count;
  }
};

/**
 * @brief The rows of a table as playback reads them: a table in memory, or
 * the chunks of a streamed table that are loaded.
 *
 * A row of a streamed table that is in no chunk is unavailable: its cells
 * read as missing, and available() tells it apart. Times are always all
 * there. Implicit from a Table: the playback functions take either.
 */
struct Rows
{
  const std::vector<ColumnInfo>* columns{};
  int64_t rows{};
  double rate{1.};
  //! Empty: the rows are spaced by 1 / rate.
  std::span<const int64_t> time;
  //! The times are dates played on the calendar: Playback::rowTime() maps
  //! them (TimeScale::calendar)
  Calendar calendar{Calendar::None};

  //! Every row, when not streamed.
  const Table* full{};
  //! Streamed: the chunks loaded, in any order.
  const Chunk* const* chunks{};
  int chunkCount{};

  Rows() noexcept = default;
  Rows(const Table& t) noexcept
      : columns{&t.columns}
      , rows{t.rows}
      , rate{t.rate}
      , time{t.time.get()}
      , full{&t}
  {
  }

  const ColumnInfo& column(std::size_t col) const noexcept { return (*columns)[col]; }
  std::size_t columnCount() const noexcept { return columns->size(); }

  const Chunk* chunkOf(int64_t row) const noexcept
  {
    // At most a handful of chunks: the one of the last lookup first
    if(m_last < chunkCount && chunks[m_last]->contains(row))
      return chunks[m_last];
    for(int i = 0; i < chunkCount; i++)
      if(chunks[i]->contains(row))
      {
        m_last = i;
        return chunks[i];
      }
    return nullptr;
  }

  bool available(int64_t row) const noexcept { return full || chunkOf(row); }

  //! The floats of a numeric cell; empty when the row is not loaded.
  std::span<const float> numeric(std::size_t col, int64_t row) const noexcept
  {
    if(full)
      return full->numeric(col, row);
    if(auto c = chunkOf(row))
      return c->data.numeric(col, row - c->first);
    return {};
  }

  //! The exact value of a cell of an integer column that has them
  //! (Table::exactBlocks); nullptr otherwise, and when the row is not loaded.
  const int64_t* exact(std::size_t col, int64_t row) const noexcept
  {
    if(full)
      return full->exact(col, row);
    if(auto c = chunkOf(row))
      return c->data.exact(col, row - c->first);
    return nullptr;
  }

  //! A ragged cell; empty when the row is not loaded.
  std::span<const float> list(std::size_t col, int64_t row) const noexcept
  {
    if(full)
      return full->list(col, row);
    if(auto c = chunkOf(row))
      return c->data.list(col, row - c->first);
    return {};
  }

  //! A generic cell; nullptr when the row is not loaded.
  const ossia::value* any(std::size_t col, int64_t row) const noexcept
  {
    if(full)
      return &full->any(col, row);
    if(auto c = chunkOf(row))
      return &c->data.any(col, row - c->first);
    return nullptr;
  }

  //! The cell as the value the column emits; none when not loaded. Allocates
  //! for lists.
  ossia::value value(std::size_t col, int64_t row) const
  {
    if(full)
      return full->value(col, row);
    if(auto c = chunkOf(row))
      return c->data.value(col, row - c->first);
    return {};
  }

private:
  mutable int m_last{};
};
}
