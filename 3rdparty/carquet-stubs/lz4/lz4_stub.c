#include "lz4.h"

/* Every call fails: no data was decompressed or compressed. */
int LZ4_decompress_safe(const char* src, char* dst, int compressedSize, int dstCapacity)
{
  (void)src; (void)dst; (void)compressedSize; (void)dstCapacity;
  return -1;
}

int LZ4_compress_default(const char* src, char* dst, int srcSize, int dstCapacity)
{
  (void)src; (void)dst; (void)srcSize; (void)dstCapacity;
  return 0;
}

int LZ4_compressBound(int inputSize)
{
  (void)inputSize;
  return 0;
}
