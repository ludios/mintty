// winimg.c (part of mintty)
// Licensed under the terms of the GNU General Public License v3 or later.

#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>   /* isdigit */
#include <string.h>  /* memcpy */
#include <windows.h>

#include "term.h"
#include "winpriv.h"
#include "termpriv.h"
#include "winimg.h"
#include "sixel.h"
#include "regis.h"

// tempfile_t manipulation

static tempfile_t *tempfile_current = NULL;
static size_t tempfile_num = 0;
static size_t const TEMPFILE_MAX_SIZE = 1024 * 1024 * 16;  /* 16MB */
static size_t const TEMPFILE_MAX_NUM = 16;

// override suppression of repetitive image painting
bool force_imgs = true;


#if CYGWIN_VERSION_API_MINOR >= 74

// GDI+ handling
static IStream * (WINAPI * pSHCreateMemStream)(void *, UINT) = 0;

#include <w32api/gdiplus/gdiplus.h>
#include <w32api/gdiplus/gdiplusflat.h>

#define dont_debug_gdiplus

#ifdef debug_gdiplus
static void
gpcheck(char * tag, GpStatus s)
{
  static char * gps[] = {
    "Ok",
    "GenericError",
    "InvalidParameter",
    "OutOfMemory",
    "ObjectBusy",
    "InsufficientBuffer",
    "NotImplemented",
    "Win32Error",
    "WrongState",
    "Aborted",
    "FileNotFound",
    "ValueOverflow",
    "AccessDenied",
    "UnknownImageFormat",
    "FontFamilyNotFound",
    "FontStyleNotFound",
    "NotTrueTypeFont",
    "UnsupportedGdiplusVersion",
    "GdiplusNotInitialized",
    "PropertyNotFound",
    "PropertyNotSupported",
    "ProfileNotFound",
  };
  if (s)
    printf("[%s] %d %s\n", tag, s, s >= 0 && s < lengthof(gps) ? gps[s] : "?");
}
#else
#define gpcheck(tag, s)	(void)s
#endif

static void
gdiplus_init(void)
{
  GpStatus s;
  static GdiplusStartupInput gi = {1, NULL, FALSE, FALSE};
  static ULONG_PTR gis = 0;
  if (!gis) {
    s = GdiplusStartup(&gis, &gi, NULL);
    gpcheck("startup", s);

    HMODULE shc = GetModuleHandleA("shlwapi");
    pSHCreateMemStream = (void *)GetProcAddress(shc, "SHCreateMemStream");
  }
}

#endif


static tempfile_t *
tempfile_new(void)
{
  FILE *fp = tmpfile();
  if (!fp)
    return NULL;

  tempfile_t *tempfile = malloc(sizeof(tempfile_t));
  //printf("tempfile alloc %d -> %p\n", (int)sizeof(tempfile_t), tempfile);
  if (!tempfile)
    return NULL;

  tempfile->fp = fp;
  tempfile->ref_counter = 1;

  tempfile_num++;

  return tempfile;
}

static void
tempfile_destroy(tempfile_t *tempfile)
{
  if (tempfile == tempfile_current)
    tempfile_current = NULL;
  fclose(tempfile->fp);
  //printf("free tempfile %p\n", tempfile);
  free(tempfile);
  tempfile_num--;
}

static void
tempfile_ref(tempfile_t *tempfile)
{
  tempfile->ref_counter++;
}

static void
tempfile_deref(tempfile_t *tempfile)
{
  if (--tempfile->ref_counter == 0)
    tempfile_destroy(tempfile);
}

static size_t
tempfile_size(tempfile_t *tempfile)
{
  fseek(tempfile->fp, 0L, SEEK_END);
  fpos_t fsize = 0;
  fgetpos(tempfile->fp, &fsize);

  return (size_t)fsize;
}

static tempfile_t *
tempfile_get(void)
{
  if (!tempfile_current) {
    tempfile_current = tempfile_new();
    return tempfile_current;
  }

  /* get file size */
  size_t size = tempfile_size(tempfile_current);

  /* if the file size reaches TEMPFILE_MAX_SIZE, return new temporary file */
  if (size > TEMPFILE_MAX_SIZE) {
    tempfile_current = tempfile_new();
    return tempfile_current;
  }

  /* increment reference counter */
  tempfile_ref(tempfile_current);

  return tempfile_current;
}

static bool
tempfile_write(tempfile_t *tempfile, unsigned char *p, size_t pos, size_t size)
{
  fseek((FILE *)tempfile->fp, pos, SEEK_SET);
  size_t nbytes = fwrite(p, 1, size, tempfile->fp);
  if (nbytes != size)
    return false;

  return true;
}

static bool
tempfile_read(tempfile_t *tempfile, unsigned char *p, size_t pos, size_t size)
{
  fflush((FILE *)tempfile->fp);
  fseek((FILE *)tempfile->fp, pos, SEEK_SET);
  size_t nbytes = fread(p, 1, size, (FILE *)tempfile->fp);
  if (nbytes != size)
    return false;

  return true;
}

// temp_strage_t implementation

static temp_strage_t *
strage_create(void)
{
  tempfile_t *tempfile = tempfile_get();
  if (!tempfile)
    return NULL;

  temp_strage_t *strage = malloc(sizeof(temp_strage_t));
  //printf("strage alloc %d -> %p\n", (int)sizeof(temp_strage_t), strage);
  if (!strage)
    return NULL;

  strage->tempfile = tempfile;
  strage->position = tempfile_size(strage->tempfile);

  return strage;
}

static void
strage_destroy(temp_strage_t *strage)
{
  tempfile_deref(strage->tempfile);
  //printf("free strage %p\n", strage);
  free(strage);
}

static bool
strage_write(temp_strage_t *strage, unsigned char *p, size_t size)
{
  return tempfile_write(strage->tempfile, p, strage->position, size);
}

static bool
strage_read(temp_strage_t *strage, unsigned char *p, size_t size)
{
  return tempfile_read(strage->tempfile, p, strage->position, size);
}


#define dont_debug_img_list
#define dont_debug_img_disp
#define dont_debug_img_over

static uint
winimg_len(imglist *img)
{
  return img->len ?: img->pixelwidth * img->pixelheight * 4;
}

void
winimg_destroy(imglist *img)
{
  free(img->pixels);
  if (img->strage) {
    strage_destroy(img->strage);
  }
  if (img->id)
    free(img->id);
  free(img);
}

// remove an image from the list of the current screen, and destroy it
static void
winimg_remove(imglist *img)
{
  if (img->next) {
    img->next->prev = img->prev;
  }
  else {
    term.imgs.last = img->prev;
  }
  if (img->prev) {
    img->prev->next = img->next;
  }
  else {
    term.imgs.first = img->next;
  }
  winimg_destroy(img);
}

/*
 * Whether any cell of the screen still belongs to an image. Text or another
 * image can overwrite its cells, and then that part never gets shown again.
 *
 *   img: an image of the current screen
 *   returns true, too, if a part of the image may be in the scrollback,
 *     without checking the cells there
 */
static bool
winimg_has_cells(imglist *img)
{
  long long int top = img->top - term.virtuallines;
  if (top < 0 && !term.on_alt_screen) {
    return true;
  }
  // Also look below the image, because scrolling a part of the screen can move
  // some of its cells down, and beyond the right margin: after narrowing the
  // window, lines are longer than the screen is wide, and widening it again
  // brings these cells back.
  for (int y = max(0, top); y < term.rows; y++) {
    termline * line = term.lines[y];
    for (int x = 0; x < line->cols; x++) {
      if (line->chars[x].chr == SIXELCH && line->chars[x].attr.imgi == img->imgi) {
        return true;
      }
    }
  }
  return false;
}

/*
 * Free the images of the current screen that can't be seen anymore. Otherwise,
 * a program that shows one image after another at the same place would fill the
 * memory, because winimgs_paint only looks at images that it has to paint.
 */
static void
winimgs_prune(void)
{
  imglist * next;
  for (imglist * img = term.imgs.first; img; img = next) {
    next = img->next;
    if (!winimg_has_cells(img)) {
      winimg_remove(img);
    }
  }
}

#define maxval(type)	((unsigned type)-1 >> 1)

bool
winimg_new(imglist **ppimg, char * id, unsigned char * pixels, uint len,
           int left, int scrtop, int width, int height,
           int pixelwidth, int pixelheight, bool preserveAR,
           int crop_x, int crop_y, int crop_width, int crop_height,
           int attr)
{
  // every image gets created here, so pruning here limits their number
  winimgs_prune();

  // cleared, because the crop_* fields aren't always set below
  imglist *img = newn(imglist, 1);
  //printf("winimg alloc %d -> [%d]\n", (int)sizeof(imglist), img->imgi);
  if (!img)
    return false;

  static int _imgi = 0;
#ifdef debug_img_disp
  printf("winimg_new %d @%d:%d\n", _imgi, left, scrtop);
#endif
  img->imgi = ++_imgi;

#ifdef debug_img_list
  printf("winimg_new [%d]->%p l %d t %d w %d h %d\n", img->imgi, pixels, left, scrtop, width, height);
#endif

  img->pixels = pixels;
  img->left = left;
  img->top = term.virtuallines + scrtop;
  img->width = width;
  img->height = height;
  img->pixelwidth = pixelwidth;
  img->pixelheight = pixelheight;
  img->next = NULL;
  img->prev = NULL;
  img->strage = NULL;
  img->attr = attr;
  img->x = maxval(short);
  img->y = maxval(short);

  img->len = len;
  if ((int)len < 0) {  // ReGIS graphics
    img->id = 0;
    img->cwidth = cell_width;
    img->cheight = cell_height;
    img->attr |= 1;  // indicate initial display
  }
  else if (len) {  // Image (iTerm2 protocol)
    img->id = id ? strdup(id) : 0;
    img->cwidth = cell_width;
    img->cheight = cell_height;

#if CYGWIN_VERSION_API_MINOR >= 74
    if (!pixelwidth || !pixelheight || preserveAR) {
      // determine pixelwidth and pixelheight from image
      uint pw, ph;
      gdiplus_init();
      GpStatus s;

      IStream * fs = pSHCreateMemStream(img->pixels, img->len);
      s = fs ? Ok : GenericError;
      gpcheck("create mem stream", s);

      GpBitmap * gbm = 0;
      s = GdipCreateBitmapFromStream(fs, &gbm);
      gpcheck("bitmap from stream", s);

      s = GdipGetImageWidth(gbm, &pw);
      gpcheck("get width", s);
      s = GdipGetImageHeight(gbm, &ph);
      gpcheck("get height", s);

      s = GdipDisposeImage(gbm);
      gpcheck("dispose image", s);

      if (fs) {
        // Release stream resources
        fs->lpVtbl->Release(fs);
      }

      if (s != Ok)
        return false;

      // cropping pre-adjustment
      if (crop_width > 0)
        pw = crop_width;
      else if (crop_width < 0) {
        crop_width = - crop_width;
        pw -= crop_width;
      }
      if (crop_height > 0)
        ph = crop_height;
      else if (crop_height < 0) {
        crop_height = - crop_height;
        ph -= crop_height;
      }
      if (crop_x)
        pw -= crop_x;
      if (crop_y)
        ph -= crop_y;
      if (crop_x || crop_y || crop_width || crop_height) {
        if (!crop_width)
          crop_width = pw - crop_x;
        if (!crop_height)
          crop_height = ph - crop_y;
      }

      if (pw <= 0 || ph <= 0)
        return false;

      img->crop_x = crop_x;
      img->crop_y = crop_y;
      img->crop_width = crop_width;
      img->crop_height = crop_height;

      /*
	case	given			effective
		w=	h=	pAR=	width	height
	0	x	y	0	x	y	(stretched)
	1	x	y	1	max x	max y	(adapt min)
	2	x	–	?	x	x * h / w
	3	–	y	?	y * w/h	y
	4	–	–	?	w	h
      */
      if (img->pixelwidth && img->pixelheight) {  // case 1
        if ((ulong)img->pixelwidth * (ulong)ph < (ulong)img->pixelheight * (ulong)pw) {
          img->pixelheight = (ulong)img->pixelwidth * (ulong)ph / pw;
          img->height = (img->pixelheight - 1) / cell_height + 1;
        }
        else if ((ulong)img->pixelheight * (ulong)pw < (ulong)img->pixelwidth * (ulong)ph) {
          img->pixelwidth = (ulong)img->pixelheight * (ulong)pw / ph;
          img->width = (img->pixelwidth - 1) / cell_width + 1;
        }
      }
      else if (img->pixelwidth) {  // case 2
        img->pixelheight = (ulong)img->pixelwidth * (ulong)ph / pw;
        img->height = (img->pixelheight - 1) / cell_height + 1;
      }
      else if (img->pixelheight) {  // case 3
        img->pixelwidth = (ulong)img->pixelheight * (ulong)pw / ph;
        img->width = (img->pixelwidth - 1) / cell_width + 1;
      }
      else {  // case 4
        img->pixelwidth = pw;
        img->width = (pw - 1) / cell_width + 1;
        img->pixelheight = ph;
        img->height = (ph - 1) / cell_height + 1;
      }
    }
#else
    (void)preserveAR;
    (void)crop_x, (void)crop_y, (void)crop_width, (void)crop_height;
#endif
  }
  else  // Sixel graphics
    img->id = 0;

  *ppimg = img;

  return true;
}

// make sure that the pixels of a sixel image are in memory,
// i.e. resume it from hibernation; return false if that fails
static bool
winimg_resume(imglist *img)
{
  if (img->pixels) {
    return true;
  }
  assert(img->strage);

  uint size = winimg_len(img);
  unsigned char * pixels = malloc(size);
  if (!pixels) {
    return false;
  }
  if (!strage_read(img->strage, pixels, size)) {
    free(pixels);
    return false;
  }
  img->pixels = pixels;
  return true;
}

// serialize an image into a temp file to save the memory
static void
winimg_hibernate(imglist *img)
{
  // non-sixel images are not paged out
  if (img->len)
    return;

  if (!img->pixels) {
    return;
  }

  // an image that was resumed from hibernation is still in its temp file
  if (!img->strage) {
    temp_strage_t *strage = strage_create();
    //printf("winimg_hibernate [%d]->%p to %p\n", img->imgi, img->pixels, strage);
    if (!strage) {
      return;
    }

    if (!strage_write(strage, img->pixels, winimg_len(img))) {
      strage_destroy(strage);
      return;
    }
    img->strage = strage;
  }

  free(img->pixels);
  img->pixels = NULL;
}

void
winimgs_clear(void)
{
  // clear parser state
  sixel_parser_deinit(term.imgs.parser_state);
  //printf("winimgs_clear free state %p\n", term.imgs.parser_state);
  free(term.imgs.parser_state);
  term.imgs.parser_state = NULL;

  imglist *img, *prev;

  // clear images in current screen
  for (img = term.imgs.first; img; ) {
    prev = img;
    img = img->next;
    winimg_destroy(prev);
  }

  // clear images in alternate screen
  for (img = term.imgs.altfirst; img; ) {
    prev = img;
    img = img->next;
    winimg_destroy(prev);
  }

  term.imgs.first = NULL;
  term.imgs.last = NULL;
  term.imgs.altfirst = NULL;
  term.imgs.altlast = NULL;
}

static void
draw_img(HDC dc, imglist * img)
{
#if CYGWIN_VERSION_API_MINOR >= 74
    gdiplus_init();

    GpStatus s;

    IStream * fs = pSHCreateMemStream(img->pixels, img->len);
    s = fs ? Ok : GenericError;
    gpcheck("create mem stream", s);

    GpImage * gimg = 0;
    if (s == Ok) {
      s = GdipLoadImageFromStream(fs, &gimg);
      gpcheck("load stream", s);
    }

    // position
    int left = img->left * cell_width;
    int top = (img->top - term.virtuallines - term.disptop) * cell_height;
    int width = img->pixelwidth;
    int height = img->pixelheight;
    left += PADDING;
    top += OFFSET + PADDING;
    // adjust horizontal scrolling
    left -= horclip();

    int coord_transformed = 0;
    XFORM old_xform;
    if (img->cwidth != cell_width || img->cheight != cell_height) {
      coord_transformed = SetGraphicsMode(dc, GM_ADVANCED);
      if (coord_transformed && GetWorldTransform(dc, &old_xform)) {
        XFORM xform =
          (XFORM){(float)cell_width / (float)img->cwidth, 0.0,
                  0.0, (float)cell_height / (float)img->cheight,
                  left, top};
        coord_transformed = SetWorldTransform(dc, &xform);
        left = 0;
        top = 0;
      }
    }

    GpGraphics * gr;
    s = GdipCreateFromHDC(dc, &gr);
    gpcheck("create", s);

    if (coord_transformed)
      SetWorldTransform(dc, &old_xform);

#ifdef fill_bg_gdiplus
    // fill image area background (in case it's smaller or transparent);
    // background image brush should be used if configured;
    // that'll be tricky since we've transformed coordinates here,
    // so better do the padding before, in the GDI domain (FillRect below)
    GpSolidFill * br;
    colour bg = colours[term.rvideo ? FG_COLOUR_I : BG_COLOUR_I];
    //bg = RGB(90, 150, 222);  // test background filling
    s = GdipCreateSolidFill(0xFF000000 | red(bg) << 16 | green(bg) << 8 | blue(bg), &br);
    gpcheck("brush create", s);

    // determine area size for padding
    int awidth = img->width * img->cwidth;
    int aheight = img->height * img->cheight;
    s = GdipFillRectangleI(gr, br, left + width, top, awidth - width, height);
    gpcheck("brush fill", s);
    s = GdipFillRectangleI(gr, br, left, top + height, awidth, aheight - height);
    gpcheck("brush fill", s);

    s = GdipDeleteBrush(br);
    gpcheck("brush delete", s);
#endif

    GpImageAttributes * iattr = 0;
    //GdipCreateImageAttributes(&iattr);
#ifdef debug_cropping
    printf("draw %3d %3d %3d %3d crop %3d %3d %3d %3d\n", left, top, width, height, img->crop_x, img->crop_y, img->crop_width, img->crop_height);
#endif
    if (img->crop_x || img->crop_y || img->crop_width || img->crop_height)
      s = GdipDrawImageRectRectI(gr, gimg,
                                 left, top, width, height,
                                 img->crop_x, img->crop_y,
                                 img->crop_width, img->crop_height,
                                 UnitPixel, iattr, 0, 0);
    else
      s = GdipDrawImageRectI(gr, gimg, left, top, width, height);
    gpcheck("draw", s);
    //GdipDisposeImageAttributes(iattr);

    s = GdipFlush(gr, FlushIntentionFlush);
    gpcheck("flush", s);

    s = GdipDeleteGraphics(gr);
    gpcheck("delete gr", s);
    s = GdipDisposeImage(gimg);
    gpcheck("dispose img", s);

    if (fs) {
      // Release stream resources
      fs->lpVtbl->Release(fs);
    }
#else
  (void)dc; (void)img;
#endif
}


// callback function to flush incremental graphic output, used for ReGIS
// - we could easier define this as an inner function but then 
//   gcc would generate a trampoline for it which is undesirable
// so we need to go the ugly way to shuffle parameters to global variables
static HDC _dc, _rdc;
static int _xlft, _grtop, _padwidth, _padheight;
static void flush(void)
{
  StretchBlt(_dc, _xlft, _grtop, _padwidth, _padheight,
             _rdc, 0, 0, _padwidth, _padheight, SRCCOPY);
}

void
winimgs_paint(void)
{
  // The images in term.imgs belong to the active screen. While the user looks at
  // the other one (term_flip_screen), they must not be painted, and seem to be
  // overwritten; so leave them alone, and keep force_imgs for later.
  if (term.show_other_screen) {
    return;
  }

  imglist * img, * next;

  /* mitigate a glitch in the suppression of repetitive image painting:
     when selection highlighting is cancelled, images need to be repainted;
     rather than setting a token whenever that happens, we remember the 
     previous selection state here and force repainting if it changed
  */
static bool previously_selected = false;
  if (term.selected != previously_selected) {
    force_imgs = true;
    previously_selected = term.selected;
  }

  /* free disk space if number of tempfile exceeds TEMPFILE_MAX_NUM;
     images that are not in a file don't matter (the other screen may have
     filled the files) */
  for (img = term.imgs.first; img && tempfile_num > TEMPFILE_MAX_NUM; img = next) {
    next = img->next;
    if (img->strage) {
      winimg_remove(img);
    }
  }

  HDC dc = GetDC(wnd);

  // clip off padding area, avoiding image artefacts when scrolling
  RECT rc;
  GetClientRect(wnd, &rc);
  IntersectClipRect(dc, rc.left + PADDING, rc.top + OFFSET + PADDING,
                    rc.left + PADDING + term.cols * cell_width,
                    rc.top + OFFSET + PADDING + term.rows * cell_height);

  // prepare detection of overwritten images for garbage collection
  bool drawn[term.rows * term.cols];
  memset(drawn, 0, sizeof drawn);

  // tame the flickering by backward traversal together with global clipping
  bool backward_img_traversal = true;
  img = backward_img_traversal ? term.imgs.last : term.imgs.first;
#ifdef debug_img_over
  printf("--------------- imglist loop vlines %lld disptop %d\n", term.virtuallines, term.disptop);
#endif
  for (; img; img = next) {
    next = backward_img_traversal ? img->prev : img->next;

    // blink attribute
    if (term.blink_is_real && term.has_focus) {
      if (img->attr & ATTR_BLINK2) {
        if (term.tblinker2)
          continue;
      }
      else if (img->attr & ATTR_BLINK) {
        if (term.tblinker)
          continue;
      }
    }

    imglist * destrimg = 0;

    if (img->top + img->height - term.virtuallines < - term.sblines) {
      // if the image is out of scrollback, collect it
      destrimg = img;
#ifdef debug_img_list
      printf("paint: destroy @%lld h %d virt %lld sb %d\n", img->top, img->height, term.virtuallines, term.sblines);
#endif
#ifdef debug_img_over
      printf("@%lld:%d destroy out [%d]\n", img->top - term.virtuallines - term.disptop, img->left, img->imgi);
#endif
    } else {
      int left = img->left;
      // do not adjust horizontal scrolling here

      int top = img->top - term.virtuallines - term.disptop;

      // suppress repetitive image painting
      if (left == img->x && top == img->y && !force_imgs)
        continue;
      img->x = left;
      img->y = top;
      //printf("disp @%d/%d\n", left, top);

      if (top + img->height < 0 || top > term.rows) {
        // if the image is scrolled out, serialize it into a temp file
#ifdef debug_img_list
        if (img->pixels)
          printf("paint: hibernate img [%d] v@%lld s@%d\n", img->imgi, img->top, top);
#endif
        winimg_hibernate(img);
#ifdef debug_img_over
        printf("@%d:%d hiber [%d]\n", top, left, img->imgi);
#endif
      } else {
#ifdef debug_img_list
        printf("paint: check img [%d] v@%lld s@%d\n", img->imgi, img->top, top);
#endif
        // check all cells of image area;
        // overwritten cells are excluded from display,
        // if all cells are overwritten, flag for deletion
        bool disp_flag = false;
        for (int y = max(0, top); y < min(top + img->height, term.rows); ++y) {
          int wide_factor =
            (term.displines[y]->lattr & LATTR_MODE) == LATTR_NORM ? 1 : 2;
          // the image may start left of the screen (see copy_rect)
          for (int x = max(0, left); x < min(left + img->width, term.cols); ++x) {
            termchar *dchar = &term.displines[y]->chars[x];

            // if sixel image is overwritten by characters,
            // exclude the area from the clipping rect.
            bool clip_flag = false;
            if (dchar->chr != SIXELCH) {
              clip_flag = true;
              drawn[y * term.cols + x] = true;
            }
            else if (!drawn[y * term.cols + x]) {
              disp_flag = true;
              drawn[y * term.cols + x] = true;
#ifdef debug_img_disp
              printf("paint: dirty (%d) %d:%d %d >= %d\n", disp_flag, y, x, img->imgi, dchar->attr.imgi);
#endif
            }
            // if cell is overlaid by selection or cursor, exclude it.
            if (dchar->attr.attr & (TATTR_RESULT | TATTR_CURRESULT | TATTR_MARKED | TATTR_CURMARKED))
              clip_flag = true;
            if (term.selected && !clip_flag) {
              pos scrpos = {y + term.disptop, x, 0, 0, false};
              clip_flag = term.sel_rect
                  ? posPle(term.sel_start, scrpos) && posPlt(scrpos, term.sel_end)
                  : posle(term.sel_start, scrpos) && poslt(scrpos, term.sel_end);
            }
            if (clip_flag)
              ExcludeClipRect(dc,
                              x * wide_factor * cell_width + PADDING,
                              y * cell_height + OFFSET + PADDING,
                              (x + 1) * wide_factor * cell_width + PADDING,
                              (y + 1) * cell_height + OFFSET + PADDING);
          }
        }
#ifdef debug_img_over
        printf("@%d:%d disp [%sm%d[m [%d]\n", top, left, disp_flag ? "" : "41", disp_flag, img->imgi);
#endif

#ifdef scale_graphics_in_double_width_lines
#warning no working implementation yet; not done in xterm either
        if (top < term.rows) {
          termline * line = fetch_line(top);
          ushort lattr = line->lattr;
          release_line(line);
          if ((lattr & LATTR_MODE) != LATTR_NORM) {
            // fix position in double-width line:
            // adjust below: left, xlft, ...width, xrgt, iwidth, iheight
          }
        }
#endif

        // fill image area background (in case it's smaller or transparent)
        // calculate area for padding
        int ytop = max(0, top) * cell_height + OFFSET + PADDING;
        int ybot = min(top + img->height, term.rows) * cell_height + OFFSET + PADDING;
        int xlft = left * cell_width + PADDING;
        int xrgt = min(left + img->width, term.cols) * cell_width + PADDING;

        // adjust horizontal scrolling
        xlft -= horclip();
        xrgt -= horclip();

        if (img->len) {
          // better background handling implemented below; this version 
          // would expose artefacts if a transparent image is scrolled
        }
        else if (disp_flag) {
#ifdef debug_img_disp
          printf("paint: clear background\n");
#endif
          // determine image size for padding
          int iwidth;
          int iheight;
          if (img->len) {
            // image: actual picture size
            iwidth = img->pixelwidth * cell_width / img->cwidth;
            iheight = img->pixelheight * cell_height / img->cheight;
          }
          else {
            // sixel: actual picture size
            iwidth = img->cwidth * cell_width * img->width / img->pixelwidth;
            iheight = img->cheight * cell_height * img->height / img->pixelheight;
          }
          int ibot = max(0, top * cell_height + iheight) + OFFSET + PADDING;

          // pre-clear background of graphics area
          // - for ReGIS graphics, this could be skipped in order to 
          //   support iterative combination of subsequent ReGIS output;
          //   however, this fails due to screen refresh and scrolling, 
          //   so to really support that ReGIS feature, 
          //   considerable effort would need to be put into a strategy 
          //   to combine overlayed graphics on refresh

          // fill either background image or colour
          if (*cfg.background) {
            fill_background(dc, &(RECT){xlft + iwidth, ytop, xrgt, ibot});
            fill_background(dc, &(RECT){xlft, ibot, xrgt, ybot});
          }
          else {
            colour bg = colours[term.rvideo ? FG_COLOUR_I : BG_COLOUR_I];
            //bg = RGB(90, 150, 222);  // test background filling
            HBRUSH br = CreateSolidBrush(bg);
            FillRect(dc, &(RECT){xlft + iwidth, ytop, xrgt, ibot}, br);
            FillRect(dc, &(RECT){xlft, ibot, xrgt, ybot}, br);
            DeleteObject(br);
          }

          if (!img->len) {
            // sixel needs this in addition
            ExcludeClipRect(dc, xlft + iwidth, ytop, xrgt, ibot);
            ExcludeClipRect(dc, xlft, ibot, xrgt, ybot);
          }
        }

        // now display, keep, or delete the image data
        if (disp_flag) {
#ifdef debug_img_list
          printf("paint: display img\n");
#endif
          if (img->len < 0) {  // Draw ReGIS graphics
            // extract ReGIS DCS parameter
            int regarg = -1 - img->len;
            // check initial rendering
            bool first_draw = img->attr & 1;
            img->attr &= ~1;

            // width of the ReGIS background pad,
            // rounded up to cell size and scaled with a zoomed window
            int padwidth = cell_width * img->width;
            int padheight = cell_height * img->height;
            // anchor position of graphics
            int grtop = top * cell_height + OFFSET + PADDING;

            // determine zoom factor
#define scale_regis true
            float scale;
            if (scale_regis)
              //scale = (float)cell_width / (float)img->cwidth;
              scale = min(padwidth / 800.0, padheight / 480.0);
            else
              scale = 1.0;

            // size of the ReGIS graphics area
            int rwidth = img->pixelwidth * scale;
            // snap to 5% original width grid
            rwidth = rwidth / 40 * 40;
            // scale height to aspect ratio
            int rheight = (rwidth - 1) * 480 / 800 + 1;

            // fit size into pad
            if (rheight > padheight) {
              rheight = padheight;
              // snap to 5% original height grid
              rheight = rheight / 24 * 24;
              // scale width to aspect ratio
              rwidth = (rheight - 1) * 800 / 480 + 1;
            }
            //printf("--------------- img s %d×%d c %d×%d pix %d×%d (pad %d×%d) reg %d×%d\n", img->width, img->height, img->cwidth, img->cheight, img->pixelwidth, img->pixelheight, padwidth, padheight, rwidth, rheight);

#define regis_use_separate_dc

#ifdef regis_use_separate_dc
            // set up ReGIS drawing area and background pad;
            // arrange double buffering to avoid flickering
            // - well, actually it turns out that this would not be needed,
            // but we stay with the separate rendering DC anyway, see below
            HDC rdc = CreateCompatibleDC(dc);
            // set up drawing pad
            HBITMAP hbm = CreateCompatibleBitmap(dc, padwidth, padheight);
            (void)SelectObject(rdc, hbm);
#else
#warning transform placement fails on GDI output (incl. ExtTextOut)
#warning so text will not be placed properly
            // rendering directly to a common DC, 
            // using handle name rdc for clarity;
            // however, this does not seem to work with ReGIS output:
            // we need to adjust the coordinate system, and while 
            // this works nicely for GDI+ rendering, it is apparently 
            // ignored for GDI rendering (???), 
            // so ReGIS text would be displaced from the drawing area
            HDC rdc = dc;
            XFORM old_xform1;
            bool coord_transformed1 = SetGraphicsMode(rdc, GM_ADVANCED);
            if (coord_transformed1 && GetWorldTransform(rdc, &old_xform1)) {
              XFORM xform = (XFORM){1.0, 0.0, 0.0, 1.0, xlft, grtop};
              coord_transformed1 = ModifyWorldTransform(rdc, &xform, MWT_LEFTMULTIPLY);
            }
#endif

#ifdef debug_regis
            // mark terminal drawing pad 
            // (drawing area rounded up to cell-size)
            colour bg = RGB(80, 90, 100);  // show pad filling
            HBRUSH br = CreateSolidBrush(bg);
            FillRect(rdc, &(RECT){0, 0, padwidth, padheight}, br);
            DeleteObject(br);
#endif

#ifdef zoom_transform
#warning transform zooming fails on GDI output (incl. ExtTextOut)
#warning so text will not be scaled properly
#warning also, this used to spoil dashed-style lines at larger zoom factor
            int coord_transformed2 = SetGraphicsMode(rdc, GM_ADVANCED);
            XFORM old_xform2;
            if (coord_transformed2 && GetWorldTransform(rdc, &old_xform2)) {
              XFORM xform = (XFORM){scale, 0.0, 0.0, scale, 0, 0};
              coord_transformed2 = ModifyWorldTransform(rdc, &xform, MWT_LEFTMULTIPLY);
              scale = 1.0;
            }
#endif

            // provide graphics flushing function with parameters;
            // we could nicely define the flush function here locally 
            // but then gcc would generate a trampoline which is undesirable
            // so we need to shuffle parameters to global variables
            _dc = dc; _rdc = rdc;
            _xlft = xlft; _grtop = grtop;
            _padwidth = padwidth; _padheight = padheight;
            //printf("pad %d/%d draw %d/%d\n", padwidth, padheight, rwidth, rheight);

            // scale while drawing
            regis_draw(rdc, scale, rwidth, rheight, regarg, img->pixels, first_draw, flush);

#ifdef zoom_transform
            if (coord_transformed2)
              SetWorldTransform(rdc, &old_xform2);
#endif

#ifdef regis_use_separate_dc
            // copy rendered graphics from the separate DC into the window DC
            StretchBlt(dc, xlft, grtop, padwidth, padheight,
                       rdc, 0, 0, padwidth, padheight, SRCCOPY);
            DeleteObject(hbm);
            DeleteDC(rdc);
#else
            // restore coordinate mapping of window DC
            if (coord_transformed1)
              SetWorldTransform(rdc, &old_xform1);
#endif

            ExcludeClipRect(dc, xlft, ytop, xrgt, ybot);
          }
          else if (img->len) {  // Draw Image (iTerm2 protocol)

            //draw_img(dc, img);
            // underlay image with background;
            // do it in a copy to avoid flickering
            HDC hdc = CreateCompatibleDC(dc);
            HBITMAP hbm = CreateCompatibleBitmap(dc, xrgt, ybot);
            (void)SelectObject(hdc, hbm);
            if (*cfg.background)
              fill_background(hdc, &(RECT){0, 0, xrgt, ybot});
            else {
              colour bg = colours[term.rvideo ? FG_COLOUR_I : BG_COLOUR_I];
              //bg = RGB(90, 150, 222);  // test background filling
              HBRUSH br = CreateSolidBrush(bg);
              FillRect(hdc, &(RECT){0, 0, xrgt, ybot}, br);
              DeleteObject(br);
            }
            draw_img(hdc, img);
            BitBlt(dc, xlft, ytop, xrgt - xlft, ybot - ytop,
                       hdc, xlft, ytop, SRCCOPY);
            DeleteObject(hbm);
            DeleteDC(hdc);
            ExcludeClipRect(dc, xlft, ytop, xrgt, ybot);
          }
          else {  // Draw Sixel graphis
            // adjust horizontal scrolling
            left -= horclip() / cell_width;

            if (winimg_resume(img)) {
              BITMAPINFO info = {.bmiHeader = {
                .biSize = sizeof(BITMAPINFOHEADER),
                .biWidth = img->pixelwidth,
                .biHeight = - img->pixelheight,  // negative: top line first
                .biPlanes = 1,
                .biBitCount = 32,
                .biCompression = BI_RGB
              }};
              StretchDIBits(dc,
                       left * cell_width + PADDING, top * cell_height + OFFSET + PADDING,
                       img->width * cell_width, img->height * cell_height,
                       0, 0, img->pixelwidth, img->pixelheight,
                       img->pixels, &info, DIB_RGB_COLORS, SRCCOPY);
            }
            ExcludeClipRect(dc,
                       left * cell_width + PADDING, top * cell_height + OFFSET + PADDING,
                       left * cell_width + PADDING + img->width * cell_width,
                       top * cell_height + OFFSET + PADDING + img->height * cell_height
                       );
          }
          if (!backward_img_traversal) {
            // restore clipping region
            ReleaseDC(wnd, dc);
            dc = GetDC(wnd);
          }
        }
        else if (top < 0 || top + img->height > term.rows
                 || left + img->width > term.cols) {
          // we did not check the image part that is scrolled out, or beyond
          // the right margin after narrowing the window,
          // so keep the image for later display
        }
        else {
          //destroy and remove
          destrimg = img;
#ifdef debug_img_list
          printf("paint: do destroy @%lld h %d virt %lld sb %d\n", img->top, img->height, term.virtuallines, term.sblines);
#endif
#ifdef debug_img_over
          printf("@%d:%d destroy over [%d]\n", top, left, img->imgi);
#endif
        }
      }
    }

    // proceed to next image in list; destroy current if requested
    if (destrimg) {
      winimg_remove(destrimg);
    }
  }

  ReleaseDC(wnd, dc);

  // suppress repetitive image painting
  force_imgs = false;
}


#if CYGWIN_VERSION_API_MINOR >= 74

#include <fcntl.h>
#include "charset.h"  // path_win_w_to_posix

void
win_emoji_show(int x0, int y, wchar * efn, void * * bufpoi, int * buflen, int elen, ushort lattr, bool italic)
{
  gdiplus_init();

  GpStatus s;

  bool use_stream = true;
  IStream * fs = 0;
  if (*bufpoi && pSHCreateMemStream) {  // use cached image data
    fs = pSHCreateMemStream(*bufpoi, *buflen);
    s = fs ? Ok : NotImplemented;
  }
  else if (use_stream) {
    s = GdipCreateStreamOnFile(efn, 0 /* FileMode.Open */, &fs);
    gpcheck("stream", s);
    if (s && pSHCreateMemStream) {
      char * fn = path_win_w_to_posix(efn);
      int f = open(fn, O_BINARY | O_RDONLY);
      free(fn);
      if (f >= 0) {
        struct stat stat;
        if (0 == fstat(f, &stat)) {
          char * img = newn(char, stat.st_size);
          int len;
          char * p = img;
          while ((len = read(f, p, stat.st_size - (p - img))) > 0) {
            p += len;
          }
          *bufpoi = img;
          *buflen = p - img;
          fs = pSHCreateMemStream(img, p - img);
          if (fs)
            s = Ok;
        }
        close(f);
      }
    }
  }
  else
    s = NotImplemented;

  GpImage * img = 0;
  if (s == Ok) {
    s = GdipLoadImageFromStream(fs, &img);
    gpcheck("load stream", s);
  }
  else {
    // This is reported to generate a memory leak, so rather use the stream.
    s = GdipLoadImageFromFile(efn, &img);
    gpcheck("load file", s);
  }
  if (s != Ok || !img) {
    if (fs) {
      fs->lpVtbl->Release(fs);
    }
    return;
  }

  int col = PADDING + x0 * cell_width - horclip();
  int row = OFFSET + PADDING + y * cell_height;
  if ((lattr & LATTR_MODE) >= LATTR_BOT)
    row -= cell_height;
  int w = elen * cell_width;
  if ((lattr & LATTR_MODE) != LATTR_NORM) {
    w *= 2;
    // fix position in double-width line
    col += x0 * cell_width;
  }
  int h = cell_height;
  if ((lattr & LATTR_MODE) >= LATTR_TOP)
    h *= 2;
  // glitch: missing clipping for inconsistent double-height lines

  if (cfg.emoji_placement) {
    uint iw = 0;
    uint ih = 0;
    GpStatus width_status  = GdipGetImageWidth(img, &iw);
    GpStatus height_status = GdipGetImageHeight(img, &ih);
    gpcheck("width", width_status);
    gpcheck("height", height_status);
    if (width_status == Ok && height_status == Ok && iw && ih) {
      // consider aspect ratio so that ih/iw == h/w;
      // if EMPL_FULL, always adjust w
      // if ih/iw > h/w, make w smaller
      // if iw/ih > w/h, make h smaller
      if (cfg.emoji_placement == EMPL_FULL && ih * w != h * iw) {
        w = h * iw / ih;
      }
      else if (ih * w > h * iw) {
        int w0 = w;
        w = h * iw / ih;
        if (cfg.emoji_placement == EMPL_MIDDLE) {
          // horizontally center
          col += (w0 - w) / 2;
        }
      }
      else if (iw * h > w * ih) {
        int h0 = h;
        h = w * ih / iw;
        // vertically center
        row += (h0 - h) / 2;
      }
    }
  }

  HDC dc = win_get_paint_dc();

  bool coord_transformed = false;
  int coord_graphics_mode = 0;
  XFORM old_xform;
  if (italic) {
    coord_graphics_mode = SetGraphicsMode(dc, GM_ADVANCED);
  }
  if (coord_graphics_mode && GetWorldTransform(dc, &old_xform)) {
    //XFORM xform = (XFORM){1.0, 0.0, 1.1, 1.0, -1.1, 0.0};
    /* {eM11, eM12, eM21, eM22, eDx, eDy}
       y' = x * eM12 + y * eM22 + eDy
       x' = x * eM11 + y * eM21 + eDx
       x' = x + ( (r+h-1-y) / h) * w/4 - bottom-line_x-undent(w/8)
     */
    XFORM xform = (XFORM){1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    xform.eM21 = ((float)cell_width) * -0.25 / ((float)cell_height);
    //xform.eDx = ((float)cell_width) * 0.25 * ((float)(row - 1) / ((float)cell_height) + 1.0)
    //          - ((float)cell_width) * 0.125;
    xform.eDx = ((float)cell_width) * 
             (0.25 * ((float)(row - 1) / ((float)cell_height) + 1.0) - 0.125);
    coord_transformed = SetWorldTransform(dc, &xform);
  }
  if (coord_graphics_mode && !coord_transformed) {
    SetGraphicsMode(dc, coord_graphics_mode);
    coord_graphics_mode = 0;
  }

  GpGraphics * gr = 0;
  s = GdipCreateFromHDC(dc, &gr);
  gpcheck("hdc", s);
  if (s == Ok && gr) {
    s = GdipDrawImageRectI(gr, img, col, row, w, h);
    gpcheck("draw", s);
    s = GdipFlush(gr, FlushIntentionFlush);
    gpcheck("flush", s);
  }
  if (gr) {
    s = GdipDeleteGraphics(gr);
    gpcheck("delete gr", s);
  }
  s = GdipDisposeImage(img);
  gpcheck("dispose img", s);

  if (coord_transformed) {
    SetWorldTransform(dc, &old_xform);
    SetGraphicsMode(dc, coord_graphics_mode);
  }

  win_release_paint_dc(dc);

  if (fs) {
    // Release stream resources, close file.
    fs->lpVtbl->Release(fs);
  }
}

void
save_img(HDC dc, int x, int y, int w, int h, wstring fn)
{
  gdiplus_init();
  GpStatus s;

  if (!w || !h) {
    // determine size
    BITMAP bitmap;
    HGDIOBJ hbitmap = GetCurrentObject(dc, OBJ_BITMAP);
    GetObject(hbitmap, sizeof(BITMAP), &bitmap);
    //printf("%d %d\n", bitmap.bmHeight, bitmap.bmWidth);
    if (!w)
      w = bitmap.bmWidth - x;
    if (!h)
      h = bitmap.bmHeight - y;
  }

  // provide paintable bitmap of matching size
  HBITMAP copbm = CreateCompatibleBitmap(dc, w, h);
  HDC copdc = CreateCompatibleDC(dc);

  // copy contents into GDI+ bitmap
  (void)SelectObject(copdc, copbm);
  BitBlt(copdc, 0, 0, w, h, dc, x, y, SRCCOPY);
  GpImage* gimg;
  s = GdipCreateBitmapFromHBITMAP(copbm, 0, &gimg);
  gpcheck("create", s);
  DeleteDC(copdc);
  DeleteObject(copbm);

  // create the image file so we get proper access rights
  char * fnp = path_win_w_to_posix(fn);
  int f = open(fnp, O_WRONLY | O_CREAT | O_EXCL, 0600);
  close(f);
  free(fnp);

  // save as png
  CLSID png;
  CLSIDFromString(W("{557CF406-1A04-11D3-9A73-0000F81EF32E}"), &png);
  s = GdipSaveImageToFile(gimg, fn, &png, 0);
  gpcheck("save", s);

  s = GdipDisposeImage(gimg);
  gpcheck("dispose image", s);
}

#else

void
win_emoji_show(int x, int y, wchar * efn, void * * bufpoi, int * buflen, int elen, ushort lattr, bool italic)
{
  (void)x; (void)y;
  (void)efn; (void)bufpoi; (void)buflen;
  (void)elen; (void)lattr; (void)italic;
}

void
save_img(HDC dc, int x, int y, int w, int h, wstring fn)
{
  (void)dc;
  (void)x; (void)y; (void)w; (void)h;
  (void)fn;
}

#endif

