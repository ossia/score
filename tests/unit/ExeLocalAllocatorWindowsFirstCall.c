/* score_alloc.dll handed a UCRT block before it allocated anything itself:
   it must recognise it as foreign and give it back to UCRT. A C program
   without score's shim, so that nothing allocates through score_alloc.dll
   before these calls. */
#include <score/tools/AllocatorABIWindows.hpp>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
  char* p = (char*)malloc(64); /* UCRT */
  if(!p)
    return 2;
  strcpy(p, "ucrt");
  if(score_alloc_owns(p))
  {
    fprintf(stderr, "a UCRT block is reported as score's\n");
    return 1;
  }
  if(score_alloc_msize(p) < 64)
  {
    fprintf(stderr, "wrong size of a UCRT block\n");
    return 1;
  }
  score_alloc_free(p);

  void* q = score_alloc_malloc(32);
  if(!q || !score_alloc_owns(q))
    return 1;
  score_alloc_free(q);
  puts("ok");
  return 0;
}
