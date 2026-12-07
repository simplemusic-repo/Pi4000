#include <stdlib.h>
#include <stdint.h>
#define tlsf_malloc(t, n) malloc(n)
#define tlsf_malloc_aligned(t, n, a) aligned_alloc(a, ((n) + (a) - 1) / (a) * (a))
#define tlsf_free(t, p) free(p)
