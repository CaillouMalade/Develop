/*
    This file is part of darktable,
    Copyright (C) 2026 darktable developers.

    darktable is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    darktable is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with darktable.  If not, see <http://www.gnu.org/licenses/>.
*/

/*
 * Errors in libjpeg must return to the caller, also when it already fails to
 * initialize because it was built for another ABI. The implementation is
 * included to pass a wrong version there
 */
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

#include "common/darktable.h"
#include "imageio/imageio_jpeg.h"

static int _version = JPEG_LIB_VERSION;

#undef jpeg_create_decompress
#define jpeg_create_decompress(cinfo) \
  jpeg_CreateDecompress((cinfo), _version, sizeof(struct jpeg_decompress_struct))
#undef jpeg_create_compress
#define jpeg_create_compress(cinfo) \
  jpeg_CreateCompress((cinfo), _version, sizeof(struct jpeg_compress_struct))

#include "imageio/imageio_jpeg.c"

#define WD 96
#define HT 64

static uint8_t _pixels[4 * WD * HT];
static uint8_t _jpeg[4 * WD * HT];
static int _length;
static char *_folder;

static int _setup(void **state)
{
  for(int y = 0; y < HT; y++)
    for(int x = 0; x < WD; x++)
    {
      uint8_t *p = _pixels + 4 * (y * WD + x);
      p[0] = 2 * x;
      p[1] = 3 * y;
      p[2] = 100;
    }
  _length = dt_imageio_jpeg_compress(_pixels, _jpeg, WD, HT, 95);
  _folder = g_dir_make_tmp("develop-jpeg-XXXXXX", NULL);
  return _length > 0 && _folder ? 0 : -1;
}

static int _teardown(void **state)
{
  const int res = g_rmdir(_folder);
  g_free(_folder);
  return res;
}

static void _check_pixels(const uint8_t *out)
{
  for(int i = 0; i < WD * HT; i++)
    for(int k = 0; k < 3; k++)
      assert_true(abs(out[4 * i + k] - _pixels[4 * i + k]) <= 12);
}

static void test_memory(void **state)
{
  dt_imageio_jpeg_t jpg;
  // callers pass it uninitialized
  memset(&jpg, 0xA5, sizeof(jpg));
  uint8_t out[sizeof(_pixels)];
  assert_int_equal(dt_imageio_jpeg_decompress_header(_jpeg, _length, &jpg), 0);
  assert_int_equal(jpg.width, WD);
  assert_int_equal(jpg.height, HT);
  assert_int_equal(dt_imageio_jpeg_decompress(&jpg, out), 0);
  _check_pixels(out);
}

static void test_file(void **state)
{
  gchar *name = g_build_filename(_folder, "image.jpg", NULL);
  assert_int_equal(dt_imageio_jpeg_write(name, _pixels, WD, HT, 95, NULL, 0), 0);
  dt_imageio_jpeg_t jpg;
  memset(&jpg, 0xA5, sizeof(jpg));
  uint8_t out[sizeof(_pixels)];
  assert_int_equal(dt_imageio_jpeg_read_header(name, &jpg), 0);
  assert_int_equal(jpg.width, WD);
  assert_int_equal(dt_imageio_jpeg_read(&jpg, out), 0);
  _check_pixels(out);

  assert_true(g_file_set_contents(name, "not a JPEG file", -1, NULL));
  assert_int_not_equal(dt_imageio_jpeg_read_header(name, &jpg), 0);
  assert_true(g_file_set_contents(name, "", 0, NULL));
  assert_int_not_equal(dt_imageio_jpeg_read_header(name, &jpg), 0);
  assert_int_equal(g_unlink(name), 0);
  g_free(name);
}

static void test_bad_header(void **state)
{
  dt_imageio_jpeg_t jpg;
  memset(&jpg, 0xA5, sizeof(jpg));
  const uint8_t text[] = "not a JPEG file";
  assert_int_not_equal(dt_imageio_jpeg_decompress_header(text, sizeof(text), &jpg), 0);

  // cut at every length, in a block of that size so that tools can detect overreads
  int accepted = 0;
  for(int length = 0; length < _length; length++)
  {
    uint8_t *cut = malloc(MAX(length, 1));
    memcpy(cut, _jpeg, length);
    memset(&jpg, 0xA5, sizeof(jpg));
    uint8_t out[sizeof(_pixels)];
    if(!dt_imageio_jpeg_decompress_header(cut, length, &jpg))
    {
      assert_int_equal(jpg.width, WD);
      assert_int_equal(jpg.height, HT);
      dt_imageio_jpeg_decompress(&jpg, out);
      accepted++;
    }
    else
      assert_int_equal(accepted, 0);
    free(cut);
  }
  // only the compressed data may be incomplete
  assert_true(accepted > 0 && accepted < _length - 100);
}

static void test_wrong_abi(void **state)
{
  dt_imageio_jpeg_t jpg;
  memset(&jpg, 0xA5, sizeof(jpg));
  uint8_t out[sizeof(_pixels)];
  gchar *name = g_build_filename(_folder, "image.jpg", NULL);
  assert_true(g_file_set_contents(name, (const char *)_jpeg, _length, NULL));

  _version = JPEG_LIB_VERSION == 62 ? 80 : 62;
  assert_int_not_equal(dt_imageio_jpeg_decompress_header(_jpeg, _length, &jpg), 0);
  assert_int_equal(dt_imageio_jpeg_compress(_pixels, out, WD, HT, 95), 0);
  assert_int_not_equal(dt_imageio_jpeg_read_header(name, &jpg), 0);
  assert_int_not_equal(dt_imageio_jpeg_write(name, _pixels, WD, HT, 95, NULL, 0), 0);
  _version = JPEG_LIB_VERSION;

  assert_int_equal(g_unlink(name), 0);
  g_free(name);
}

static void test_full_buffer(void **state)
{
  // 4 bytes per pixel do not even hold the headers of such a small image
  uint8_t out[4 * 8 * 8];
  assert_int_equal(dt_imageio_jpeg_compress(_pixels, out, 8, 8, 95), 0);

  // noise at the highest quality does not fit into the buffer either
  const int size = 64;
  uint8_t *noise = malloc(4 * size * size);
  uint8_t *packed = malloc(4 * size * size);
  uint32_t seed = 1;
  for(int i = 0; i < 4 * size * size; i++)
    noise[i] = (seed = seed * 1664525u + 1013904223u) >> 24;
  assert_true(dt_imageio_jpeg_compress(noise, packed, size, size, 100) <= 4 * size * size);
  free(noise);
  free(packed);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
    cmocka_unit_test(test_memory),
    cmocka_unit_test(test_file),
    cmocka_unit_test(test_bad_header),
    cmocka_unit_test(test_wrong_abi),
    cmocka_unit_test(test_full_buffer),
  };
  return cmocka_run_group_tests(tests, _setup, _teardown);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
