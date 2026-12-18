/* Stand-in for zlib.h when score is built without zlib (MSVC: the SDK has
 * none). carquet compiles its GZIP codec and its page checksums against it:
 * crc32 is computed, inflate and deflate always fail, and the Parquet reader
 * refuses GZIP column chunks before they reach them. Renamed so as never to
 * meet a real zlib. */
#ifndef SCORE_CARQUET_ZLIB_STUB_H
#define SCORE_CARQUET_ZLIB_STUB_H

#define crc32 score_carquet_stub_crc32
#define inflateInit2 score_carquet_stub_inflateInit2
#define inflate score_carquet_stub_inflate
#define inflateReset score_carquet_stub_inflateReset
#define inflateEnd score_carquet_stub_inflateEnd
#define deflateInit2 score_carquet_stub_deflateInit2
#define deflate score_carquet_stub_deflate
#define deflateParams score_carquet_stub_deflateParams
#define deflateReset score_carquet_stub_deflateReset
#define deflateEnd score_carquet_stub_deflateEnd
#define compressBound score_carquet_stub_compressBound

#ifdef __cplusplus
extern "C" {
#endif
typedef unsigned char Bytef;
typedef unsigned int uInt;
typedef unsigned long uLong;

typedef struct z_stream_s
{
  Bytef* next_in;
  uInt avail_in;
  uLong total_in;
  Bytef* next_out;
  uInt avail_out;
  uLong total_out;
  const char* msg;
  void* state;
} z_stream;

#define Z_OK 0
#define Z_STREAM_END 1
#define Z_STREAM_ERROR (-2)
#define Z_DATA_ERROR (-3)
#define Z_FINISH 4
#define Z_DEFLATED 8
#define Z_DEFAULT_STRATEGY 0

uLong crc32(uLong crc, const Bytef* buf, uInt len);
int inflateInit2(z_stream* strm, int windowBits);
int inflate(z_stream* strm, int flush);
int inflateReset(z_stream* strm);
int inflateEnd(z_stream* strm);
int deflateInit2(
    z_stream* strm, int level, int method, int windowBits, int memLevel, int strategy);
int deflate(z_stream* strm, int flush);
int deflateParams(z_stream* strm, int level, int strategy);
int deflateReset(z_stream* strm);
int deflateEnd(z_stream* strm);
uLong compressBound(uLong sourceLen);
#ifdef __cplusplus
}
#endif
#endif
