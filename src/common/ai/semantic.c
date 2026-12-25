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

#include "common/ai/semantic.h"
#include "ai/backend.h"
#include "common/ai_models.h"
#include "common/darktable.h"
#include "common/guided_filter.h"

#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

#define MODEL_FILE "model.onnx"
#define MAX_OUTPUTS 16
#define MAX_DIMS 8

typedef enum _norm_t
{
  NORM_NONE,
  NORM_IMAGENET,
  NORM_HALF,
} _norm_t;

typedef struct _config_t
{
  int targets[MAX_OUTPUTS];
  int count;
  int size;
  int output;
  _norm_t norm;
  gboolean sigmoid;
  char *sha256;
} _config_t;

struct dt_semantic_t
{
  dt_ai_context_t *ctx;
  _config_t config;
  char *id;
  gboolean cpu;
};

static int _target(const char *name)
{
  if(!strcmp(name, "subject")) return DT_MASKS_SEMANTIC_SUBJECT;
  if(!strcmp(name, "sky")) return DT_MASKS_SEMANTIC_SKY;
  return 0;
}

static void _clear_config(_config_t *c)
{
  g_free(c->sha256);
  memset(c, 0, sizeof(*c));
}

// what is wrong with the model's description, or NULL
static const char *_read_config(const dt_ai_model_info_t *info, _config_t *c)
{
  memset(c, 0, sizeof(*c));
  g_autofree gchar *targets = dt_ai_model_attribute_string(info, "targets");
  g_autofree gchar *norm = dt_ai_model_attribute_string(info, "normalization");
  g_autofree gchar *activation = dt_ai_model_attribute_string(info, "activation");
  c->sha256 = dt_ai_model_attribute_string(info, "sha256");
  c->size = dt_ai_model_attribute_int(info, "input_size", 0);
  c->output = dt_ai_model_attribute_int(info, "output_index", 0);
  gchar **names = g_strsplit(targets ? targets : "", ",", -1);
  gboolean known = names[0] != NULL && g_strv_length(names) <= MAX_OUTPUTS;
  for(int i = 0; known && names[i]; i++)
  {
    c->targets[c->count] = _target(g_strstrip(names[i]));
    known = c->targets[c->count++] != 0;
  }
  g_strfreev(names);
  if(!known) return "unknown targets";
  if(c->size < 32 || c->size > 4096) return "unusable input_size";
  if(c->output < 0 || c->output >= MAX_OUTPUTS) return "unusable output_index";
  if(!c->sha256 || strlen(c->sha256) != 64) return "no sha256";
  if(!g_strcmp0(norm, "imagenet")) c->norm = NORM_IMAGENET;
  else if(!g_strcmp0(norm, "half")) c->norm = NORM_HALF;
  else if(!g_strcmp0(norm, "none")) c->norm = NORM_NONE;
  else return "unknown normalization";
  if(!g_strcmp0(activation, "sigmoid")) c->sigmoid = TRUE;
  else if(g_strcmp0(activation, "none")) return "unknown activation";
  return NULL;
}

static gboolean _finds(const char *id, const dt_masks_semantic_target_t target, char **sha256)
{
  dt_ai_model_t *model = dt_ai_models_get_by_id(id);
  const gboolean usable = model && model->status == DT_AI_MODEL_DOWNLOADED
                          && !g_strcmp0(model->task, "semantic");
  dt_ai_model_free(model);
  if(!usable) return FALSE;
  const dt_ai_model_info_t *info = dt_ai_get_model_info_by_id(dt_ai_registry_get_env(), id);
  _config_t c;
  gboolean found = FALSE;
  if(info && !_read_config(info, &c))
    for(int i = 0; i < c.count && !found; i++) found = c.targets[i] == target;
  if(found) *sha256 = g_strdup(c.sha256);
  if(info) _clear_config(&c);
  return found;
}

gboolean dt_semantic_find_model(const dt_masks_semantic_target_t target, char **id, char **sha256)
{
  *id = *sha256 = NULL;
  if(!dt_ai_registry_is_enabled() || !dt_ai_registry_get_env()) return FALSE;
  g_autofree char *active = dt_ai_models_get_active_for_task("semantic");
  if(active && *active && _finds(active, target, sha256))
  {
    *id = g_steal_pointer(&active);
    return TRUE;
  }
  const int count = dt_ai_models_get_count();
  for(int i = 0; i < count && !*id; i++)
  {
    dt_ai_model_t *model = dt_ai_models_get_by_index(i);
    if(model && _finds(model->id, target, sha256)) *id = g_strdup(model->id);
    dt_ai_model_free(model);
  }
  return *id != NULL;
}

static gboolean _verify(const char *id, const char *sha256)
{
  // hashing a few hundred megabytes for every photo of a batch is wasteful:
  // once is enough as long as the file stays as it is
  static gchar *verified = NULL;
  static GMutex lock;
  g_autofree char *dir = dt_ai_models_get_path(id);
  if(!dir) return FALSE;
  g_autofree gchar *path = g_build_filename(dir, MODEL_FILE, NULL);
  GStatBuf st;
  if(g_stat(path, &st)) return FALSE;
  gchar *mark = g_strdup_printf("%s %s %" G_GINT64_FORMAT " %" G_GINT64_FORMAT, path, sha256,
                                (gint64)st.st_size, (gint64)st.st_mtime);
  g_mutex_lock(&lock);
  gboolean ok = !g_strcmp0(verified, mark);
  if(!ok)
  {
    GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
    FILE *file = g_fopen(path, "rb");
    guchar *block = g_malloc(1 << 20);
    for(size_t n; file && (n = fread(block, 1, 1 << 20, file)) > 0;) g_checksum_update(sum, block, n);
    ok = file && !ferror(file) && !g_ascii_strcasecmp(g_checksum_get_string(sum), sha256);
    if(file) fclose(file);
    g_free(block);
    g_checksum_free(sum);
    if(ok)
    {
      g_free(verified);
      verified = g_steal_pointer(&mark);
    }
  }
  g_mutex_unlock(&lock);
  g_free(mark);
  return ok;
}

dt_semantic_t *dt_semantic_load(const char *id, const gboolean cpu, char **error)
{
  dt_ai_environment_t *env = dt_ai_registry_get_env();
  const dt_ai_model_info_t *info = env ? dt_ai_get_model_info_by_id(env, id) : NULL;
  _config_t config = { 0 };
  const char *wrong = info ? _read_config(info, &config) : "not installed";
  if(!wrong && !_verify(id, config.sha256)) wrong = "damaged";
  dt_ai_context_t *ctx = NULL;
  if(!wrong)
  {
    ctx = cpu ? dt_ai_load_model_ext(env, id, MODEL_FILE, DT_AI_PROVIDER_CPU, DT_AI_OPT_ALL, NULL, 0)
              : dt_ai_load_model(env, id, MODEL_FILE, dt_ai_env_get_provider(env));
    if(!ctx) wrong = "cannot be loaded";
    else if(dt_ai_get_input_count(ctx) != 1 || dt_ai_get_output_count(ctx) > MAX_OUTPUTS
            || config.output >= dt_ai_get_output_count(ctx))
      wrong = "unexpected inputs or outputs";
  }
  if(wrong)
  {
    dt_print(DT_DEBUG_ALWAYS, "[semantic] model '%s': %s", id, wrong);
    if(error) *error = g_strdup_printf(_("the model '%s' cannot be used"), id);
    if(ctx) dt_ai_unload_model(ctx);
    _clear_config(&config);
    return NULL;
  }
  dt_semantic_t *s = g_new0(dt_semantic_t, 1);
  s->ctx = ctx;
  s->config = config;
  s->id = g_strdup(id);
  s->cpu = cpu;
  return s;
}

const char *dt_semantic_model(const dt_semantic_t *s)
{
  return s->id;
}

gboolean dt_semantic_on_cpu(const dt_semantic_t *s)
{
  return s->cpu;
}

void dt_semantic_free(dt_semantic_t *s)
{
  if(!s) return;
  dt_ai_unload_model(s->ctx);
  _clear_config(&s->config);
  g_free(s->id);
  g_free(s);
}

// the weights of a triangle as wide as the reduction, so that detail finer
// than the model sees is averaged rather than skipped. first and n say which
// source pixels position i of the target takes
static float *_weights(const int from, const int to, int *taps, int *first)
{
  const float ratio = (float)from / to, support = fmaxf(ratio, 1.0f);
  const int n = *taps = (int)ceilf(support) * 2 + 1;
  float *w = calloc((size_t)to * n, sizeof(float));
  if(!w) return NULL;
  for(int i = 0; i < to; i++)
  {
    const float center = (i + 0.5f) * ratio - 0.5f;
    first[i] = (int)ceilf(center - support);
    float sum = 0.0f;
    for(int k = 0; k < n; k++)
    {
      const int x = first[i] + k;
      if(x < 0 || x >= from) continue;
      w[i * n + k] = fmaxf(0.0f, 1.0f - fabsf(x - center) / support);
      sum += w[i * n + k];
    }
    for(int k = 0; k < n; k++) w[i * n + k] /= sum;
  }
  return w;
}

// src, channels interleaved values a pixel, resized into planes
static gboolean _resize(const float *const restrict src, const int channels,
                        const int width, const int height,
                        float *const restrict dst, const int w, const int h)
{
  int nx, ny;
  int *fx = calloc(w, sizeof(int)), *fy = calloc(h, sizeof(int));
  float *wx = fx ? _weights(width, w, &nx, fx) : NULL;
  float *wy = fy ? _weights(height, h, &ny, fy) : NULL;
  float *rows = dt_alloc_align_float((size_t)channels * w * height);
  const gboolean ok = wx && wy && rows;
  if(ok)
  {
    DT_OMP_FOR()
    for(int y = 0; y < height; y++)
      for(int x = 0; x < w; x++)
        for(int c = 0; c < channels; c++)
        {
          float v = 0.0f;
          for(int k = MAX(0, -fx[x]); k < nx && fx[x] + k < width; k++)
            v += wx[x * nx + k] * src[((size_t)y * width + fx[x] + k) * channels + c];
          rows[((size_t)y * w + x) * channels + c] = v;
        }
    DT_OMP_FOR()
    for(int y = 0; y < h; y++)
      for(int c = 0; c < channels; c++)
        for(int x = 0; x < w; x++)
        {
          float v = 0.0f;
          for(int k = MAX(0, -fy[y]); k < ny && fy[y] + k < height; k++)
            v += wy[y * ny + k] * rows[((size_t)(fy[y] + k) * w + x) * channels + c];
          dst[((size_t)c * h + y) * w + x] = v;
        }
  }
  dt_free_align(rows);
  free(wx);
  free(wy);
  free(fx);
  free(fy);
  return ok;
}

float *dt_semantic_infer(dt_semantic_t *s, const dt_masks_semantic_target_t target,
                         const uint8_t *rgb, const int width, const int height)
{
  const _config_t *c = &s->config;
  int channel = -1;
  for(int i = 0; i < c->count; i++)
    if(c->targets[i] == target) channel = i;
  if(channel < 0 || !rgb || width <= 0 || height <= 0) return NULL;

  const size_t pixels = (size_t)width * height, cells = (size_t)c->size * c->size;
  float *guide = dt_alloc_align_float(4 * pixels);
  float *input = dt_alloc_align_float(4 * cells);
  float *mask = dt_alloc_align_float(pixels);
  float *coarse = dt_alloc_align_float(pixels);
  const int count = dt_ai_get_output_count(s->ctx);
  dt_ai_tensor_t outputs[MAX_OUTPUTS] = { 0 };
  int64_t shapes[MAX_OUTPUTS][MAX_DIMS] = { 0 };
  gboolean ok = guide && input && mask && coarse;
  if(!ok) goto end;

  DT_OMP_FOR()
  for(size_t k = 0; k < pixels; k++)
  {
    for(int i = 0; i < 3; i++) guide[4 * k + i] = rgb[3 * k + i] / 255.0f;
    guide[4 * k + 3] = 0.0f;
  }
  ok = _resize(guide, 4, width, height, input, c->size, c->size);
  if(!ok) goto end;
  static const float mean[][3] = { { 0.0f, 0.0f, 0.0f }, { 0.485f, 0.456f, 0.406f }, { 0.5f, 0.5f, 0.5f } };
  static const float dev[][3] = { { 1.0f, 1.0f, 1.0f }, { 0.229f, 0.224f, 0.225f }, { 1.0f, 1.0f, 1.0f } };
  for(int i = 0; i < 3; i++)
  {
    const float m = mean[c->norm][i], d = 1.0f / dev[c->norm][i];
    float *const plane = input + i * cells;
    DT_OMP_FOR_SIMD()
    for(size_t k = 0; k < cells; k++) plane[k] = (plane[k] - m) * d;
  }

  for(int i = 0; i < count && ok; i++)
  {
    const int dims = dt_ai_get_output_shape(s->ctx, i, shapes[i], MAX_DIMS);
    // only the batch may be left open: a size of its own says nothing about
    // where its values belong
    size_t n = 1;
    ok = dims >= 2 && dims <= MAX_DIMS;
    for(int k = 0; k < dims && ok; k++)
    {
      if(shapes[i][k] <= 0) shapes[i][k] = k ? c->size : 1;
      ok = shapes[i][k] <= 4096;
      n *= shapes[i][k];
    }
    if(!ok || n > (size_t)1 << 28) { ok = FALSE; break; }
    outputs[i] = (dt_ai_tensor_t){ .data = g_try_malloc(n * sizeof(float)), .type = DT_AI_FLOAT,
                                   .shape = shapes[i], .ndim = dims };
    ok = outputs[i].data != NULL;
  }
  if(!ok) goto end;
  int64_t shape[] = { 1, 3, c->size, c->size };
  dt_ai_tensor_t in = { .data = input, .type = DT_AI_FLOAT, .shape = shape, .ndim = 4 };
  ok = !dt_ai_run(s->ctx, &in, 1, outputs, count);
  if(!ok) goto end;

  const dt_ai_tensor_t *out = &outputs[c->output];
  const int oh = out->shape[out->ndim - 2], ow = out->shape[out->ndim - 1];
  const int channels = out->ndim > 2 ? out->shape[out->ndim - 3] : 1;
  ok = channel < channels;
  if(!ok) goto end;
  float *const found = (float *)out->data + (size_t)channel * ow * oh;
  const gboolean sigmoid = c->sigmoid;
  gboolean finite = TRUE;
  for(size_t k = 0; k < (size_t)ow * oh; k++)
  {
    // a driver that ran out of something can return values without an error
    if(dt_isnan(found[k]) || dt_isinf(found[k])) finite = FALSE;
    const float v = sigmoid ? 1.0f / (1.0f + expf(-CLAMPF(found[k], -60.0f, 60.0f))) : found[k];
    found[k] = CLAMPF(v, 0.0f, 1.0f);
  }
  ok = finite && _resize(found, 1, ow, oh, coarse, width, height);
  if(!ok) goto end;

  // the model's grid is coarser than the render: let the edges follow the
  // picture, within about two of its cells
  const int radius = MAX(1, (int)ceilf(2.0f * MAX((float)width / ow, (float)height / oh)));
  guided_filter(guide, coarse, mask, width, height, 4, radius, 0.02f, 1.0f, 0.0f, 1.0f);
  DT_OMP_FOR_SIMD()
  for(size_t k = 0; k < pixels; k++)
    // drop the haze a filter leaves far from any edge
    mask[k] = CLAMPF((mask[k] - 0.02f) / 0.96f, 0.0f, 1.0f);

end:
  for(int i = 0; i < count && i < MAX_OUTPUTS; i++) g_free(outputs[i].data);
  dt_free_align(guide);
  dt_free_align(input);
  dt_free_align(coarse);
  if(ok) return mask;
  dt_free_align(mask);
  return NULL;
}


// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
