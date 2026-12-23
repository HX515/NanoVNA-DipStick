/*
 * UTF-8 and CJK text support for the Dude Tested UI, see dt_cjk.h
 * GPL v3 or later, same as NanoVNA-D.
 */
#include <stddef.h>
#include "dt_cjk.h"

uint32_t dt_cjk_next(const char **ps) {
  const unsigned char *s = (const unsigned char *)*ps;
  unsigned c = *s++;
  int n;
  uint32_t v;
  if ((c & 0xE0) == 0xC0)      { v = c & 0x1F; n = 1; }
  else if ((c & 0xF0) == 0xE0) { v = c & 0x0F; n = 2; }
  else if ((c & 0xF8) == 0xF0) { v = c & 0x07; n = 3; }
  else { *ps = (const char *)s; return 0xFFFD; }
  while (n--) {
    if ((*s & 0xC0) != 0x80) { *ps = (const char *)s; return 0xFFFD; }
    v = (v << 6) | (*s++ & 0x3F);
  }
  *ps = (const char *)s;
  return v;
}

static int cjk_find(const dt_cjk_font_t *cf, uint32_t cp) {
  int lo = 0, hi = (int)cf->count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) >> 1;
    uint32_t v = cf->cp[mid];
    if (v == cp) return mid;
    if (v < cp) lo = mid + 1;
    else hi = mid - 1;
  }
  return -1;
}

int dt_cjk_get(const dt_font_t *f, uint32_t cp, dt_cjk_glyph_t *out) {
  const dt_cjk_font_t *cf = &dt_cjk20;
  if (cp > 0xFFFF) return 0;
  int i = cjk_find(cf, cp);
  if (i < 0) return 0;
  int bytes = (cf->w * cf->h + 7) / 8;
  out->bits = cf->bits + (uint32_t)i * (uint32_t)bytes;
  out->w = cf->w;
  out->h = cf->h;
  out->adv = cf->adv;
  // The title and huge fonts are much taller than the body; draw the cells at
  // twice the size there so they keep their weight on titles and big readouts.
  out->scale = (f == &dt_font_title || f == &dt_font_huge) ? 2 : 1;
  return 1;
}
