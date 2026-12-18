// The only file that uses nanoarrow's IPC footer API (ArrowIpcFooter,
// ArrowIpcFileBlock, ArrowIpcDecoder{Peek,Verify,Decode}Footer and
// ArrowIpcDecoder::footer). nanoarrow 0.10 documents it as "only public for use
// in integration testing": it may change in a later version, which has to be
// checked here when the submodule moves.
//
// A file is read through it because nanoarrow has no random-access file
// reader: the footer lists the record batches, then each one is
// VerifyHeader / DecodeHeader / DecodeArrayView(field) for the fields asked
// for, which only decompresses those. nanoarrow does not give the row count
// of a batch without decoding a field, so it is read from the verified
// RecordBatch flatbuffer here.
#include "ArrowIpc.hpp"

#include <nanoarrow/nanoarrow.h>
#include <nanoarrow/nanoarrow_ipc.h>

#include <QObject>

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace Dataset::detail
{
namespace
{
template <class T>
T rd_le(const uint8_t* p) noexcept
{
  T v;
  std::memcpy(&v, p, sizeof(T));
  return v;
}

// A field of a flatbuffer table, null when absent
const uint8_t* fb_field(const uint8_t* table, int field) noexcept
{
  const uint8_t* vt = table - rd_le<int32_t>(table);
  const uint16_t vtsize = rd_le<uint16_t>(vt);
  const int voff = 4 + 2 * field;
  if(voff + 2 > vtsize)
    return nullptr;
  const uint16_t fo = rd_le<uint16_t>(vt + voff);
  return fo ? table + fo : nullptr;
}

//! RecordBatch.length of a message that ArrowIpcDecoderVerifyHeader accepted:
//! the offsets followed here are inside the verified flatbuffer.
int64_t recordBatchLength(const uint8_t* block) noexcept
{
  const int32_t prefix = rd_le<uint32_t>(block) == 0xFFFFFFFFu ? 8 : 4;
  const uint8_t* buf = block + prefix;
  const uint8_t* msg = buf + rd_le<uint32_t>(buf);
  const uint8_t* hdr = fb_field(msg, 2); // Message.header
  if(!hdr)
    return -1;
  const uint8_t* rb = hdr + rd_le<uint32_t>(hdr);
  const uint8_t* len = fb_field(rb, 0); // RecordBatch.length
  return len ? rd_le<int64_t>(len) : 0;
}

int64_t countFields(const ArrowSchema* s) noexcept
{
  int64_t n = 1;
  for(int64_t i = 0; i < s->n_children; i++)
    n += countFields(s->children[i]);
  return n;
}

bool hasDictionary(const ArrowSchema* s) noexcept
{
  if(s->dictionary)
    return true;
  for(int64_t i = 0; i < s->n_children; i++)
    if(hasDictionary(s->children[i]))
      return true;
  return false;
}

QString codecError(int codec)
{
  return QObject::tr(
             "The file is compressed with %1, which this build of score cannot "
             "decompress")
      .arg(codec == NANOARROW_IPC_COMPRESSION_TYPE_LZ4_FRAME ? QStringLiteral("LZ4")
                                                             : QStringLiteral("ZSTD"));
}

QString arrowError(const char* what, const ArrowError& e)
{
  return QObject::tr("Arrow: %1 (%2)").arg(QLatin1String(what), QString::fromUtf8(e.message));
}

struct MemoryInput
{
  const uint8_t* data{};
  int64_t size{};
  int64_t pos{};
};

ArrowErrorCode readMemory(
    ArrowIpcInputStream* s, uint8_t* buf, int64_t n, int64_t* read, ArrowError*)
{
  auto* in = static_cast<MemoryInput*>(s->private_data);
  const int64_t k = std::clamp<int64_t>(in->size - in->pos, 0, n);
  if(k > 0)
    std::memcpy(buf, in->data + in->pos, k);
  in->pos += k;
  *read = k;
  return NANOARROW_OK;
}

void releaseMemory(ArrowIpcInputStream* s)
{
  s->release = nullptr;
}
}

struct ArrowIpcSource::Impl
{
  const uint8_t* data{};
  int64_t size{};
  ArrowError err{};
  ArrowSchema schema{};

  // File read through its footer
  bool footer{};
  ArrowIpcDecoder dec{};
  bool decInit{};
  std::vector<ArrowIpcFileBlock> blocks;
  std::vector<int64_t> blockRows;
  std::vector<int64_t> fieldIndex;
  int64_t rows{-1};
  ArrowBufferView body{};

  // Stream, read in order
  MemoryInput input{};
  ArrowArrayStream stream{};
  ArrowArray array{};
  ArrowArrayView view{};
  bool viewInit{};

  int64_t current{-1};
  int64_t currentRows{};

  ~Impl()
  {
    if(array.release)
      array.release(&array);
    if(viewInit)
      ArrowArrayViewReset(&view);
    if(stream.release)
      stream.release(&stream);
    if(decInit)
      ArrowIpcDecoderReset(&dec);
    if(schema.release)
      schema.release(&schema);
  }

  bool openFooter(QString& error)
  {
    if(ArrowIpcDecoderInit(&dec) != NANOARROW_OK)
    {
      error = QObject::tr("Arrow: cannot create a decoder");
      return false;
    }
    decInit = true;

    const ArrowBufferView all{{data}, size};
    if(ArrowIpcDecoderVerifyFooter(&dec, all, &err) != NANOARROW_OK
       || ArrowIpcDecoderDecodeFooter(&dec, all, &err) != NANOARROW_OK)
    {
      error = arrowError("invalid file footer", err);
      return false;
    }
    if(ArrowSchemaDeepCopy(&dec.footer->schema, &schema) != NANOARROW_OK)
    {
      error = QObject::tr("Arrow: cannot copy the schema");
      return false;
    }

    // nanoarrow decodes dictionaries only in its stream reader
    if(hasDictionary(&schema))
    {
      const int64_t footerLen = rd_le<int32_t>(data + size - 10);
      const int64_t end = size - 10 - footerLen;
      if(footerLen < 0 || end < 8)
      {
        error = QObject::tr("Arrow: invalid file footer");
        return false;
      }
      return openStream(8, end, error);
    }

    if(ArrowIpcDecoderSetSchema(&dec, &schema, &err) != NANOARROW_OK)
    {
      error = arrowError("unsupported schema", err);
      return false;
    }

    const auto& bb = dec.footer->record_batch_blocks;
    const auto nb = std::size_t(bb.size_bytes) / sizeof(ArrowIpcFileBlock);
    blocks.resize(nb);
    if(nb > 0)
      std::memcpy(blocks.data(), bb.data, nb * sizeof(ArrowIpcFileBlock));

    // The rows of each batch, from headers all verified here
    blockRows.resize(nb);
    rows = 0;
    for(std::size_t i = 0; i < nb; i++)
    {
      if(!header(i, error))
        return false;
      const int64_t n = recordBatchLength(data + blocks[i].offset);
      if(n < 0)
      {
        error = QObject::tr("Arrow: record batch %1 has no length").arg(i);
        return false;
      }
      blockRows[i] = n;
      if(n > std::numeric_limits<int64_t>::max() - rows)
      {
        error = QObject::tr("Arrow: the record batches have too many rows");
        return false;
      }
      rows += n;
    }

    // Field index of each column in the flattened field tree
    fieldIndex.resize(schema.n_children);
    int64_t f = 0;
    for(int64_t c = 0; c < schema.n_children; c++)
    {
      fieldIndex[c] = f;
      f += countFields(schema.children[c]);
    }
    footer = true;
    return true;
  }

  //! Verifies and decodes the header of block i; sets `body`.
  bool header(std::size_t i, QString& error)
  {
    // Each part against what is left of the file: the three fields of the
    // footer are the file's to choose, and their sum can wrap
    const auto& b = blocks[i];
    if(b.offset < 8 || b.metadata_length < 8 || b.body_length < 0 || b.offset > size
       || b.metadata_length > size - b.offset
       || b.body_length > size - b.offset - b.metadata_length)
    {
      error = QObject::tr("Arrow: record batch %1 is outside of the file").arg(i);
      return false;
    }
    const ArrowBufferView h{{data + b.offset}, b.metadata_length};
    if(ArrowIpcDecoderVerifyHeader(&dec, h, &err) != NANOARROW_OK
       || ArrowIpcDecoderDecodeHeader(&dec, h, &err) != NANOARROW_OK)
    {
      error = arrowError("invalid record batch", err);
      return false;
    }
    if(dec.message_type != NANOARROW_IPC_MESSAGE_TYPE_RECORD_BATCH)
    {
      error = QObject::tr("Arrow: block %1 is not a record batch").arg(i);
      return false;
    }
    if((dec.codec == NANOARROW_IPC_COMPRESSION_TYPE_LZ4_FRAME && !arrowHasLZ4())
       || (dec.codec == NANOARROW_IPC_COMPRESSION_TYPE_ZSTD && !arrowHasZstd()))
    {
      error = codecError(dec.codec);
      return false;
    }
    body = ArrowBufferView{{data + b.offset + b.metadata_length}, b.body_length};
    return true;
  }

  bool openStream(int64_t begin, int64_t end, QString& error)
  {
    input = {data + begin, end - begin, 0};
    ArrowIpcInputStream in{&readMemory, &releaseMemory, &input};
    ArrowIpcArrayStreamReaderOptions opt{-1, 0, NANOARROW_VALIDATION_LEVEL_FULL};
    if(ArrowIpcArrayStreamReaderInit(&stream, &in, &opt) != NANOARROW_OK)
    {
      error = QObject::tr("Arrow: cannot read the stream");
      return false;
    }
    if(schema.release)
      schema.release(&schema);
    if(stream.get_schema(&stream, &schema) != NANOARROW_OK)
    {
      error = streamError("cannot read the schema");
      return false;
    }
    if(ArrowArrayViewInitFromSchema(&view, &schema, &err) != NANOARROW_OK)
    {
      error = arrowError("unsupported schema", err);
      return false;
    }
    viewInit = true;
    footer = false;
    return true;
  }

  QString streamError(const char* what)
  {
    const char* msg = stream.release ? stream.get_last_error(&stream) : nullptr;
    const QString m = msg ? QString::fromUtf8(msg) : QString{};
    if(m.contains(QLatin1String("not supported by this build")))
      return codecError(
          m.contains(QLatin1String("value 1")) ? NANOARROW_IPC_COMPRESSION_TYPE_LZ4_FRAME
                                               : NANOARROW_IPC_COMPRESSION_TYPE_ZSTD);
    return QObject::tr("Arrow: %1 (%2)").arg(QLatin1String(what), m);
  }

  bool nextStream(QString& error)
  {
    if(array.release)
      array.release(&array);
    if(stream.get_next(&stream, &array) != NANOARROW_OK)
    {
      error = streamError("invalid record batch");
      return false;
    }
    if(!array.release)
      return false;
    if(ArrowArrayViewSetArray(&view, &array, &err) != NANOARROW_OK
       || ArrowArrayViewValidate(&view, NANOARROW_VALIDATION_LEVEL_FULL, &err)
              != NANOARROW_OK)
    {
      error = arrowError("invalid record batch", err);
      return false;
    }
    if(view.n_children != schema.n_children)
    {
      error = QObject::tr("Arrow: a record batch does not match the schema");
      return false;
    }
    current++;
    currentRows = array.length;
    return true;
  }
};

ArrowIpcSource::ArrowIpcSource()
    : m{std::make_unique<Impl>()}
{
}

ArrowIpcSource::~ArrowIpcSource() = default;

bool ArrowIpcSource::open(std::string_view bytes, QString& error)
{
  m->data = reinterpret_cast<const uint8_t*>(bytes.data());
  m->size = int64_t(bytes.size());
  if(bytes.starts_with("FEA1"))
  {
    error = QObject::tr(
        "This is a Feather version 1 file: only Feather version 2 (Arrow IPC) "
        "can be read. Save it again with a recent pyarrow or pandas");
    return false;
  }
  if(bytes.size() >= 8 + 10 && bytes.starts_with(std::string_view("ARROW1", 6))
     && bytes.ends_with(std::string_view("ARROW1", 6)))
    return m->openFooter(error);
  if(bytes.size() >= 8)
    return m->openStream(0, m->size, error);
  error = QObject::tr("Not an Arrow IPC file or stream");
  return false;
}

const ArrowSchema& ArrowIpcSource::schema() const noexcept
{
  return m->schema;
}

int ArrowIpcSource::columnCount() const noexcept
{
  return int(m->schema.n_children);
}

int64_t ArrowIpcSource::batchCount() const noexcept
{
  return m->footer ? int64_t(m->blocks.size()) : -1;
}

int64_t ArrowIpcSource::rowCount() const noexcept
{
  return m->footer ? m->rows : -1;
}

bool ArrowIpcSource::seek(int64_t i, QString& error)
{
  if(!m->footer)
  {
    if(i != m->current + 1)
    {
      error = QObject::tr("Arrow: a stream is read in order");
      return false;
    }
    return m->nextStream(error);
  }
  if(i < 0 || i >= int64_t(m->blocks.size()))
    return false;
  if(!m->header(std::size_t(i), error))
    return false;
  m->current = i;
  m->currentRows = m->blockRows[i];
  return true;
}

bool ArrowIpcSource::next(QString& error)
{
  return seek(m->current + 1, error);
}

int64_t ArrowIpcSource::batchRows() const noexcept
{
  return m->currentRows;
}

const ArrowArrayView* ArrowIpcSource::column(int c, QString& error)
{
  if(c < 0 || c >= m->schema.n_children || m->current < 0)
  {
    error = QObject::tr("Arrow: there is no column %1").arg(c);
    return nullptr;
  }
  if(!m->footer)
    return m->view.children[c];

  ArrowArrayView* v{};
  if(ArrowIpcDecoderDecodeArrayView(&m->dec, m->body, m->fieldIndex[c], &v, &m->err)
         != NANOARROW_OK
     || ArrowArrayViewValidate(v, NANOARROW_VALIDATION_LEVEL_FULL, &m->err) != NANOARROW_OK)
  {
    error = arrowError("invalid column data", m->err);
    return nullptr;
  }
  if(v->length != m->currentRows)
  {
    error = QObject::tr("Arrow: column %1 is not as long as its record batch").arg(c);
    return nullptr;
  }
  return v;
}

int64_t ArrowIpcSource::position() const noexcept
{
  if(m->footer)
  {
    if(m->current < 0 || m->current >= int64_t(m->blocks.size()))
      return 0;
    const auto& b = m->blocks[m->current];
    return b.offset + b.metadata_length + b.body_length;
  }
  return m->input.pos;
}

int64_t ArrowIpcSource::size() const noexcept
{
  return m->size;
}

bool arrowHasLZ4() noexcept
{
  return ArrowIpcGetLZ4DecompressionFunction() != nullptr;
}

bool arrowHasZstd() noexcept
{
  return ArrowIpcGetZstdDecompressionFunction() != nullptr;
}
}
