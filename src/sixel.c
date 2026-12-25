// sixel.c (part of mintty)
// originally written by kmiya@cluti (https://github.com/saitoha/sixel/blob/master/fromsixel.c)
// Licensed under the terms of the GNU General Public License v3 or later.

#include <stdlib.h>
#include <string.h>  /* memcpy */

#include "sixel.h"
#include "sixel_hls.h"
#include "winpriv.h"

#define SIXEL_RGB(r, g, b) ((r) + ((g) << 8) +  ((b) << 16))
#define PALVAL(n,a,m) (((n) * (a) + ((m) / 2)) / (m))
#define SIXEL_XRGB(r,g,b) SIXEL_RGB(PALVAL(r, 255, 100), PALVAL(g, 255, 100), PALVAL(b, 255, 100))

static colour const sixel_default_color_table[] = {
    SIXEL_XRGB(0,  0,  0),   /*  0 Black    */
    SIXEL_XRGB(20, 20, 80),  /*  1 Blue     */
    SIXEL_XRGB(80, 13, 13),  /*  2 Red      */
    SIXEL_XRGB(20, 80, 20),  /*  3 Green    */
    SIXEL_XRGB(80, 20, 80),  /*  4 Magenta  */
    SIXEL_XRGB(20, 80, 80),  /*  5 Cyan     */
    SIXEL_XRGB(80, 80, 20),  /*  6 Yellow   */
    SIXEL_XRGB(53, 53, 53),  /*  7 Gray 50% */
    SIXEL_XRGB(26, 26, 26),  /*  8 Gray 25% */
    SIXEL_XRGB(33, 33, 60),  /*  9 Blue*    */
    SIXEL_XRGB(60, 26, 26),  /* 10 Red*     */
    SIXEL_XRGB(33, 60, 33),  /* 11 Green*   */
    SIXEL_XRGB(60, 33, 60),  /* 12 Magenta* */
    SIXEL_XRGB(33, 60, 60),  /* 13 Cyan*    */
    SIXEL_XRGB(60, 60, 33),  /* 14 Yellow*  */
    SIXEL_XRGB(80, 80, 80),  /* 15 Gray 75% */
};

static void
set_default_color(sixel_image_t * image)
{
  int i;
  int n;
  int r;
  int g;
  int b;

  /* palette initialization */
  for (n = 1; n < 17; n++) {
    image->palette[n] = sixel_default_color_table[n - 1];
  }

  /* colors 17-232 are a 6x6x6 color cube */
  for (r = 0; r < 6; r++) {
    for (g = 0; g < 6; g++) {
      for (b = 0; b < 6; b++) {
        image->palette[n++] = make_colour(r * 51, g * 51, b * 51);
      }
    }
  }

  /* colors 233-256 are a grayscale ramp, intentionally leaving out */
  for (i = 0; i < 24; i++) {
    image->palette[n++] = make_colour(i * 11, i * 11, i * 11);
  }

  for (; n < DECSIXEL_PALETTE_MAX; n++) {
    image->palette[n] = make_colour(255, 255, 255);
  }
}


/*
 * Make sure that an image buffer has room for a number of columns and bands.
 * Any new room is in the background colour.
 *
 *   image: the image buffer
 *   width: number of pixel columns needed, at most DECSIXEL_WIDTH_MAX
 *   bands: number of bands needed, at most DECSIXEL_BANDS_MAX
 *   returns false if there is not enough memory; the buffer is unchanged then
 */
static bool
image_reserve(sixel_image_t * image, int width, int bands)
{
  assert(width <= DECSIXEL_WIDTH_MAX && bands <= DECSIXEL_BANDS_MAX);
  if (width <= image->width && bands <= image->bands) {
    return true;
  }

  // grow a dimension at least twofold, so that all growing together copies
  // only a few times as much as the final image has
  if (width > image->width) {
    width = min(max(width, image->width * 2), DECSIXEL_WIDTH_MAX);
  }
  else {
    width = image->width;
  }
  if (bands > image->bands) {
    bands = min(max(bands, image->bands * 2), DECSIXEL_BANDS_MAX);
  }
  else {
    bands = image->bands;
  }

  sixel_column_t * data = calloc((size_t)width * bands, sizeof(sixel_column_t));
  if (!data) {
    return false;
  }
  if (image->data) {
    for (int band = 0; band < image->bands; band++) {
      memcpy(data + (size_t)width * band,
             image->data + (size_t)image->width * band,
             image->width * sizeof(sixel_column_t));
    }
    free(image->data);
  }
  image->data  = data;
  image->width = width;
  image->bands = bands;
  return true;
}


/*
 * Prepare for decoding an image.
 *
 *   st: the decoder, filled with zeros before its first use;
 *     its colour registers are kept from the previous image
 *   fgcolor, bgcolor: the terminal's colours
 *   use_private_register: whether the image has its own colour registers,
 *     as opposed to sharing them with other images
 */
void
sixel_parser_init(sixel_state_t * st,
                  colour fgcolor, colour bgcolor,
                  bool use_private_register)
{
  sixel_parser_deinit(st);  // in case the previous image was not completed

  st->state = PS_DECSIXEL;
  st->pos_x = 0;
  st->band = 0;
  st->band_bits = 0;
  st->painted_width = 0;
  st->painted_height = 0;
  st->attributed_ph = 0;
  st->attributed_pv = 0;
  st->repeat_count = 1;
  st->color_index = 16;
  st->grid_width = cell_width;
  st->grid_height = cell_height;
  st->nparams = 0;
  st->param = 0;

  sixel_image_t * image = &st->image;
  image->ncolors = 2;
  image->use_private_register = use_private_register;
  image->palette_modified = false;
  image->palette[0] = bgcolor;
  if (use_private_register) {
    image->palette[1] = fgcolor;
  }
}


void
sixel_parser_set_default_color(sixel_state_t * st)
{
  set_default_color(&st->image);
}


/*
 * Note how far down the current band is painted; to be called when it is done.
 */
static void
finish_band(sixel_state_t * st)
{
  if (st->band_bits) {
    int lines = 32 - __builtin_clz(st->band_bits);
    st->painted_height = st->band * 6 + lines;
    st->band_bits = 0;
  }
}


/*
 * Complete the image.
 *
 *   st: the decoder; afterwards, it has the size of the image:
 *     area_width, area_height: size in pixels, rounded up to character cells
 *     painted_width, painted_height: size without that rounding
 *   returns the pixels of the area, line by line, 4 bytes each (blue, green,
 *     red, unused), to be freed by the caller; null if out of memory
 */
unsigned char *
sixel_parser_finalize(sixel_state_t * st)
{
  sixel_image_t * image = &st->image;

  // a space does nothing but end a control sequence, if the data ended in one
  if (!sixel_parser_parse(st, (const uchar *)" ", 1)) {
    return 0;
  }
  finish_band(st);
  st->painted_width  = max(1, max(st->painted_width,  st->attributed_ph));
  st->painted_height = max(1, max(st->painted_height, st->attributed_pv));

  int cols = (st->painted_width  - 1) / st->grid_width  + 1;
  int rows = (st->painted_height - 1) / st->grid_height + 1;
  st->area_width  = cols * st->grid_width;
  st->area_height = rows * st->grid_height;

  if (image->use_private_register && image->ncolors > 2 && !image->palette_modified) {
    set_default_color(image);
  }
  uint pixel_values[DECSIXEL_PALETTE_MAX];
  for (int i = 0; i < DECSIXEL_PALETTE_MAX; i++) {
    colour c = image->palette[i];
    pixel_values[i] = blue(c) | green(c) << 8 | red(c) << 16;
  }

  uint * pixels = malloc((size_t)st->area_width * st->area_height * sizeof(uint));
  if (!pixels) {
    return 0;
  }

  uint * dst = pixels;
  for (int y = 0; y < st->area_height; y++) {
    int band = y / 6;
    int line = y % 6;
    int x = 0;
    if (band < image->bands) {
      sixel_column_t * src = image->data + (size_t)image->width * band;
      for (; x < min(image->width, st->area_width); x++) {
        *dst++ = pixel_values[src[x][line]];
      }
    }
    for (; x < st->area_width; x++) {
      *dst++ = pixel_values[0];  // background colour
    }
  }

  return (unsigned char *)pixels;
}


/*
 * Paint a run of sixel characters ('?' to '~').
 *
 *   st: the decoder; its repeat count applies to the first character
 *   p: the first sixel character
 *   end: end of the data
 *   returns the position after the run; null if out of memory
 */
static const uchar *
paint_sixels(sixel_state_t * st, const uchar * p, const uchar * end)
{
  sixel_image_t * image = &st->image;
  int x = st->pos_x;
  int repeat = st->repeat_count;

  sixel_column_t color = (sixel_column_t){0} + (sixel_color_no_t)st->color_index;
  if (image->ncolors < st->color_index) {
    image->ncolors = st->color_index;
  }

  uint bits;
  for (; p < end && (bits = *p - (uint)'?') < 64; p++) {
    repeat = min(repeat, DECSIXEL_WIDTH_MAX - x);
    if (bits && repeat && st->band < DECSIXEL_BANDS_MAX) {
      if (x + repeat > image->width || st->band >= image->bands) {
        if (!image_reserve(image, x + repeat, st->band + 1)) {
          return 0;
        }
      }
      // the lowest bit is the top pixel
      sixel_column_t bit = {1, 2, 4, 8, 16, 32};
      sixel_column_t mask = (sixel_column_t)((((sixel_column_t){0} + (sixel_color_no_t)bits) & bit) != 0);
      sixel_column_t * column = image->data + (size_t)image->width * st->band + x;
      for (int i = 0; i < repeat; i++) {
        column[i] = (column[i] & ~mask) | (color & mask);
      }
      st->band_bits |= bits;
      st->painted_width = max(st->painted_width, x + repeat);
    }
    x += repeat;
    repeat = 1;
  }

  st->pos_x = x;
  st->repeat_count = 1;
  return p;
}


/*
 * Apply a control sequence with numeric parameters, once it is complete.
 *
 *   st: the decoder; its state tells which control sequence it is
 *   returns false if out of memory
 */
static bool
apply_params(sixel_state_t * st)
{
  sixel_image_t * image = &st->image;
  int * params = st->params;

  switch (st->state) {
  case PS_DECSIXEL:
    break;

  case PS_DECGRA:
    /* DECGRA Set Raster Attributes " Pan; Pad; Ph; Pv */
    /* the pixel aspect ratio Pan/Pad is not supported */
    if (st->nparams > 2 && params[2] > 0) {
      st->attributed_ph = min(params[2], DECSIXEL_WIDTH_MAX);
    }
    if (st->nparams > 3 && params[3] > 0) {
      st->attributed_pv = min(params[3], DECSIXEL_HEIGHT_MAX);
    }
    return image_reserve(image, st->attributed_ph,
                         min((st->attributed_pv + 5) / 6, DECSIXEL_BANDS_MAX));

  case PS_DECGRI:
    /* DECGRI Graphics Repeat Introducer ! Pn Ch */
    st->repeat_count = max(params[0], 1);
    break;

  case PS_DECGCI:
    /* DECGCI Graphics Color Introducer # Pc; Pu; Px; Py; Pz */
    /* offset 1 (background color) added */
    st->color_index = min(1 + params[0], DECSIXEL_PALETTE_MAX - 1);
    if (st->nparams > 4) {
      image->palette_modified = true;
      if (params[1] == 1) {
        /* HLS */
        image->palette[st->color_index]
          = hls_to_rgb(min(params[2], 360), min(params[3], 100), min(params[4], 100));
      }
      else if (params[1] == 2) {
        /* RGB */
        image->palette[st->color_index]
          = SIXEL_XRGB(min(params[2], 100), min(params[3], 100), min(params[4], 100));
      }
    }
    break;
  }
  return true;
}


/*
 * Decode sixel data.
 *
 *   st: the decoder
 *   p: the next part of the data; it can end anywhere
 *   len: its length
 *   returns false if out of memory; the image cannot be completed then
 */
bool
sixel_parser_parse(sixel_state_t * st, const uchar * p, uint len)
{
  const uchar * end = p + len;

  while (p < end) {
    uchar c = *p;

    if (st->state == PS_DECSIXEL) {
      if (c >= '?' && c <= '~') {
        p = paint_sixels(st, p, end);
        if (!p) {
          return false;
        }
        continue;
      }

      switch (c) {
      case '"':
        st->state = PS_DECGRA;
        break;
      case '!':
        st->state = PS_DECGRI;
        break;
      case '#':
        st->state = PS_DECGCI;
        break;
      case '$':
        /* DECGCR Graphics Carriage Return */
        st->pos_x = 0;
        break;
      case '-':
        /* DECGNL Graphics Next Line */
        st->pos_x = 0;
        finish_band(st);
        st->band = min(st->band + 1, DECSIXEL_BANDS_MAX);
        break;
      }
      st->nparams = 0;
      st->param = 0;
      p++;
    }
    else if (c >= '0' && c <= '9') {
      st->param = min(st->param * 10 + c - '0', DECSIXEL_PARAMVALUE_MAX);
      p++;
    }
    else {
      if (st->nparams < DECSIXEL_PARAMS_MAX) {
        st->params[st->nparams++] = st->param;
      }
      st->param = 0;
      if (c == ';' && st->state != PS_DECGRI) {
        p++;
      }
      else {
        // c ends the control sequence but is not part of it
        if (!apply_params(st)) {
          return false;
        }
        st->state = PS_DECSIXEL;
      }
    }
  }

  return true;
}


/*
 * Free the image that is being decoded; keep the colour registers.
 *
 *   st: the decoder, or null
 */
void
sixel_parser_deinit(sixel_state_t * st)
{
  if (st) {
    free(st->image.data);
    st->image.data = 0;
    st->image.width = 0;
    st->image.bands = 0;
  }
}
