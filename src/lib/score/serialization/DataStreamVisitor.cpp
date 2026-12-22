// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "DataStreamVisitor.hpp"

#include <score/application/ApplicationContext.hpp>

#include <QIODevice>
#include <QSysInfo>
#include <QtEndian>

#include <algorithm>
#include <cstring>
#include <stdexcept>

DataStreamReader::DataStreamReader()
    : components{score::AppComponents()}
{
}

DataStreamReader::DataStreamReader(QByteArray* array)
    : m_stream_impl{array, QIODevice::WriteOnly}
    , components{score::AppComponents()}
{
  m_stream_impl.setVersion(QDataStream::Qt_DefaultCompiledVersion);
}

DataStreamReader::DataStreamReader(QIODevice* dev)
    : m_stream_impl{dev}
    , components{score::AppComponents()}
{
}

DataStreamWriter::DataStreamWriter()
    : components{score::AppComponents()}
{
}

DataStreamWriter::DataStreamWriter(const QByteArray& array)
    : components{score::AppComponents()}
    , m_stream_impl{array}
{
  m_stream_impl.setVersion(QDataStream::Qt_DefaultCompiledVersion);
}

DataStreamWriter::DataStreamWriter(QIODevice* dev)
    : components{score::AppComponents()}
    , m_stream_impl{dev}
{
}

void DataStreamWriter::checkDelimiter()
{
  int val{};
  m_stream >> val;

  if(val != int32_t(0xDEADBEEF))
  {
    SCORE_BREAKPOINT;
    throw std::runtime_error("Corrupt save file.");
  }
}

QDataStream& operator<<(QDataStream& stream, const std::string& obj)
{
  uint32_t size = obj.size();
  stream << size;

  stream.writeRawData(obj.data(), size);
  return stream;
}

QDataStream& operator>>(QDataStream& stream, std::string& obj)
{
  uint32_t n = 0;
  stream >> n;
  obj.resize(n);

  char* addr = n > 0 ? &obj[0] : nullptr;
  stream.readRawData(addr, n);

  return stream;
}

namespace score
{
namespace
{
// Doubles per device access: the swap buffer is on the stack, and the length
// of a raw read or write is an int before Qt 6.7.
constexpr std::size_t doublesPerBlock = 4096;

bool swapsDoubles(const QDataStream& s) noexcept
{
  return (s.byteOrder() == QDataStream::BigEndian)
         != (QSysInfo::ByteOrder == QSysInfo::BigEndian);
}

void toStreamOrder(const QDataStream& s, const void* in, qsizetype n, void* out)
{
  if(s.byteOrder() == QDataStream::BigEndian)
    qToBigEndian<double>(in, n, out);
  else
    qToLittleEndian<double>(in, n, out);
}

//! In place.
void fromStreamOrder(const QDataStream& s, void* data, qsizetype n)
{
  if(s.byteOrder() == QDataStream::BigEndian)
    qFromBigEndian<double>(data, n, data);
  else
    qFromLittleEndian<double>(data, n, data);
}

//! QDataStream::operator<<(double) writes a float then.
bool doublesAsFloats(const QDataStream& s) noexcept
{
  return s.version() >= QDataStream::Qt_4_6
         && s.floatingPointPrecision() == QDataStream::SinglePrecision;
}
}

void writeDoubles(QDataStream& stream, const void* doubles, std::size_t count)
{
  const auto* in = static_cast<const char*>(doubles);
  if(doublesAsFloats(stream))
  {
    for(std::size_t i = 0; i < count; i++)
    {
      double d;
      std::memcpy(&d, in + i * sizeof(double), sizeof(double));
      stream << d;
    }
    return;
  }

  const bool swap = swapsDoubles(stream);
  alignas(double) char swapped[doublesPerBlock * sizeof(double)];
  while(count > 0)
  {
    const std::size_t n = std::min(count, doublesPerBlock);
    const int bytes = int(n * sizeof(double));
    const char* block = in;
    if(swap)
    {
      toStreamOrder(stream, in, qsizetype(n), swapped);
      block = swapped;
    }
    if(stream.writeRawData(block, bytes) != bytes)
      return;
    in += bytes;
    count -= n;
  }
}

void readDoubles(QDataStream& stream, void* doubles, std::size_t count)
{
  auto* out = static_cast<char*>(doubles);
  if(doublesAsFloats(stream))
  {
    for(std::size_t i = 0; i < count; i++)
    {
      double d;
      stream >> d;
      std::memcpy(out + i * sizeof(double), &d, sizeof(double));
    }
    return;
  }

  const bool swap = swapsDoubles(stream);
  std::size_t done = 0;
  while(done < count)
  {
    const std::size_t n = std::min(count - done, doublesPerBlock);
    char* block = out + done * sizeof(double);
    const int got = stream.readRawData(block, int(n * sizeof(double)));
    // A double cut by the end of the stream reads as 0, as with operator>>.
    const std::size_t whole = got > 0 ? std::size_t(got) / sizeof(double) : 0;
    if(swap)
      fromStreamOrder(stream, block, qsizetype(whole));
    done += whole;
    if(whole < n)
      break;
  }
  if(done < count)
    std::memset(out + done * sizeof(double), 0, (count - done) * sizeof(double));
}
}
