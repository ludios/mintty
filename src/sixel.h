#ifndef SIXEL_H
#define SIXEL_H

#include "config.h"

#define DECSIXEL_PARAMS_MAX 16
#define DECSIXEL_PALETTE_MAX 1024
#define DECSIXEL_PARAMVALUE_MAX 65535
#define DECSIXEL_WIDTH_MAX 4096
#define DECSIXEL_HEIGHT_MAX 4096
#define DECSIXEL_BANDS_MAX (DECSIXEL_HEIGHT_MAX / 6)

typedef unsigned short sixel_color_no_t;

// The pixels that one sixel character covers, from top to bottom, as indexes
// into the palette; the last 2 of the 8 elements are unused. Being a vector,
// a column is painted at once.
typedef sixel_color_no_t sixel_column_t __attribute__((vector_size(16), aligned(8)));

// An image is a stack of bands. A band is 6 pixels high, and is an array of
// columns.
typedef struct sixel_image_buffer {
  sixel_column_t * data;  // the bands, one after the other
  int width;              // columns per band that there is room for
  int bands;              // number of bands that there is room for
  colour palette[DECSIXEL_PALETTE_MAX];
  int ncolors;
  bool palette_modified;
  bool use_private_register;
} sixel_image_t;

typedef enum parse_state {
  PS_DECSIXEL   = 2,  /* DECSIXEL body part ", $, -, ? ... ~ */
  PS_DECGRA     = 3,  /* DECGRA Set Raster Attributes " Pan; Pad; Ph; Pv */
  PS_DECGRI     = 4,  /* DECGRI Graphics Repeat Introducer ! Pn Ch */
  PS_DECGCI     = 5,  /* DECGCI Graphics Color Introducer # Pc; Pu; Px; Py; Pz */
} parse_state_t;

typedef struct parser_context {
  parse_state_t state;
  int pos_x;           // current column
  int band;            // current band
  uint band_bits;      // pixel lines painted in the current band, as in a sixel
  int painted_width;   // extent of the painted pixels,
  int painted_height;  //   without the current band's height
  int area_width;      // image size when completed, see sixel_parser_finalize
  int area_height;
  int attributed_ph;   // image size from the raster attributes, or 0
  int attributed_pv;
  int repeat_count;
  int color_index;
  int grid_width;      // character cell size
  int grid_height;
  int param;
  int nparams;
  int params[DECSIXEL_PARAMS_MAX];
  sixel_image_t image;
} sixel_state_t;

void sixel_parser_init(sixel_state_t * st, colour fgcolor, colour bgcolor, bool use_private_register);
bool sixel_parser_parse(sixel_state_t * st, const uchar * p, uint len);
void sixel_parser_set_default_color(sixel_state_t * st);
unsigned char * sixel_parser_finalize(sixel_state_t * st);
void sixel_parser_deinit(sixel_state_t * st);

#endif
