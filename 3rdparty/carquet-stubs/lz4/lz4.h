/* Stand-in for lz4.h when score is built without lz4: carquet compiles its
 * LZ4 codec against it, and the Parquet reader refuses LZ4 column chunks
 * before they reach it. Renamed so as never to meet a real lz4. */
#ifndef SCORE_CARQUET_LZ4_STUB_H
#define SCORE_CARQUET_LZ4_STUB_H

#define LZ4_decompress_safe score_carquet_stub_LZ4_decompress_safe
#define LZ4_compress_default score_carquet_stub_LZ4_compress_default
#define LZ4_compressBound score_carquet_stub_LZ4_compressBound

#ifdef __cplusplus
extern "C" {
#endif
int LZ4_decompress_safe(const char* src, char* dst, int compressedSize, int dstCapacity);
int LZ4_compress_default(const char* src, char* dst, int srcSize, int dstCapacity);
int LZ4_compressBound(int inputSize);
#ifdef __cplusplus
}
#endif
#endif
