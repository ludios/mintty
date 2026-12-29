// winfade.c (part of mintty)
// Licensed under the terms of the GNU General Public License v3 or later.

/*
 * Fading the background of the terminal from one colour to another.
 *
 * The colours in between are chosen in OKLCH, where equal steps look about
 * equally large: lightness, chroma (how colourful it is) and hue change at the
 * same pace. So a fade from blue to red goes through purple, and not through a
 * dull grey, as it would if red, green and blue were mixed.
 */

#include "winpriv.h"

#include <math.h>

// How long a fade takes, in ms.
#define FADE_TIME  500

// How long to wait before the next step, in ms. Windows makes about 16 of it.
#define STEP_TIME  10

// Below this chroma, a colour looks grey, and its hue doesn't mean anything.
#define GREY_CHROMA  0.01

struct oklch {
  double lightness;  // from 0 for black to 1 for white
  double chroma;     // from 0 for grey to about 0.3
  double hue;        // an angle, in radians
};

static bool fading = false;
static colour from, to;
static colour shown;         // what the last step has set
static unsigned long start;  // the time of the first step, or 0 before it


/* Colours */

/*
 * Return the amount of light, from 0 to 1, for a channel of an sRGB colour.
 */
static double
light_of(uchar channel)
{
  double c = channel / 255.0;
  return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

/*
 * The reverse of light_of. An amount that a screen can't show, below 0 or
 * above 1, becomes the nearest one that it can.
 */
static uchar
channel_of(double light)
{
  light = fmax(0, fmin(light, 1));
  double c = light <= 0.0031308 ? light * 12.92 : 1.055 * pow(light, 1 / 2.4) - 0.055;
  return lround(c * 255);
}

/*
 * Convert a colour to OKLCH, with the matrices from
 * https://bottosson.github.io/posts/oklab/
 */
static struct oklch
oklch_of(colour rgb)
{
  double r = light_of(red(rgb)), g = light_of(green(rgb)), b = light_of(blue(rgb));
  double l = cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
  double m = cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
  double s = cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
  double lightness = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
  double green_red = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
  double blue_yellow = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
  return (struct oklch){
    lightness, hypot(green_red, blue_yellow), atan2(blue_yellow, green_red)
  };
}

/*
 * The reverse of oklch_of.
 */
static colour
colour_of(struct oklch c)
{
  double green_red = c.chroma * cos(c.hue), blue_yellow = c.chroma * sin(c.hue);
  double l = pow(c.lightness + 0.3963377774 * green_red + 0.2158037573 * blue_yellow, 3);
  double m = pow(c.lightness - 0.1055613458 * green_red - 0.0638541728 * blue_yellow, 3);
  double s = pow(c.lightness - 0.0894841775 * green_red - 1.2914855480 * blue_yellow, 3);
  return make_colour(
    channel_of( 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s),
    channel_of(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s),
    channel_of(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s)
  );
}

/*
 * Return a colour between two others.
 *
 *   part: how far it is from a to b, from 0 to 1
 */
static colour
colour_between(colour a, colour b, double part)
{
  struct oklch x = oklch_of(a), y = oklch_of(b);
  if (x.chroma < GREY_CHROMA) {
    x.hue = y.hue;
  }
  if (y.chroma < GREY_CHROMA) {
    y.hue = x.hue;
  }
  double turn = remainder(y.hue - x.hue, 2 * M_PI);  // the shorter way round
  return colour_of((struct oklch){
    x.lightness + (y.lightness - x.lightness) * part,
    x.chroma + (y.chroma - x.chroma) * part,
    x.hue + turn * part
  });
}


/* Fading */

static void
step(void)
{
  if (!fading) {
    return;
  }
  if (colours[BG_COLOUR_I] != shown) {
    fading = false;  // a program or the user has changed it meanwhile
    return;
  }
  start = start ?: mtime();
  double time = (double)(mtime() - start) / FADE_TIME;
  if (time < 1) {
    // Begin and end gently.
    shown = colour_between(from, to, time * time * (3 - 2 * time));
    win_set_timer(step, STEP_TIME);
  }
  else {
    shown = to;
    fading = false;
  }
  win_set_colour(BG_COLOUR_I, shown);
}

/*
 * Let the background change gradually from a colour to the one that it has
 * now. It has the first colour when this returns. This does nothing if there is
 * a background image, or if the user has turned off animations in Windows.
 *
 *   old: the first colour
 *   delay: when to begin, in ms from now; but not before the main loop goes on
 */
void
win_fade_background(colour old, uint delay)
{
  BOOL animate = true;
  SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
  // An image would be loaded again for each step, and often hides the colour.
  if (!animate || *cfg.background || old == colours[BG_COLOUR_I]) {
    return;
  }
  to = colours[BG_COLOUR_I];
  from = shown = old;
  start = 0;
  fading = true;
  win_set_colour(BG_COLOUR_I, old);
  win_set_timer(step, delay);
}

/*
 * Return a colour as it is when nothing fades, for what outlasts a fade: the
 * answer to a program that asks for the colour, or an image that contains it.
 */
colour
win_settled_colour(colour_i i)
{
  return fading && i == BG_COLOUR_I && colours[i] == shown ? to : colours[i];
}

/*
 * Give the background its final colour now, if it is fading.
 *
 *   returns the colour that it had until now
 */
colour
win_end_fade(void)
{
  colour current = colours[BG_COLOUR_I];
  win_set_colour(BG_COLOUR_I, win_settled_colour(BG_COLOUR_I));
  fading = false;
  return current;
}
