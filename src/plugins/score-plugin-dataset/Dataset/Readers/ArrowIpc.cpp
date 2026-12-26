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

#include <Dataset/Reader.hpp>
#include <Dataset/Readers/MappedFile.hpp>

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

//! The vector of a flatbuffer table's field, and its length
const uint8_t* fb_vector(const uint8_t* table, int field, uint32_t& n) noexcept
{
  n = 0;
  const uint8_t* f = fb_field(table, field);
  if(!f)
    return nullptr;
  const uint8_t* v = f + rd_le<uint32_t>(f);
  n = rd_le<uint32_t>(v);
  return v + 4;
}

//! The most @p n compressed bytes can give. LZ4: a sequence of 3 + k bytes
//! gives at most 19 + 255 k bytes. ZSTD: a 4-byte RLE block at most 128 KiB.
int64_t maxDecompressed(bool lz4, int64_t n) noexcept
{
  const int64_t ratio = lz4 ? 255 : 32768;
  return n > std::numeric_limits<int64_t>::max() / ratio
             ? std::numeric_limits<int64_t>::max()
             : n * ratio;
}

//! nanoarrow allocates the uncompressed length that heads each compressed
//! buffer before decompressing it: a length the file chooses, which is checked
//! here against what the compressed bytes can hold. @p message is a record or
//! dictionary batch whose header ArrowIpcDecoderVerifyHeader accepted, so the
//! offsets followed are inside the verified flatbuffer; @p body is its body.
bool checkCompressedLengths(
    const uint8_t* message, const uint8_t* body, int64_t bodyLength, QString& error)
{
  const int32_t prefix = rd_le<uint32_t>(message) == 0xFFFFFFFFu ? 8 : 4;
  const uint8_t* buf = message + prefix;
  const uint8_t* msg = buf + rd_le<uint32_t>(buf);
  const uint8_t* type = fb_field(msg, 1); // Message.header_type
  const uint8_t* hdr = fb_field(msg, 2);  // Message.header
  if(!type || !hdr)
    return true;
  const uint8_t* rb = hdr + rd_le<uint32_t>(hdr);
  switch(*type)
  {
    case 2: // DictionaryBatch: its RecordBatch is its field "data"
      if(const uint8_t* d = fb_field(rb, 1))
        rb = d + rd_le<uint32_t>(d);
      else
        return true;
      break;
    case 3: // RecordBatch
      break;
    default:
      return true;
  }

  const uint8_t* comp = fb_field(rb, 3); // RecordBatch.compression
  if(!comp)
    return true;
  comp += rd_le<uint32_t>(comp);
  // BodyCompression.codec is the flatbuffer's CompressionType, LZ4_FRAME = 0
  // (also when absent) and ZSTD = 1: not nanoarrow's ArrowIpcCompressionType,
  // which starts with NONE = 0.
  const uint8_t* codecField = fb_field(comp, 0);
  const bool lz4 = !codecField || *codecField == 0;

  // What all of them decompress to, against the memory budget: each buffer
  // alone can say up to ZSTD's ratio
  const int64_t limit = tableLimit();
  int64_t declared = 0;
  uint32_t n{};
  const uint8_t* buffers = fb_vector(rb, 2, n); // RecordBatch.buffers: {offset, length}
  for(uint32_t i = 0; i < n; i++)
  {
    const int64_t off = rd_le<int64_t>(buffers + 16 * i);
    const int64_t len = rd_le<int64_t>(buffers + 16 * i + 8);
    if(len < 8)
      continue; // empty, or refused by nanoarrow
    if(off < 0 || off > bodyLength || len > bodyLength - off)
    {
      error = QObject::tr("Arrow: a buffer is outside of its record batch");
      return false;
    }
    const int64_t uncompressed = rd_le<int64_t>(body + off);
    if(uncompressed == -1) // stored uncompressed
      continue;
    if(uncompressed < 0 || uncompressed > maxDecompressed(lz4, len - 8))
    {
      error = QObject::tr(
                  "Arrow: a compressed buffer of %1 bytes says it holds %2 bytes: "
                  "the file is damaged")
                  .arg(len - 8)
                  .arg(uncompressed);
      return false;
    }
    if(add_overflow(declared, uncompressed, &declared) || declared > limit)
    {
      error = QObject::tr(
                  "Arrow: a record batch says it holds more than %1 bytes once "
                  "decompressed, past the memory budget of %2 bytes (Settings > Data)")
                  .arg(std::max(declared, uncompressed))
                  .arg(limit);
      return false;
    }
  }
  return true;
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
    return decodeHeader(i, data + b.offset, error);
  }

  //! Block i from @p block, its metadata then its body.
  bool decodeHeader(std::size_t i, const uint8_t* block, QString& error)
  {
    const auto& b = blocks[i];
    const ArrowBufferView h{{block}, b.metadata_length};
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
    if(!checkCompressedLengths(block, block + b.metadata_length, b.body_length, error))
      return false;
    body = ArrowBufferView{{block + b.metadata_length}, b.body_length};
    return true;
  }

  //! The compressed lengths of every batch of a stream, before nanoarrow's
  //! stream reader allocates them. A message that does not verify ends the
  //! scan: the reader reports it when it gets there.
  bool checkStream(int64_t begin, int64_t end, QString& error)
  {
    ArrowIpcDecoder scan{};
    if(ArrowIpcDecoderInit(&scan) != NANOARROW_OK)
    {
      error = QObject::tr("Arrow: cannot create a decoder");
      return false;
    }
    bool ok = true;
    for(int64_t pos = begin; pos < end;)
    {
      const ArrowBufferView h{{data + pos}, end - pos};
      if(ArrowIpcDecoderVerifyHeader(&scan, h, &err) != NANOARROW_OK)
        break;
      const int64_t hs = scan.header_size_bytes;
      const int64_t bs = scan.body_size_bytes;
      if(hs <= 0 || bs < 0 || hs > end - pos || bs > end - pos - hs)
        break;
      if(!checkCompressedLengths(data + pos, data + pos + hs, bs, error))
      {
        ok = false;
        break;
      }
      pos += hs + bs;
    }
    ArrowIpcDecoderReset(&scan);
    return ok;
  }

  bool openStream(int64_t begin, int64_t end, QString& error)
  {
    if(!checkStream(begin, end, error))
      return false;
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

int64_t ArrowIpcSource::batchRows(int64_t i) const noexcept
{
  return m->footer && i >= 0 && i < std::ssize(m->blockRows) ? m->blockRows[i] : 0;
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

std::pair<int64_t, int64_t> ArrowIpcSource::blockRange(int64_t i) const noexcept
{
  if(!m->footer || i < 0 || i >= int64_t(m->blocks.size()))
    return {0, 0};
  const auto& b = m->blocks[i];
  return {b.offset, int64_t(b.metadata_length) + b.body_length};
}

bool ArrowIpcSource::seek(int64_t i, std::string_view block, QString& error)
{
  if(!m->footer || i < 0 || i >= int64_t(m->blocks.size()))
    return false;
  const auto& b = m->blocks[i];
  if(b.metadata_length < 8 || b.body_length < 0
     || int64_t(block.size()) != int64_t(b.metadata_length) + b.body_length)
  {
    error = QObject::tr("Arrow: record batch %1 is outside of the file").arg(i);
    return false;
  }
  if(!m->decodeHeader(std::size_t(i), reinterpret_cast<const uint8_t*>(block.data()), error))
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
