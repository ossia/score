#include <Media/AiffMetadata.hpp>
#include <Media/PathHints.hpp>

#include <QFile>

#include <cstring>
#include <string_view>

namespace Media
{
namespace
{
template <typename T>
bool take(ossia_chunk_bytes& bytes, T& out)
{
  if(bytes.size < sizeof(T))
    return false;

  std::memcpy(&out, bytes.data, sizeof(T));
  bytes.data += sizeof(T);
  bytes.size -= sizeof(T);
  return true;
}

QString toText(const uint8_t* text, std::size_t size)
{
  const auto* end = static_cast<const uint8_t*>(std::memchr(text, 0, size));
  return QString::fromUtf8(
      reinterpret_cast<const char*>(text), end ? std::size_t(end - text) : size);
}

QString toText(const ossia_aiff_tag& tag)
{
  return toText(tag.text, sizeof tag.text);
}

void readBasic(AiffMetadata& meta, ossia_chunk_bytes bytes)
{
  ossia_aiff_basc header;
  if(!take(bytes, header))
    return;

  meta.basic = header;
  meta.beats = ossia_read_be32(header.beats);
  meta.numerator = ossia_read_be16(header.numerator);
  meta.denominator = ossia_read_be16(header.denominator);
  if(bytes.size >= 2)
    meta.appleType = ossia_read_be16(bytes.data);
}

void readInstrument(AiffMetadata& meta, ossia_chunk_bytes bytes)
{
  ossia_aiff_inst header;
  if(take(bytes, header))
    meta.instrument = header;
}

void readMarkers(AiffMetadata& meta, ossia_chunk_bytes bytes, uint64_t frames)
{
  ossia_aiff_count header;
  if(!take(bytes, header))
    return;

  const auto count = ossia_read_be16(header.count);
  if(count > bytes.size / 8)
    return;

  std::vector<AiffMetadata::Marker> markers;
  markers.reserve(count);
  for(int i = 0; i < count; ++i)
  {
    ossia_aiff_marker r;
    if(!take(bytes, r))
      return;

    const std::size_t nameSize = r.name_length;
    const std::size_t paddedSize = nameSize + (nameSize % 2 ? 0 : 1);
    if(paddedSize > bytes.size)
      return;

    const auto position = ossia_read_be32(r.position);
    if(position <= frames)
      markers.push_back(
          {.name = toText(bytes.data, nameSize),
           .position = position,
           .id = ossia_read_be16(r.id)});
    bytes.data += paddedSize;
    bytes.size -= paddedSize;
  }
  meta.markers = std::move(markers);
}

void readTransients(AiffMetadata& meta, ossia_chunk_bytes bytes, uint64_t frames)
{
  ossia_aiff_trns header;
  if(!take(bytes, header))
    return;

  const auto count = ossia_read_be32(header.count);
  if(count > bytes.size / sizeof(ossia_aiff_transient))
    return;

  meta.transients.reserve(count);
  for(uint32_t i = 0; i < count; ++i)
  {
    ossia_aiff_transient r;
    take(bytes, r);
    const auto position = ossia_read_be32(r.position);
    if(position <= frames)
      meta.transients.push_back(position);
  }
}

void readCategories(AiffMetadata& meta, ossia_chunk_bytes bytes)
{
  ossia_aiff_cate header;
  if(!take(bytes, header))
    return;

  meta.instrumentCategory = toText(header.category);
  meta.instrumentName = toText(header.subcategory);
  meta.genre = toText(header.genre);

  const auto count = ossia_read_be16(header.descriptor_count);
  if(count > bytes.size / sizeof(ossia_aiff_tag) || count > 128)
    return;

  for(int i = 0; i < count; ++i)
  {
    ossia_aiff_tag tag;
    take(bytes, tag);
    meta.descriptors.push_back(toText(tag));
  }
}

void readCollection(AiffMetadata& meta, ossia_chunk_bytes bytes)
{
  ossia_aiff_coll header;
  if(take(bytes, header))
    meta.collection = toText(header.name, sizeof header.name);
}

bool charge(std::size_t& budget, std::size_t size)
{
  if(size > budget)
    return false;
  budget -= size;
  return true;
}

void readChunks(AiffMetadata& meta, ossia_chunk_bytes body, uint64_t frames)
{
  // basc and INST read only fixed-size headers. Keep the sustain marker
  // table independent of optional tags, and never charge skipped chunks.
  std::size_t markerBudget = 4 * 1024 * 1024;
  std::size_t optionalBudget = 4 * 1024 * 1024;

  ossia_chunk_view chunk;
  for(int n = 0; n < 4096 && ossia_next_chunk(&body, OSSIA_IFF_BE, &chunk) == 1; ++n)
  {
    const std::string_view id{reinterpret_cast<const char*>(chunk.id), 4};
    const auto& payload = chunk.payload;
    if(id == "basc")
      readBasic(meta, payload);
    else if(id == "INST")
      readInstrument(meta, payload);
    else if(id == "MARK")
    {
      if(charge(markerBudget, payload.size))
        readMarkers(meta, payload, frames);
    }
    else if(id == "trns")
    {
      if(charge(optionalBudget, payload.size))
        readTransients(meta, payload, frames);
    }
    else if(id == "cate")
    {
      if(charge(optionalBudget, payload.size))
        readCategories(meta, payload);
    }
    else if(id == "coll")
    {
      if(charge(optionalBudget, payload.size))
        readCollection(meta, payload);
    }
  }
}

std::optional<uint32_t> markerPosition(const AiffMetadata& meta, uint16_t id)
{
  if(!id)
    return {};

  std::optional<uint32_t> position;
  for(const auto& marker : meta.markers)
  {
    if(marker.id != id)
      continue;
    if(position)
      return {};
    position = marker.position;
  }
  return position;
}

void applySustainLoop(AiffMetadata& meta, uint32_t rate)
{
  if(meta.loop == false || !meta.instrument)
    return;

  const auto& sustain = meta.instrument->sustain;
  const auto mode = ossia_read_be16(sustain.mode);
  const auto releaseMode = ossia_read_be16(meta.instrument->release.mode);
  if(!mode && !releaseMode)
    return;

  meta.loop = false;
  if(mode != 1 || releaseMode)
    return;

  const auto start = markerPosition(meta, ossia_read_be16(sustain.begin_id));
  const auto end = markerPosition(meta, ossia_read_be16(sustain.end_id));
  if(!start || !end || *start >= *end)
    return;

  meta.loop = true;
  meta.range = Process::MediaRange{
      .start = double(*start) / rate, .duration = double(*end - *start) / rate};
}

bool isAiff(const uint8_t* header)
{
  if(std::memcmp(header, "FORM", 4))
    return false;
  return !std::memcmp(header + 8, "AIFF", 4) || !std::memcmp(header + 8, "AIFC", 4);
}
}

std::shared_ptr<AiffMetadata>
AiffMetadata::read(const QString& path, uint64_t frames, uint32_t rate)
{
  QFile file(path);
  if(!rate || !frames || !file.open(QIODevice::ReadOnly))
    return {};

  const auto size = file.size();
  if(size < 12 || uint64_t(size) > SIZE_MAX)
    return {};

  const auto* data = file.map(0, size);
  if(!data || !isAiff(data))
    return {};

  const std::size_t declared = ossia_read_be32(data + 4);
  if(declared < 4 || declared > uint64_t(size - 8))
    return {};

  auto meta = std::make_shared<AiffMetadata>();
  readChunks(*meta, {data + 12, declared - 4}, frames);

  // JUCE's type 2 agrees with the matching ACID one-shots even when basc
  // carries nonzero beats. Type 1 alone is not evidence of musical length.
  if(meta->appleType == 2)
    meta->loop = false;
  else if(meta->beats)
    meta->loop = true;

  applySustainLoop(*meta, rate);

  if(!meta->loop.has_value() && namedLoopCollection(path, frames, rate))
    meta->loop = true;
  meta->chooseTempo(frames, rate);
  return meta;
}
}
