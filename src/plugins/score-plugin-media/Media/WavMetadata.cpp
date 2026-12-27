#include <Media/WavImportPolicy.hpp>
#include <Media/WavMetadata.hpp>

#include <ossia/audio/chunks/vendor.h>
#include <ossia/math/safe_math.hpp>

#include <QXmlStreamReader>

#include <algorithm>
#include <bit>
#include <cstring>
#include <span>
#include <string_view>

namespace Media
{
namespace
{
template <typename T>
T record(const uint8_t* bytes)
{
  T r;
  std::memcpy(&r, bytes, sizeof r);
  return r;
}

void readBeatMap(WavMetadata& meta, const drwav_unknown_metadata& ext)
{
  if(ext.dataSizeInBytes < sizeof(ossia_wav_bwbm))
    return;

  const auto header = record<ossia_wav_bwbm>(ext.pData);
  const auto count = ossia_read_le32(header.count);
  const auto size = ext.dataSizeInBytes - sizeof header;
  if(ossia_read_le32(header.version) != 1 || count < 2
     || size % sizeof(ossia_wav_bwbm_point)
     || count != size / sizeof(ossia_wav_bwbm_point))
    return;

  auto& map = meta.bitwigBeatMap;
  map.reserve(count);
  const auto* p = ext.pData + sizeof header;
  for(uint32_t i = 0; i < count; ++i, p += sizeof(ossia_wav_bwbm_point))
  {
    const auto point = record<ossia_wav_bwbm_point>(p);
    const auto beat = std::bit_cast<double>(ossia_read_le64(point.beat_f64));
    const auto seconds = std::bit_cast<double>(ossia_read_le64(point.seconds_f64));
    const bool finite = ossia::safe_isfinite(beat) && ossia::safe_isfinite(seconds);
    const bool increasing
        = map.empty() || (beat > map.back().beat && seconds > map.back().seconds);
    if(!finite || !increasing)
    {
      map.clear();
      return;
    }
    map.push_back({beat, seconds});
  }
}

void readMarkers(WavMetadata& meta, const drwav_unknown_metadata& ext, uint64_t frames)
{
  if(ext.dataSizeInBytes < sizeof(ossia_wav_strc))
    return;

  const auto header = record<ossia_wav_strc>(ext.pData);
  const auto stride
      = ossia_wav_strc_stride(&header, ext.dataSizeInBytes - sizeof header);
  if(!stride)
    return;

  const auto count = ossia_read_le32(header.count);
  meta.markers.reserve(count);

  const auto add = [&](uint64_t first, uint64_t second, uint32_t type) {
    if(first <= frames && second <= frames)
      meta.markers.push_back({first, second, type});
  };

  const auto* p = ext.pData + sizeof header;
  for(uint32_t i = 0; i < count; ++i, p += stride)
  {
    if(stride == sizeof(ossia_wav_strc24))
    {
      const auto m = record<ossia_wav_strc24>(p);
      const auto position = ossia_read_le32(m.position);
      add(position, position, ossia_read_le32(m.type));
    }
    else
    {
      const auto m = record<ossia_wav_strc32>(p);
      add(ossia_read_le64(m.position), ossia_read_le64(m.position2),
          ossia_read_le32(m.type));
    }
  }
}

template <typename T, typename F, typename... Tables>
void readTable(const drwav_unknown_metadata& ext, F add, Tables&... tables)
{
  if(ext.dataSizeInBytes < sizeof(ossia_wav_count))
    return;

  const auto count = ossia_read_le32(ext.pData);
  const auto size = ext.dataSizeInBytes - sizeof(ossia_wav_count);
  if(size % sizeof(T) || count != size / sizeof(T))
    return;

  // Multiple chunks can each add just one record. Reserve for a full table
  // on first use, then grow geometrically instead of copying every prefix.
  const auto grow = [count](auto& table) {
    const auto needed = table.size() + count;
    if(needed > table.capacity())
      table.reserve(std::max(needed, 2 * table.capacity()));
  };
  (grow(tables), ...);

  const auto* p = ext.pData + sizeof(ossia_wav_count);
  for(uint32_t i = 0; i < count; ++i, p += sizeof(T))
    add(record<T>(p));
}

void readBeatMarkers(
    WavMetadata& meta, const drwav_unknown_metadata& ext, uint64_t frames)
{
  const auto add = [&](const ossia_wav_bmrk& r) {
    const auto position = ossia_read_le64(r.position);
    const auto value = std::bit_cast<float>(ossia_read_le32(r.value_f32));
    if(position <= frames && ossia::safe_isfinite(value))
      meta.beatMarkers.push_back({position, ossia_read_le64(r.position2), value});
  };
  readTable<ossia_wav_bmrk>(ext, add, meta.beatMarkers);
}

void readTransients(
    WavMetadata& meta, const drwav_unknown_metadata& ext, uint64_t frames)
{
  const auto add = [&](const ossia_wav_dtbt& r) {
    const auto position = ossia_read_le64(r.position);
    const auto value = std::bit_cast<float>(ossia_read_le32(r.value_f32));
    if(position > frames || !ossia::safe_isfinite(value))
      return;
    meta.transients.push_back(position);
    meta.transientValues.push_back(value);
  };
  readTable<ossia_wav_dtbt>(ext, add, meta.transients, meta.transientValues);
}

struct IxmlTags
{
  std::optional<double> tempo;
  std::optional<double> upbeat;
  std::optional<uint32_t> beats;
  uint16_t numerator{};
  uint16_t denominator{};
  std::optional<bool> tempoSync;
};

struct IxmlAttribute
{
  QString name;
  QString value;
  uint16_t numerator{};
  uint16_t denominator{};
};

IxmlAttribute readIxmlAttribute(QXmlStreamReader& xml)
{
  IxmlAttribute attr;
  while(xml.readNextStartElement())
  {
    if(xml.name() == QLatin1String("NAME"))
      attr.name = xml.readElementText();
    else if(xml.name() == QLatin1String("VALUE"))
      attr.value = xml.readElementText().trimmed();
    else if(xml.name() == QLatin1String("NUMERATOR"))
      attr.numerator = xml.readElementText().toUShort();
    else if(xml.name() == QLatin1String("DENOMINATOR"))
      attr.denominator = xml.readElementText().toUShort();
    else
      xml.skipCurrentElement();
  }
  return attr;
}

void applyIxmlAttribute(IxmlTags& tags, const IxmlAttribute& attr)
{
  const auto& [name, value, numerator, denominator] = attr;
  if(name == QLatin1String("MusicalTempo"))
  {
    const double tempo = value.toDouble();
    if(AudioLoopMetadata::validTempo(tempo))
      tags.tempo = tempo;
  }
  else if(name == QLatin1String("MusicalUpbeat"))
  {
    bool ok{};
    const double upbeat = value.toDouble(&ok);
    if(ok && ossia::safe_isfinite(upbeat))
      tags.upbeat = upbeat;
  }
  else if(name == QLatin1String("MusicalSignature"))
  {
    if(numerator && denominator)
    {
      tags.numerator = numerator;
      tags.denominator = denominator;
    }
  }
  else if(name == QLatin1String("MusicalBeats"))
  {
    if(const auto beats = value.toUInt())
      tags.beats = beats;
  }
  else if(name == QLatin1String("TempoSync"))
  {
    if(value == QLatin1String("0") || value == QLatin1String("1"))
      tags.tempoSync = value == QLatin1String("1");
  }
}

template <typename F>
void forEachChild(QXmlStreamReader& xml, QLatin1String name, F read)
{
  while(xml.readNextStartElement())
  {
    if(xml.name() == name)
      read();
    else
      xml.skipCurrentElement();
  }
}

// Parse only Steinberg's ATTR list, not similarly named production notes.
void readIxml(WavMetadata& meta, const drwav_unknown_metadata& ext)
{
  auto size = ext.dataSizeInBytes;
  while(size && !ext.pData[size - 1])
    --size;

  const auto bytes
      = QByteArray::fromRawData(reinterpret_cast<const char*>(ext.pData), size);
  QXmlStreamReader xml(bytes);
  if(!xml.readNextStartElement() || xml.name() != QLatin1String("BWFXML"))
    return;

  IxmlTags tags;
  forEachChild(xml, QLatin1String("STEINBERG"), [&] {
    forEachChild(xml, QLatin1String("ATTR_LIST"), [&] {
      forEachChild(xml, QLatin1String("ATTR"), [&] {
        applyIxmlAttribute(tags, readIxmlAttribute(xml));
      });
    });
  });

  while(!xml.atEnd())
    xml.readNext();
  if(xml.hasError())
    return;

  meta.numerator = tags.numerator;
  meta.denominator = tags.denominator;
  meta.ixmlTempo = tags.tempo;
  meta.ixmlBeats = tags.beats;
  meta.ixmlUpbeat = tags.upbeat;
  meta.ixmlTempoSync = tags.tempoSync;
}

enum class AppleField
{
  None,
  Instrument,
  Category,
  Descriptors
};

AppleField appleField(std::string_view key)
{
  if(key == "instrument")
    return AppleField::Instrument;
  if(key == "instrumentCategory")
    return AppleField::Category;
  if(key == "descriptors")
    return AppleField::Descriptors;
  return AppleField::None;
}

void applyAppleTag(WavMetadata& meta, AppleField field, std::string_view text)
{
  const auto value = QString::fromUtf8(text.data(), text.size());
  switch(field)
  {
    case AppleField::Instrument:
      meta.instrumentName = value;
      break;
    case AppleField::Category:
      meta.instrumentCategory = value;
      break;
    case AppleField::Descriptors:
      if(meta.descriptors.size() < 128)
        meta.descriptors.push_back(value);
      break;
    case AppleField::None:
      break;
  }
}

// Apple's archived dictionary is not a property list. Read only the short
// NSString records used for loop classification, never instantiate objects.
// Other typedstream versions and fields remain available in the raw chunk.
void readAppleTags(WavMetadata& meta, std::string_view bytes)
{
  if(!bytes.starts_with("\x04\x0btypedstream")
     && !bytes.starts_with("\x04\x0bstreamtyped"))
    return;

  auto field = AppleField::None;
  while(bytes.size() >= 5)
  {
    if(!bytes.starts_with("\x84\x01+") && !bytes.starts_with("\x84\x97\x98"))
    {
      bytes.remove_prefix(1);
      continue;
    }

    const auto size = static_cast<unsigned char>(bytes[3]);
    bytes.remove_prefix(4);
    if(size >= 128 || size >= bytes.size() || bytes[size] != char(0x86))
      return;

    const auto text = bytes.substr(0, size);
    bytes.remove_prefix(size + 1);

    if(const auto key = appleField(text); key != AppleField::None)
    {
      field = key;
      continue;
    }

    applyAppleTag(meta, field, text);
    const bool moreDescriptors
        = field == AppleField::Descriptors && !bytes.starts_with("\x86");
    if(!moreDescriptors)
      field = AppleField::None;
  }
}

WavWriter readWriter(const drwav_list_info_text& text)
{
  if(!text.pString || text.stringLength > 13)
    return WavWriter::Other;

  const std::string_view name{text.pString, qstrnlen(text.pString, text.stringLength)};
  if(name == "Edison")
    return WavWriter::Edison;
  if(name == "FL Studio 10")
    return WavWriter::FLStudio10;
  if(name == "FL Studio 20")
    return WavWriter::FLStudio20;
  return WavWriter::Other;
}

std::optional<double> readCueTempo(const drwav_list_label_or_note& text)
{
  if(!text.pString || text.stringLength > 64)
    return {};

  // Producers sometimes include multiple NULs in the declared length.
  const auto size = qsizetype(qstrnlen(text.pString, text.stringLength));
  const auto label = QString::fromLatin1(text.pString, size).trimmed();
  if(!label.startsWith(QLatin1String("Tempo:"), Qt::CaseInsensitive))
    return {};

  const double bpm = label.mid(6).toDouble();
  if(!AudioLoopMetadata::validTempo(bpm))
    return {};
  return bpm;
}

void readUnknownChunk(
    WavMetadata& meta, const drwav_unknown_metadata& ext, WavSource& source)
{
  if(ext.chunkLocation != drwav_metadata_location_top_level || !ext.pData)
    return;

  const std::string_view id{reinterpret_cast<const char*>(ext.id), 4};
  if(id == "strc")
    readMarkers(meta, ext, source.frames);
  else if(id == "bmrk")
    readBeatMarkers(meta, ext, source.frames);
  else if(id == "dtbt")
    readTransients(meta, ext, source.frames);
  else if(id == "iXML")
    readIxml(meta, ext);
  else if(id == "AFAn")
  {
    const std::string_view bytes{
        reinterpret_cast<const char*>(ext.pData), ext.dataSizeInBytes};
    source.hasAppleWaveform = bytes.starts_with("\x04\x0bstreamtyped");
  }
  else if(id == "AFmd")
    readAppleTags(meta, {reinterpret_cast<const char*>(ext.pData), ext.dataSizeInBytes});
  else if(id == "BWBM")
  {
    // Conflicting definitions have no ordering rule.
    if(source.hasBeatMap)
      meta.bitwigBeatMap.clear();
    else
      readBeatMap(meta, ext);
    source.hasBeatMap = true;
  }
}
}

WavMetadata::WavMetadata(drwav& wav, const WavProbeExtras& extras, const QString& path)
    : chunks{ossia::wav_metadata_views(&wav)}
    , dataOffset{wav.dataChunkDataPos}
    , dataSize{wav.dataChunkDataSize}
    , format{wav.fmt}
    , instrument{extras.instrument}
    , sampler84{extras.sampler84}
    , m_allocator{wav.allocationCallbacks}
{
  WavSource source{.frames = wav.totalPCMFrameCount, .rate = wav.sampleRate};
  for(const auto& chunk : std::span{wav.pMetadata, wav.metadataCount})
    readChunk(chunk, source);
  if(!sampler && sampler84)
    recoverSampler();

  resolveWavImport(*this, source, path);

  m_storage = drwav_take_ownership_of_metadata(&wav);
}

void WavMetadata::readChunk(const drwav_metadata& chunk, WavSource& source)
{
  switch(chunk.type)
  {
    case drwav_metadata_type_acid:
      acid = &chunk.data.acid;
      break;
    case drwav_metadata_type_inst:
      instrument = chunk.data.inst;
      break;
    case drwav_metadata_type_smpl:
      m_sampler = std::bit_cast<ossia::wav_sampler_view>(chunk.data.smpl);
      sampler = &m_sampler;
      break;
    case drwav_metadata_type_list_info_software:
      source.writer = readWriter(chunk.data.infoText);
      break;
    case drwav_metadata_type_list_label:
      if(const auto bpm = readCueTempo(chunk.data.labelOrNote))
        cueTempo = bpm;
      break;
    case drwav_metadata_type_unknown:
      readUnknownChunk(*this, chunk.data.unknown, source);
      break;
    default:
      break;
  }
}

void WavMetadata::recoverSampler()
{
  const auto h = record<ossia_wav_smpl>(sampler84->data());
  if(ossia_read_le32(h.loop_count) != 1 || ossia_read_le32(h.sampler_data_bytes) != 48)
    return;

  const auto* loopRecord = sampler84->data() + sizeof h;
  const auto l = record<ossia_wav_smpl_loop>(loopRecord);
  m_recoveredLoop
      = {.cuePointId = ossia_read_le32(l.cue_id),
         .type = ossia_read_le32(l.type),
         .firstSampleOffset = ossia_read_le32(l.first),
         .lastSampleOffset = ossia_read_le32(l.last_inclusive),
         .sampleFraction = ossia_read_le32(l.fraction),
         .playCount = ossia_read_le32(l.play_count)};
  m_sampler
      = {ossia_read_le32(h.manufacturer),
         ossia_read_le32(h.product),
         ossia_read_le32(h.sample_period_ns),
         ossia_read_le32(h.unity_note),
         ossia_read_le32(h.pitch_fraction),
         ossia_read_le32(h.smpte_format),
         ossia_read_le32(h.smpte_offset),
         1,
         24,
         &m_recoveredLoop,
         loopRecord + sizeof l};
  sampler = &m_sampler;
}

WavMetadata::~WavMetadata()
{
  drwav_free(m_storage, &m_allocator);
}
}
