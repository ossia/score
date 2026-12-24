#include <Gfx/Calibration/Blending.hpp>
#include <Gfx/Graph/FloatImageIO.hpp>

#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QSaveFile>
#include <QtEndian>

#include <cmath>
#include <cstring>

namespace score::gfx
{

namespace
{
using blend::detail::parallelFor;
using blend::detail::parallelRows;

bool pfmIsSpace(char c)
{
  return c == ' ' || c == '\n' || c == '\r' || c == '\t';
}

bool pfmReadToken(const QByteArray& b, qsizetype& pos, QByteArray& tok)
{
  for(bool comment = false; pos < b.size(); pos++)
  {
    if(b[pos] == '#')
      comment = true;
    else if(b[pos] == '\n')
      comment = false;
    else if(!comment && !pfmIsSpace(b[pos]))
      break;
  }
  const qsizetype start = pos;
  while(pos < b.size() && !pfmIsSpace(b[pos]))
    pos++;
  tok = b.mid(start, pos - start);
  return !tok.isEmpty();
}
}

FloatImage parsePFM(const QByteArray& b, QString* error)
{
  FloatImage img;
  qsizetype pos = 0;
  QByteArray magic, w, h, scale;
  if(!pfmReadToken(b, pos, magic) || !pfmReadToken(b, pos, w) || !pfmReadToken(b, pos, h)
     || !pfmReadToken(b, pos, scale))
  {
    setFileError(error, QStringLiteral("truncated PFM header"));
    return {};
  }
  if(magic == "PF")
    img.channels = 3;
  else if(magic == "Pf")
    img.channels = 1;
  else
  {
    setFileError(error, QStringLiteral("not a PFM file"));
    return {};
  }

  bool okW{}, okH{}, okS{};
  img.width = w.toInt(&okW);
  img.height = h.toInt(&okH);
  const double s = scale.toDouble(&okS);
  if(!okW || !okH || !okS || img.width <= 0 || img.height <= 0 || s == 0.
     || img.width > 65536 || img.height > 65536)
  {
    setFileError(error, QStringLiteral("invalid PFM header"));
    return {};
  }
  if(pos + 1 < b.size() && b[pos] == '\r' && b[pos + 1] == '\n')
    pos++;
  if(pos >= b.size() || !pfmIsSpace(b[pos]))
  {
    setFileError(error, QStringLiteral("truncated PFM data"));
    return {};
  }
  pos++;

  const bool littleEndian = s < 0.;
  const std::size_t count = std::size_t(img.width) * img.height * img.channels;
  if(std::size_t(b.size() - pos) / sizeof(float) < count)
  {
    setFileError(error, QStringLiteral("truncated PFM data"));
    return {};
  }

  img.data.resize(count);
  const std::size_t rowFloats = std::size_t(img.width) * img.channels;
  const char* src = b.constData() + pos;
  parallelRows(img.height, 0, [&](int from, int to) {
    for(int y = from; y < to; y++)
    {
      float* dst = img.row(img.height - 1 - y);
      const char* s = src + y * rowFloats * sizeof(float);
      if(littleEndian)
        qFromLittleEndian<float>(s, rowFloats, dst);
      else
        qFromBigEndian<float>(s, rowFloats, dst);
    }
  });
  return img;
}

FloatImage readPFM(const QString& path, QString* error)
{
  QFile f{path};
  if(!f.open(QIODevice::ReadOnly))
  {
    setFileError(error, QStringLiteral("cannot open %1").arg(path));
    return {};
  }
  return parsePFM(f.readAll(), error);
}

QByteArray encodePFM(const FloatImage& img)
{
  return encodePFM(img, 0, img.channels);
}

QByteArray encodePFM(const FloatImage& img, int first, int channels)
{
  if(!img.valid() || (channels != 1 && channels != 3) || first < 0
     || first + channels > img.channels)
    return {};
  QByteArray out = QByteArray(channels == 3 ? "PF\n" : "Pf\n")
                   + QByteArray::number(img.width) + ' ' + QByteArray::number(img.height)
                   + "\n-1.0\n";
  const std::size_t rowBytes = std::size_t(img.width) * channels * sizeof(float);
  const qsizetype header = out.size();
  out.resize(header + qsizetype(rowBytes * img.height));
  char* const data = out.data() + header;
  parallelRows(img.height, 0, [&](int from, int to) {
    for(int y = from; y < to; y++)
    {
      const float* src = img.row(img.height - 1 - y) + first;
      char* dst = data + y * rowBytes;
      if(channels == img.channels)
      {
        qToLittleEndian<float>(src, qsizetype(img.width) * channels, dst);
        continue;
      }
      for(int x = 0; x < img.width; x++, src += img.channels)
        for(int c = 0; c < channels; c++, dst += sizeof(float))
          qToLittleEndian(src[c], dst);
    }
  });
  return out;
}

bool writePFM(const QString& path, const FloatImage& img, QString* error)
{
  const QByteArray bytes = encodePFM(img);
  if(bytes.isEmpty())
  {
    setFileError(error, QStringLiteral("a PFM holds 1 or 3 channels"));
    return false;
  }
  return writeFileAtomic(path, bytes, error);
}

bool writeFileAtomic(const QString& path, const QByteArray& bytes, QString* error)
{
  QSaveFile f{path};
  if(!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit())
  {
    setFileError(error, QStringLiteral("cannot write %1").arg(path));
    return false;
  }
  return true;
}

QString validMapPath(const QString& pfmPath)
{
  QString base = pfmPath;
  if(base.endsWith(QStringLiteral(".pfm"), Qt::CaseInsensitive))
    base.chop(4);
  if(base.endsWith(QStringLiteral(".xyz"), Qt::CaseInsensitive))
    base.chop(4);
  return base + QStringLiteral(".valid.pfm");
}

FloatImage toRGBA(const FloatImage& img)
{
  if(!img.valid())
    return {};
  if(img.channels == 4)
    return img;
  FloatImage out;
  out.width = img.width;
  out.height = img.height;
  out.channels = 4;
  out.data.resize(std::size_t(img.width) * img.height * 4);
  parallelRows(img.height, 0, [&](int from, int to) {
    for(std::size_t i = std::size_t(from) * img.width; i < std::size_t(to) * img.width;
        i++)
    {
      float* d = out.data.data() + i * 4;
      const float* s = img.data.data() + i * img.channels;
      switch(img.channels)
      {
        case 1:
          d[0] = d[1] = d[2] = s[0];
          d[3] = 1.f;
          break;
        case 2:
          d[0] = s[0];
          d[1] = s[1];
          d[2] = 0.f;
          d[3] = 1.f;
          break;
        default:
          d[0] = s[0];
          d[1] = s[1];
          d[2] = s[2];
          d[3] = 1.f;
          break;
      }
    }
  });
  return out;
}

FloatImage loadFloatImageRGBA(const QString& path, QString* error)
{
  if(path.endsWith(QStringLiteral(".pfm"), Qt::CaseInsensitive))
  {
    FloatImage img = readPFM(path, error);
    if(!img.valid())
      return {};
    FloatImage rgba = toRGBA(img);
    if(img.channels == 3)
    {
      const QString validPath = validMapPath(path);
      if(validPath != path && QFileInfo::exists(validPath))
      {
        const FloatImage valid = readPFM(validPath);
        if(valid.valid() && valid.width == img.width && valid.height == img.height)
        {
          parallelRows(img.height, 0, [&](int from, int to) {
            for(std::size_t i = std::size_t(from) * img.width;
                i < std::size_t(to) * img.width; i++)
              rgba.data[i * 4 + 3] = valid.data[i * valid.channels];
          });
        }
        else
        {
          qWarning().noquote()
              << QStringLiteral(
                     "The validity map %1 (%2x%3) cannot be used with the %4x%5 map and "
                     "is ignored")
                     .arg(validPath)
                     .arg(valid.width)
                     .arg(valid.height)
                     .arg(img.width)
                     .arg(img.height);
        }
      }
    }
    return rgba;
  }

  QImage qimg{path};
  if(qimg.isNull())
  {
    setFileError(error, QStringLiteral("cannot read %1").arg(path));
    return {};
  }
  return toFloatImageRGBA(qimg);
}

FloatImage toFloatImageRGBA(const QImage& src)
{
  if(src.isNull())
    return {};
  const QImage qimg = src.convertToFormat(QImage::Format_RGBA32FPx4);
  FloatImage out;
  out.width = qimg.width();
  out.height = qimg.height();
  out.channels = 4;
  out.data.resize(std::size_t(out.width) * out.height * 4);
  for(int y = 0; y < out.height; y++)
    std::memcpy(out.row(y), qimg.constScanLine(y), std::size_t(out.width) * 4 * sizeof(float));
  return out;
}

bool writeFloatImageSplit(const QString& basePath, const FloatImage& img, QString* error)
{
  if(!img.valid())
  {
    setFileError(error, QStringLiteral("empty image"));
    return false;
  }
  if(img.channels == 1 || img.channels == 3)
    return writePFM(basePath + QStringLiteral(".pfm"), img, error);

  const FloatImage converted = img.channels == 4 ? FloatImage{} : toRGBA(img);
  const FloatImage& rgba = img.channels == 4 ? img : converted;
  QString errors[2];
  bool written[2]{};
  parallelFor(2, 0, [&](int i) {
    written[i] = writeFileAtomic(
        basePath + (i == 0 ? QStringLiteral(".xyz.pfm") : QStringLiteral(".valid.pfm")),
        i == 0 ? encodePFM(rgba, 0, 3) : encodePFM(rgba, 3, 1), &errors[i]);
  });
  for(int i = 0; i < 2; i++)
    if(!written[i])
    {
      setFileError(error, errors[i]);
      return false;
    }
  return true;
}
}
