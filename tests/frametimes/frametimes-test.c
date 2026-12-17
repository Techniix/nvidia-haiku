/*
 * Host test for Mesa's QUASAR_FRAMETIMES statistics
 * (src/vulkan/wsi/wsi_common_frametimes.c in the mesa-nvk submodule),
 * built without the runtime part (WSI_FRAMETIMES_NO_RUNTIME).
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */
#include "wsi_common_frametimes.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
   struct wsi_frametimes ft;
   assert(wsi_frametimes_init(&ft, 5));           /* clamps to 60 */
   assert(ft.period == 60);
   uint64_t t = 1000000000ull; int due = 0; char line[256];
   /* first present opens the period; then 59 frames at 16.666 ms with 0.5 ms
    * in present, and one 50 ms frame */
   assert(!wsi_frametimes_record(&ft, t, t + 500000));
   for (int i = 1; i <= 60; i++) {
      t += (i == 30) ? 50000000ull : 16666000ull;
      if (wsi_frametimes_record(&ft, t, t + (i == 40 ? 9000000 : 500000))) {
         due++; assert(i == 60);
         int n = wsi_frametimes_summary(&ft, line, sizeof line);
         assert(n > 0 && (size_t)n < sizeof line);
         printf("%s", line);
         assert(strstr(line, "60 presents (61 total)"));
         assert(strstr(line, "median 16.67 "));
         assert(strstr(line, "max 50.00"));
         assert(strstr(line, "over 2x median 1;"));
         assert(strstr(line, "in present ms median 0.50 p99 9.00 max 9.00"));
      }
   }
   assert(due == 1 && ft.count == 0);
   /* clock going backwards does not record a negative interval */
   assert(!wsi_frametimes_record(&ft, t - 5, t));
   assert(ft.count == 0);
   wsi_frametimes_finish(&ft);
   assert(wsi_frametimes_init(&ft, 100000) && ft.period == 10000);
   wsi_frametimes_finish(&ft);
   puts("frametimes test: all checks passed");
   return 0;
}
