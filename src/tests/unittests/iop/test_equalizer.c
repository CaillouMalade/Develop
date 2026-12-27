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

#include <limits.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>

#include <cmocka.h>

#include "iop/equalizer.c"

#ifdef _WIN32
#include "win/main_wrapper.h"
#endif

static void _test_preview_before_input(void **state)
{
  // switching images can create disabled nodes before the first preview has loaded
  dt_dev_pixelpipe_t pipe = { .iscale = NAN };
  assert_true(dt_dev_pixelpipe_init_preview(&pipe));
  assert_true(pipe.iscale == 1.0f);

  dt_iop_module_t module = { .op = "equalizer", .default_colorspace = default_colorspace,
                             .init_pipe = init_pipe, .cleanup_pipe = cleanup_pipe };
  init(&module);
  GList iop = { .data = &module };
  dt_develop_t dev = { .iop = &iop };
  dt_dev_pixelpipe_create_nodes(&pipe, &dev);
  dt_dev_pixelpipe_iop_t *piece = pipe.nodes->data;
  const dt_iop_equalizer_data_t *d = piece->data;
  assert_false(piece->enabled);
  assert_true(piece->iscale == 1.0f);
  assert_int_equal(d->num_levels, 0);

  dt_dev_pixelpipe_set_input(&pipe, &dev, NULL, 9, 5, 2.0f);
  commit_params(&module, module.default_params, &pipe, piece);
  assert_int_equal(d->num_levels, 4);

  dt_dev_pixelpipe_cleanup(&pipe);
  free(module.default_params);
  free(module.params);
}

static void _test_level_count(void **state)
{
  const struct { int width, height; float scale; int levels; } cases[] = {
    { -1, 16, 1.0f, 0 }, { 16, 0, 1.0f, 0 }, { 16, 16, -1.0f, 0 },
    { 16, 16, NAN, 0 }, { 16, 16, INFINITY, 0 }, { 16, 16, 0.0f, 0 },
    { 1, 16, 1.0f, 1 }, { 9, 5, 1.5f, 3 }, { 16, 16, 0.5f, 4 },
    { 31, 33, 1.0f, 5 }, { 32, 33, 1.0f, 6 }, { INT_MAX, INT_MAX, 2.0f, 6 }
  };
  dt_iop_module_t module = { 0 };
  init(&module);
  for(size_t i = 0; i < G_N_ELEMENTS(cases); i++)
  {
    dt_dev_pixelpipe_t pipe = { .iwidth = cases[i].width, .iheight = cases[i].height,
                                .iscale = cases[i].scale };
    dt_dev_pixelpipe_iop_t piece = { 0 };
    init_pipe(&module, &pipe, &piece);
    dt_iop_equalizer_data_t *d = piece.data;
    assert_int_equal(d->num_levels, cases[i].levels);
    d->num_levels = -1;
    commit_params(&module, module.default_params, &pipe, &piece);
    assert_int_equal(d->num_levels, cases[i].levels);
    cleanup_pipe(&module, &pipe, &piece);
  }
  free(module.default_params);
  free(module.params);
}

static void _test_process(void **state)
{
  dt_iop_module_t module = { 0 };
  init(&module);
  dt_iop_equalizer_params_t *p = module.default_params;
  for(int i = 0; i < DT_IOP_EQUALIZER_BANDS; i++) p->equalizer_y[0][i] = 1.0f;
  dt_dev_pixelpipe_t pipe = { .iwidth = 2, .iheight = 2, .iscale = 1.0f };
  dt_dev_pixelpipe_iop_t piece = { .colors = 4, .iscale = 1.0f };
  init_pipe(&module, &pipe, &piece);
  dt_iop_roi_t roi = { .width = 2, .height = 2, .scale = 1.0f };
  const float DT_ALIGNED_ARRAY in[16] = { 1, 0, 0, 1, 3, 0, 0, 1, 1, 0, 0, 1, 3, 0, 0, 1 };
  float DT_ALIGNED_ARRAY out[16];
  process(&module, &piece, in, out, &roi, &roi);
  assert_float_equal(out[0], 0.0f, 1e-6f);
  assert_float_equal(out[4], 4.0f, 1e-6f);

  const struct { float iscale, scale; } scales[] = {
    { 1.0f, 0.0f }, { 1.0f, -1.0f }, { 1.0f, NAN }, { 1.0f, INFINITY },
    { 1.0f, 1e-12f }, { NAN, 1.0f }, { 0.25f, 1.0f }
  };
  for(size_t i = 0; i < G_N_ELEMENTS(scales); i++)
  {
    pipe.iscale = piece.iscale = scales[i].iscale;
    roi.scale = scales[i].scale;
    commit_params(&module, p, &pipe, &piece);
    memset(out, 0, sizeof(out));
    process(&module, &piece, in, out, &roi, &roi);
    assert_memory_equal(out, in, sizeof(in));
  }
  cleanup_pipe(&module, &pipe, &piece);
  free(module.default_params);
  free(module.params);
}

int main(int argc, char *argv[])
{
  darktable.num_openmp_threads = 1;
  const struct CMUnitTest tests[] = {
    cmocka_unit_test(_test_preview_before_input),
    cmocka_unit_test(_test_level_count),
    cmocka_unit_test(_test_process)
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
