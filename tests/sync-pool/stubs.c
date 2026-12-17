#include <stdlib.h>
#include <stdbool.h>
#include <stddef.h>
struct util_dynarray;
void ralloc_free(void *p) { free(p); }
void *reralloc_size(const void *ctx, void *p, size_t s) { (void)ctx; return realloc(p, s); }
