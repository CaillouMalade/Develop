/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/edit_batch.h"
#include "common/assets.h"
#include "common/collection.h"
#include "common/database.h"
#include "common/debug.h"
#include "common/history.h"
#include "common/history_snapshot.h"
#include "common/image_cache.h"
#include "common/iop_order.h"
#include "common/mipmap_cache.h"
#include "common/tags.h"
#include "common/undo.h"
#include "control/control.h"
#include "control/jobs.h"
#include "control/jobs/enhance_jobs.h"
#include "control/signal.h"
#include "develop/blend.h"
#include "develop/develop.h"
#include "develop/imageop.h"
#include "views/view.h"

#include <json-glib/json-glib.h>

#define JOURNAL_SCHEMA 1

typedef struct _field_t
{
  gchar *name;  // as in the introspection of the module
  int index;    // element of an array, or -1 for the whole field
  gsize size;
  float delta;
  guint8 *value;
} _field_t;

typedef struct _change_t
{
  gchar *op, *name;
  int version, priority, layer;
  float opacity_delta;
  int enabled;    // -1 leaves the on/off state alone
  float opacity;  // negative leaves the blending alone
  GList *fields;
} _change_t;

struct dt_edit_state_t
{
  gchar *name;
  void *params;
  gboolean enabled;
  float opacity;
};

struct dt_edit_patch_t
{
  dt_imgid_t source;
  gchar *maker, *model, *lens;
  gboolean raw, relative;
  float kelvin, tint;
  GList *changes;
};

typedef struct _target_t
{
  dt_imgid_t imgid;
  dt_edit_status_t status;
  gchar *file;
  gchar *result;
  gchar *expected;    // history hash when the edit was submitted
  gboolean pristine;  // it had automatic adjustments at most
  gboolean undone;    // canceled by undo: redo queues it again
  gboolean saved;     // the fields below hold an applied edit
  int before, before_end, after, after_end;
  dt_history_hash_values_t before_hash, after_hash;
  gboolean tagged;
} _target_t;

typedef struct _batch_t
{
  int refs;
  dt_edit_patch_t *patch;
  GPtrArray *targets;
  gchar *journal;
  gboolean stale;     // the journal predates an edit by an earlier batch
  gboolean modified;  // at least one photo was changed
} _batch_t;

static struct
{
  GList *queue;       // batches with pending photos, oldest first
  GList *recent;      // batches since the queue was last empty
  GList *interrupted; // batches of a previous session, not yet decided
  gboolean scanned, held;
  guint tick;
  dt_imgid_t decoding, decoded;
  gboolean decoded_ok;
} _state = { 0 };

static void _schedule(guint delay);
static dt_edit_balance_t _balance;

void dt_edit_batch_set_balance(dt_edit_balance_t convert)
{
  _balance = convert;
}

void dt_edit_patch_balance(dt_edit_patch_t *patch, float kelvin, float tint)
{
  patch->kelvin = kelvin;
  patch->tint = tint;
}

/* patches */

gboolean dt_edit_op_links(const char *op)
{
  // geometry, repairs and per-image bookkeeping. Their values describe one
  // photo's framing or shapes and are meaningless on another
  static const char *own[] = { "ashift", "clipping", "colormapping", "crop", "enlargecanvas", "finalscale",
                               "flip", "liquify", "mask_manager", "overlay", "rasterfile", "retouch",
                               "rotatepixels", "scalepixels", "spots" };
  if(!op || !*op) return FALSE;
  for(int i = 0; i < G_N_ELEMENTS(own); i++)
    if(!strcmp(op, own[i])) return FALSE;
  return TRUE;
}

dt_edit_state_t *dt_edit_state_new(const dt_develop_t *dev, const dt_iop_module_t *module)
{
  const dt_dev_history_item_t *item = NULL;
  int i = 0;
  for(GList *it = dev->history; it && i < dev->history_end; it = it->next, i++)
    if(((dt_dev_history_item_t *)it->data)->module == module) item = it->data;
  const dt_develop_blend_params_t *blend = item ? item->blend_params : module->default_blendop_params;
  dt_edit_state_t *state = g_new0(dt_edit_state_t, 1);
  state->name = g_strdup(item ? item->multi_name : module->multi_name);
  state->params = g_malloc0(MAX(1, module->params_size));
  if(module->params_size)
    memcpy(state->params, item ? item->params : module->default_params, module->params_size);
  state->enabled = item ? item->enabled != FALSE : module->default_enabled != FALSE;
  state->opacity = blend ? blend->opacity : 100.f;
  return state;
}

void dt_edit_state_free(dt_edit_state_t *state)
{
  if(!state) return;
  g_free(state->name);
  g_free(state->params);
  g_free(state);
}

static void _free_field(gpointer data)
{
  _field_t *f = data;
  g_free(f->name);
  g_free(f->value);
  g_free(f);
}

static void _free_change(gpointer data)
{
  _change_t *c = data;
  g_free(c->op);
  g_free(c->name);
  g_list_free_full(c->fields, _free_field);
  g_free(c);
}

dt_edit_patch_t *dt_edit_patch_new(dt_imgid_t source, gboolean relative)
{
  dt_edit_patch_t *patch = g_new0(dt_edit_patch_t, 1);
  patch->source = source;
  patch->relative = relative;
  const dt_image_t *img = dt_image_cache_get(source, 'r');
  if(img)
  {
    patch->maker = g_strdup(img->camera_maker);
    patch->model = g_strdup(img->camera_model);
    patch->lens = g_strdup(img->exif_lens);
    patch->raw = dt_image_is_raw(img);
    dt_image_cache_read_release(img);
  }
  return patch;
}

void dt_edit_patch_free(dt_edit_patch_t *patch)
{
  if(!patch) return;
  g_free(patch->maker);
  g_free(patch->model);
  g_free(patch->lens);
  g_list_free_full(patch->changes, _free_change);
  g_free(patch);
}

static const dt_introspection_field_t *_fields(const dt_iop_module_t *module)
{
  return module->have_introspection && module->so->get_introspection_linear
         ? module->so->get_introspection_linear() : NULL;
}

// the size of one element if the array can be changed one at a time. Strings
// and lists of structures, such as curve nodes, only make sense as a whole
static gsize _element_size(const dt_introspection_field_t *f)
{
  if(f->header.type != DT_INTROSPECTION_TYPE_ARRAY || !f->Array.count) return 0;
  switch(f->Array.type)
  {
    case DT_INTROSPECTION_TYPE_FLOAT:
    case DT_INTROSPECTION_TYPE_DOUBLE:
    case DT_INTROSPECTION_TYPE_SHORT:
    case DT_INTROSPECTION_TYPE_USHORT:
    case DT_INTROSPECTION_TYPE_INT:
    case DT_INTROSPECTION_TYPE_UINT:
    case DT_INTROSPECTION_TYPE_BOOL:
    case DT_INTROSPECTION_TYPE_ENUM:
      return f->header.size / f->Array.count;
    default:
      return 0;
  }
}

static void _add_field(_change_t *c, const dt_introspection_field_t *f, const int index,
                       const gsize size, const void *value)
{
  _field_t *field = g_new0(_field_t, 1);
  field->name = g_strdup(f->header.name);
  field->index = index;
  field->size = size;
  field->value = g_malloc(size);
  memcpy(field->value, value, size);
  c->fields = g_list_append(c->fields, field);
}

static int _layer_number(const dt_iop_module_t *module)
{
  if(strcmp(module->op, "developlayer") || module->iop_order == INT_MAX) return 0;
  const int *number = module->get_p(module->params, "number");
  return number ? *number : 0;
}

gboolean dt_edit_patch_slider(dt_edit_patch_t *patch, const dt_iop_module_t *module,
                              const void *value)
{
  if(!module || !value || !dt_edit_op_links(module->op)) return FALSE;
  if(!strcmp(module->op, "developlayer") && !_layer_number(module)) return FALSE;
  for(const dt_introspection_field_t *f = _fields(module);
      f && f->header.type != DT_INTROSPECTION_TYPE_NONE; f++)
  {
    if(f->header.type != DT_INTROSPECTION_TYPE_FLOAT || strstr(f->header.name, "[0]")
       || f->header.offset + sizeof(float) > module->params_size
       || (const char *)module->params + f->header.offset != value) continue;
    if(!patch) return TRUE;
    _change_t *c = NULL;
    for(GList *it = patch->changes; it; it = it->next)
    {
      _change_t *item = it->data;
      if(!strcmp(item->op, module->op) && item->priority == module->multi_priority) c = item;
    }
    if(!c)
    {
      c = g_new0(_change_t, 1);
      c->op = g_strdup(module->op);
      c->name = g_strdup(module->multi_name);
      c->version = module->version();
      c->priority = module->multi_priority;
      c->layer = _layer_number(module);
      c->enabled = module->enabled ? 1 : -1;
      c->opacity = -1.f;
      patch->changes = g_list_append(patch->changes, c);
    }
    _add_field(c, f, -1, sizeof(float), value);
    return TRUE;
  }
  return FALSE;
}

gboolean dt_edit_patch_add(dt_edit_patch_t *patch, const dt_iop_module_t *module,
                           const dt_edit_state_t *before, const dt_edit_state_t *after)
{
  if(!dt_edit_op_links(module->op)) return FALSE;
  if(!strcmp(module->op, "developlayer"))
  {
    const int *number = module->get_p(before->params, "number");
    if(!number || !*number || *number != _layer_number(module)) return FALSE;
  }
  _change_t *c = g_new0(_change_t, 1);
  const char *old = before->params, *now = after->params;
  for(const dt_introspection_field_t *f = _fields(module);
      f && f->header.type != DT_INTROSPECTION_TYPE_NONE; f++)
  {
    // containers are described again by their members, and members of an
    // array element only for the first one
    if(f->header.type == DT_INTROSPECTION_TYPE_STRUCT || f->header.type == DT_INTROSPECTION_TYPE_UNION
       || strstr(f->header.name, "[0]") || f->header.offset + f->header.size > module->params_size)
      continue;
    const gsize offset = f->header.offset, element = _element_size(f);
    if(!memcmp(old + offset, now + offset, f->header.size)) continue;
    if(!element)
    {
      _add_field(c, f, -1, f->header.size, now + offset);
      if(patch->relative && f->header.type == DT_INTROSPECTION_TYPE_FLOAT
         && (!strcmp(module->op, "developlayer")
             || (!strcmp(module->op, "exposure") && !strcmp(f->header.name, "exposure"))))
      {
        _field_t *field = g_list_last(c->fields)->data;
        field->delta = *(const float *)(now + offset) - *(const float *)(old + offset);
      }
    }
    else
      for(gsize i = 0; i < f->Array.count; i++)
        if(memcmp(old + offset + i * element, now + offset + i * element, element))
          _add_field(c, f, i, element, now + offset + i * element);
  }
  c->opacity = after->opacity != before->opacity ? after->opacity : -1.f;
  if(patch->relative && !strcmp(module->op, "developlayer"))
    c->opacity_delta = after->opacity - before->opacity;
  if(!c->fields && c->opacity < 0.f && before->enabled == after->enabled)
  {
    _free_change(c);
    return FALSE;
  }
  // a value only shows in an enabled module
  c->enabled = after->enabled || before->enabled ? after->enabled : -1;
  c->op = g_strdup(module->op);
  c->name = g_strdup(before->name);
  c->version = module->version();
  c->priority = module->multi_priority;
  c->layer = _layer_number(module);
  patch->changes = g_list_append(patch->changes, c);
  return TRUE;
}

// where a field lives in this build's parameters, or NULL
static char *_locate(const dt_iop_module_t *module, const _field_t *field)
{
  for(const dt_introspection_field_t *f = _fields(module);
      f && f->header.type != DT_INTROSPECTION_TYPE_NONE; f++)
  {
    if(strcmp(f->header.name, field->name)) continue;
    const gsize element = _element_size(f);
    const gsize size = field->index < 0 ? f->header.size : element;
    if(size != field->size || (field->index >= 0 && field->index >= (gint64)f->Array.count)) return NULL;
    const gsize offset = f->header.offset + (field->index < 0 ? 0 : field->index * element);
    return offset + size > module->params_size ? NULL : (char *)module->params + offset;
  }
  return NULL;
}

/* photos */

static gchar *_file(const dt_imgid_t imgid)
{
  gchar *file = NULL;
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT filename FROM main.images WHERE id = ?1", -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
  if(sqlite3_step(stmt) == SQLITE_ROW) file = g_strdup((const char *)sqlite3_column_text(stmt, 0));
  sqlite3_finalize(stmt);
  return file;
}

static gchar *_hex(const guint8 *bytes, const int len)
{
  GString *text = g_string_new(NULL);
  for(int i = 0; bytes && i < len; i++) g_string_append_printf(text, "%02x", bytes[i]);
  return g_string_free(text, FALSE);
}

static gchar *_history_state(const dt_imgid_t imgid, gboolean *pristine)
{
  dt_history_hash_values_t hash;
  dt_history_hash_read(imgid, &hash);
  gchar *state = _hex(hash.current, hash.current_len);
  if(pristine)
  {
    *pristine = !hash.current
      || (hash.basic && hash.basic_len == hash.current_len && !memcmp(hash.basic, hash.current, hash.current_len))
      || (hash.auto_apply && hash.auto_apply_len == hash.current_len
          && !memcmp(hash.auto_apply, hash.current, hash.current_len));
  }
  dt_history_hash_free(&hash);
  return state;
}

static gboolean _is_state(const dt_imgid_t imgid, const dt_history_hash_values_t *hash)
{
  g_autofree gchar *now = _history_state(imgid, NULL);
  g_autofree gchar *then = _hex(hash->current, hash->current_len);
  return !strcmp(now, then);
}

static guint8 *_duplicate(const guint8 *bytes, const int len)
{
  guint8 *copy = bytes && len > 0 ? g_malloc(len) : NULL;
  if(copy) memcpy(copy, bytes, len);
  return copy;
}

static void _write_hash(const dt_imgid_t imgid, const dt_history_hash_values_t *hash)
{
  // dt_history_hash_write() takes ownership of the buffers
  dt_history_hash_values_t copy = *hash;
  copy.basic = _duplicate(hash->basic, hash->basic_len);
  copy.auto_apply = _duplicate(hash->auto_apply, hash->auto_apply_len);
  copy.current = _duplicate(hash->current, hash->current_len);
  dt_history_hash_write(imgid, &copy);
}

static gboolean _initialized(const dt_imgid_t imgid)
{
  const dt_image_t *img = dt_image_cache_get(imgid, 'r');
  if(!img) return FALSE;
  const gboolean done = (img->flags & DT_IMAGE_AUTO_PRESETS_APPLIED) != 0;
  dt_image_cache_read_release(img);
  return done;
}

static gboolean _decode(const dt_imgid_t imgid)
{
  dt_mipmap_buffer_t buf;
  dt_mipmap_cache_get(&buf, imgid, DT_MIPMAP_FULL, DT_MIPMAP_BLOCKING, 'r');
  const gboolean ok = buf.buf && buf.width > 0 && buf.height > 0;
  if(buf.cache_entry) dt_mipmap_cache_release(&buf);
  // the cache would keep the failure after the original is back
  if(!ok) dt_mipmap_cache_evict_at_size(imgid, DT_MIPMAP_FULL);
  return ok;
}

static guint _changed_tag(void)
{
  guint tag = 0;
  dt_tag_new("darktable|changed", &tag);
  return tag;
}

static void _refresh(const dt_imgid_t imgid)
{
  dt_image_cache_set_change_timestamp(imgid);
  dt_mipmap_cache_remove(imgid);
  dt_image_synch_xmp(imgid);
  DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_DEVELOP_MIPMAP_UPDATED, imgid);
  dt_enhance_image(imgid);
}

/* batches */

static void _forget(_target_t *t)
{
  if(t->saved)
  {
    dt_history_snapshot_clear(t->imgid, t->before);
    dt_history_snapshot_clear(t->imgid, t->after);
  }
  t->saved = FALSE;
  dt_history_hash_free(&t->before_hash);
  dt_history_hash_free(&t->after_hash);
}

static void _free_target(gpointer data)
{
  _target_t *t = data;
  _forget(t);
  g_free(t->file);
  g_free(t->result);
  g_free(t->expected);
  g_free(t);
}

static void _unref(gpointer data)
{
  _batch_t *b = data;
  if(--b->refs) return;
  dt_edit_patch_free(b->patch);
  g_ptr_array_free(b->targets, TRUE);
  g_free(b->journal);
  g_free(b);
}

static _batch_t *_ref(_batch_t *b)
{
  b->refs++;
  return b;
}

static _batch_t *_new_batch(dt_edit_patch_t *patch)
{
  _batch_t *b = g_new0(_batch_t, 1);
  b->patch = patch;
  b->targets = g_ptr_array_new_with_free_func(_free_target);
  return b;
}

static _target_t *_pending(const _batch_t *b, const dt_imgid_t imgid)
{
  for(guint i = 0; i < b->targets->len; i++)
  {
    _target_t *t = g_ptr_array_index(b->targets, i);
    if(t->status == DT_EDIT_PENDING && (!dt_is_valid_imgid(imgid) || t->imgid == imgid)) return t;
  }
  return NULL;
}

static void _expect(_target_t *t)
{
  g_clear_pointer(&t->result, g_free);
  g_free(t->expected);
  t->expected = _history_state(t->imgid, &t->pristine);
}

/* journal */

static gboolean _write_journal(_batch_t *b)
{
  if(!b->journal)
  {
    char dir[PATH_MAX] = { 0 };
    if(!dt_assets_dir("batches", dir, sizeof(dir))) return FALSE;
    // batches are recovered in the order of their names
    g_autofree gchar *id = g_uuid_string_random();
    g_autofree gchar *name = g_strdup_printf("%016" G_GINT64_MODIFIER "x-%s.json", g_get_real_time(), id);
    b->journal = g_build_filename(dir, name, NULL);
  }
  JsonBuilder *json = json_builder_new();
#define MEMBER(name, type, value) \
  json_builder_set_member_name(json, name); \
  json_builder_add_##type##_value(json, value)
  json_builder_begin_object(json);
  MEMBER("schema", int, b->patch->relative || b->patch->kelvin || b->patch->tint ? 2 : JOURNAL_SCHEMA);
  MEMBER("relative", boolean, b->patch->relative);
  MEMBER("kelvin", double, b->patch->kelvin);
  MEMBER("tint", double, b->patch->tint);
  MEMBER("source", int, b->patch->source);
  MEMBER("maker", string, b->patch->maker ? b->patch->maker : "");
  MEMBER("model", string, b->patch->model ? b->patch->model : "");
  MEMBER("lens", string, b->patch->lens ? b->patch->lens : "");
  MEMBER("raw", boolean, b->patch->raw);
  json_builder_set_member_name(json, "changes");
  json_builder_begin_array(json);
  for(GList *it = b->patch->changes; it; it = it->next)
  {
    const _change_t *c = it->data;
    json_builder_begin_object(json);
    MEMBER("op", string, c->op);
    MEMBER("name", string, c->name);
    MEMBER("version", int, c->version);
    MEMBER("priority", int, c->priority);
    MEMBER("layer", int, c->layer);
    MEMBER("enabled", int, c->enabled);
    MEMBER("opacity", double, c->opacity);
    MEMBER("opacity_delta", double, c->opacity_delta);
    json_builder_set_member_name(json, "fields");
    json_builder_begin_array(json);
    for(GList *l = c->fields; l; l = l->next)
    {
      const _field_t *f = l->data;
      g_autofree gchar *value = g_base64_encode(f->value, f->size);
      json_builder_begin_object(json);
      MEMBER("name", string, f->name);
      MEMBER("index", int, f->index);
      MEMBER("value", string, value);
      MEMBER("delta", double, f->delta);
      json_builder_end_object(json);
    }
    json_builder_end_array(json);
    json_builder_end_object(json);
  }
  json_builder_end_array(json);
  json_builder_set_member_name(json, "photos");
  json_builder_begin_array(json);
  for(guint i = 0; i < b->targets->len; i++)
  {
    const _target_t *t = g_ptr_array_index(b->targets, i);
    if(t->status != DT_EDIT_PENDING) continue;
    json_builder_begin_object(json);
    MEMBER("id", int, t->imgid);
    MEMBER("file", string, t->file ? t->file : "");
    MEMBER("expected", string, t->expected ? t->expected : "");
    MEMBER("pristine", boolean, t->pristine);
    if(t->result)
    {
      MEMBER("result", string, t->result);
    }
    json_builder_end_object(json);
  }
  json_builder_end_array(json);
  json_builder_end_object(json);
#undef MEMBER
  JsonGenerator *generator = json_generator_new();
  JsonNode *root = json_builder_get_root(json);
  json_generator_set_root(generator, root);
  gsize len = 0;
  g_autofree gchar *text = json_generator_to_data(generator, &len);
  GError *error = NULL;
  const gboolean ok = g_file_set_contents(b->journal, text, len, &error);
  if(!ok)
  {
    dt_print(DT_DEBUG_ALWAYS, "[edit_batch] cannot write the journal: %s", error->message);
    g_error_free(error);
  }
  json_node_free(root);
  g_object_unref(generator);
  g_object_unref(json);
  b->stale = !ok;
  return ok;
}

static void _remove_journal(_batch_t *b)
{
  if(b->journal) g_unlink(b->journal);
  g_clear_pointer(&b->journal, g_free);
}

static JsonObject *_object_at(JsonArray *array, const guint i)
{
  JsonNode *node = json_array_get_element(array, i);
  return JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : NULL;
}

static JsonArray *_array_of(JsonObject *object, const char *name)
{
  JsonNode *node = json_object_get_member(object, name);
  return node && JSON_NODE_HOLDS_ARRAY(node) ? json_node_get_array(node) : NULL;
}

static _batch_t *_read_journal(const char *path)
{
  JsonParser *parser = json_parser_new();
  _batch_t *b = NULL;
  if(!json_parser_load_from_file(parser, path, NULL)) goto end;
  JsonNode *root = json_parser_get_root(parser);
  JsonObject *top = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
  const int schema = top ? json_object_get_int_member_with_default(top, "schema", 0) : 0;
  if(schema != JOURNAL_SCHEMA && schema != 2) goto end;
  JsonArray *changes = _array_of(top, "changes"), *photos = _array_of(top, "photos");
  if(!changes || !photos) goto end;

  dt_edit_patch_t *patch = g_new0(dt_edit_patch_t, 1);
  if(schema == 2)
  {
    patch->relative = json_object_get_boolean_member_with_default(top, "relative", FALSE);
    patch->kelvin = json_object_get_double_member_with_default(top, "kelvin", 0.);
    patch->tint = json_object_get_double_member_with_default(top, "tint", 0.);
  }
  patch->source = json_object_get_int_member_with_default(top, "source", NO_IMGID);
  patch->maker = g_strdup(json_object_get_string_member_with_default(top, "maker", ""));
  patch->model = g_strdup(json_object_get_string_member_with_default(top, "model", ""));
  patch->lens = g_strdup(json_object_get_string_member_with_default(top, "lens", ""));
  patch->raw = json_object_get_boolean_member_with_default(top, "raw", FALSE);
  for(guint i = 0; i < json_array_get_length(changes); i++)
  {
    JsonObject *o = _object_at(changes, i);
    if(!o) continue;
    _change_t *c = g_new0(_change_t, 1);
    c->op = g_strdup(json_object_get_string_member_with_default(o, "op", ""));
    c->name = g_strdup(json_object_get_string_member_with_default(o, "name", ""));
    c->version = json_object_get_int_member_with_default(o, "version", 0);
    c->priority = json_object_get_int_member_with_default(o, "priority", 0);
    c->layer = json_object_get_int_member_with_default(o, "layer", 0);
    c->enabled = json_object_get_int_member_with_default(o, "enabled", -1);
    c->opacity = json_object_get_double_member_with_default(o, "opacity", -1.);
    if(patch->relative) c->opacity_delta = json_object_get_double_member_with_default(o, "opacity_delta", 0.);
    JsonArray *fields = _array_of(o, "fields");
    for(guint k = 0; fields && k < json_array_get_length(fields); k++)
    {
      JsonObject *v = _object_at(fields, k);
      if(!v) continue;
      _field_t *f = g_new0(_field_t, 1);
      f->name = g_strdup(json_object_get_string_member_with_default(v, "name", ""));
      f->index = json_object_get_int_member_with_default(v, "index", -1);
      if(patch->relative) f->delta = json_object_get_double_member_with_default(v, "delta", 0.);
      f->value = g_base64_decode(json_object_get_string_member_with_default(v, "value", ""), &f->size);
      c->fields = g_list_append(c->fields, f);
    }
    patch->changes = g_list_append(patch->changes, c);
  }
  b = _new_batch(patch);
  b->refs = 1;
  b->journal = g_strdup(path);
  for(guint i = 0; i < json_array_get_length(photos); i++)
  {
    JsonObject *o = _object_at(photos, i);
    const dt_imgid_t id = o ? json_object_get_int_member_with_default(o, "id", NO_IMGID) : NO_IMGID;
    if(!dt_is_valid_imgid(id)) continue;
    // an identifier can be used again after its photo left the library
    g_autofree gchar *file = _file(id);
    if(!file || g_strcmp0(file, json_object_get_string_member_with_default(o, "file", ""))) continue;
    const gchar *result = json_object_get_string_member_with_default(o, "result", NULL);
    if(result)
    {
      g_autofree gchar *current = _history_state(id, NULL);
      if(!g_strcmp0(result, current)) continue;
    }
    _target_t *t = g_new0(_target_t, 1);
    t->imgid = id;
    t->file = g_steal_pointer(&file);
    t->result = g_strdup(result);
    t->expected = g_strdup(json_object_get_string_member_with_default(o, "expected", ""));
    t->pristine = json_object_get_boolean_member_with_default(o, "pristine", FALSE);
    g_ptr_array_add(b->targets, t);
  }

end:
  if(!b) dt_print(DT_DEBUG_ALWAYS, "[edit_batch] cannot read the journal `%s'", path);
  g_object_unref(parser);
  return b;
}

/* applying */

static dt_iop_module_t *_find(const dt_develop_t *dev, const _change_t *c)
{
  dt_iop_module_t *match = NULL;
  int count = 0;
  for(GList *it = dev->iop; it; it = it->next)
  {
    dt_iop_module_t *module = it->data;
    if(strcmp(module->op, c->op)) continue;
    if(!strcmp(c->op, "developlayer"))
    {
      const int number = _layer_number(module);
      if(number && !strcmp(module->multi_name, c->name))
      {
        count++;
        if(number == c->layer) match = module;
      }
      continue;
    }
    if(!c->priority)
    {
      if(!module->multi_priority) return module;
      continue;
    }
    if(!module->multi_priority || strcmp(module->multi_name, c->name)) continue;
    if(module->multi_priority == c->priority) return module;
    match = module;
    count++;
  }
  return count == 1 ? match : NULL;
}

// put the patch into the loaded modules. Lists those that changed
static dt_edit_status_t _patch(dt_develop_t *dev, const dt_edit_patch_t *patch, GList **changed)
{
  for(GList *it = patch->changes; it; it = it->next)
  {
    const _change_t *c = it->data;
    const dt_image_t *img = &dev->image_storage;
    const gboolean balance = !strcmp(c->op, "temperature") && (patch->kelvin || patch->tint);
    if(balance && dt_image_is_raw(img) != patch->raw) return DT_EDIT_SKIPPED_CAMERA;
    const gboolean camera = (!balance && !strcmp(c->op, "temperature")) || !strcmp(c->op, "rawprepare");
    const gboolean lens = !strcmp(c->op, "lens");
    if((camera || lens)
       && (g_strcmp0(img->camera_maker, patch->maker) || g_strcmp0(img->camera_model, patch->model)
           || (camera && dt_image_is_raw(img) != patch->raw)
           || (lens && g_strcmp0(img->exif_lens, patch->lens))))
      return DT_EDIT_SKIPPED_CAMERA;
    dt_iop_module_t *module = _find(dev, c);
    if(!module)
      return c->priority || !strcmp(c->op, "developlayer") ? DT_EDIT_SKIPPED_LAYER : DT_EDIT_FAILED;
    if(module->hide_enable_button && !module->default_enabled) return DT_EDIT_SKIPPED_INPUT;
    if(module->version() != c->version) return DT_EDIT_FAILED;
    gboolean differs = FALSE;
    if(balance)
    {
      if(!_balance) return DT_EDIT_SKIPPED_INPUT;
      const dt_edit_status_t status = _balance(module, patch->kelvin, patch->tint);
      if(status != DT_EDIT_APPLIED && status != DT_EDIT_UNCHANGED) return status;
      differs = status == DT_EDIT_APPLIED;
    }
    for(GList *l = balance ? NULL : c->fields; l; l = l->next)
    {
      const _field_t *f = l->data;
      char *field = _locate(module, f);
      if(!field) return DT_EDIT_FAILED;
      float adjusted;
      const void *value = f->value;
      if(f->delta)
      {
        const dt_introspection_field_t *desc = module->so->get_f(f->name);
        if(!desc || desc->header.type != DT_INTROSPECTION_TYPE_FLOAT || f->size != sizeof(float)
           || !isfinite(f->delta)) return DT_EDIT_FAILED;
        adjusted = CLAMP(*(float *)field + f->delta, desc->Float.Min, desc->Float.Max);
        value = &adjusted;
      }
      differs |= memcmp(field, value, f->size) != 0;
      memcpy(field, value, f->size);
    }
    if(c->opacity >= 0.f)
    {
      const float opacity = c->opacity_delta
                              ? CLAMP(module->blend_params->opacity + c->opacity_delta, 0.f, 100.f)
                              : c->opacity;
      differs |= module->blend_params->opacity != opacity;
      module->blend_params->opacity = opacity;
    }
    if(c->enabled >= 0 && !module->hide_enable_button)
    {
      differs |= (module->enabled != FALSE) != c->enabled;
      module->enabled = c->enabled;
    }
    if(differs) *changed = g_list_append(*changed, module);
  }
  return DT_EDIT_APPLIED;
}

void dt_edit_apply_sliders(dt_develop_t *dev, const GList *fields)
{
  GList *changed = NULL;
  for(const GList *it = fields; it; it = it->next)
  {
    GList *modules = NULL;
    const dt_edit_status_t status = _patch(dev, it->data, &modules);
    if(status != DT_EDIT_APPLIED)
      dt_control_log(_("could not match a copied slider on image %d"), dev->image_storage.id);
    for(GList *l = modules; l; l = l->next)
      if(!g_list_find(changed, l->data)) changed = g_list_append(changed, l->data);
    g_list_free(modules);
  }
  for(GList *l = changed; l; l = l->next)
    dt_dev_add_history_item_ext(dev, l->data, FALSE, TRUE);
  g_list_free(changed);
}

// the writers do not report errors: compare what the database holds
static gboolean _written(const dt_develop_t *dev, const dt_imgid_t imgid, const GList *changed)
{
  int end = -1;
  dt_image_get_history_end(imgid, &end);
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT COUNT(*) FROM main.history WHERE imgid = ?1", -1, &stmt, NULL);
  DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
  const int rows = sqlite3_step(stmt) == SQLITE_ROW ? sqlite3_column_int(stmt, 0) : -1;
  sqlite3_finalize(stmt);
  gboolean ok = end == dev->history_end && rows == g_list_length(dev->history);
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT op_params, enabled FROM main.history"
                              " WHERE imgid = ?1 AND operation = ?2 AND multi_priority = ?3"
                              " ORDER BY num DESC LIMIT 1", -1, &stmt, NULL);
  for(const GList *it = changed; it && ok; it = it->next)
  {
    const dt_iop_module_t *module = it->data;
    DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, imgid);
    DT_DEBUG_SQLITE3_BIND_TEXT(stmt, 2, module->op, -1, SQLITE_TRANSIENT);
    DT_DEBUG_SQLITE3_BIND_INT(stmt, 3, module->multi_priority);
    ok = sqlite3_step(stmt) == SQLITE_ROW
      && sqlite3_column_bytes(stmt, 0) == module->params_size
      && (!module->params_size || !memcmp(sqlite3_column_blob(stmt, 0), module->params, module->params_size))
      && (sqlite3_column_int(stmt, 1) != 0) == (module->enabled != FALSE);
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
  }
  sqlite3_finalize(stmt);
  return ok;
}

static void _load(dt_develop_t *dev, const dt_edit_patch_t *patch, const dt_imgid_t imgid)
{
  const dt_image_t *img = dt_image_cache_get(imgid, 'r');
  if(img)
  {
    dev->image_storage = *img;
    dt_image_cache_read_release(img);
  }
  dt_pthread_mutex_lock(&darktable.dev_threadsafe);
  dev->iop = dt_iop_load_modules_ext(dev, TRUE);
  dt_dev_reset_chroma(dev);
  // the history holds every tool that is on by default. Any other one starts
  // from defaults that may depend on the photo
  for(GList *it = patch->changes; it; it = it->next)
    for(GList *l = dev->iop; l; l = l->next)
    {
      dt_iop_module_t *module = l->data;
      if(!strcmp(module->op, ((_change_t *)it->data)->op)) dt_iop_reload_defaults(module);
    }
  dt_dev_read_history_ext(dev, imgid, TRUE);
  dt_pthread_mutex_unlock(&darktable.dev_threadsafe);
}

static dt_edit_status_t _edit(_batch_t *b, _target_t *t)
{
  const dt_imgid_t imgid = t->imgid;
  gboolean pristine = FALSE;
  g_autofree gchar *state = _history_state(imgid, &pristine);
  const gboolean conflict = g_strcmp0(state, t->expected) && !(pristine && t->pristine);

  // a newer edit may already include the delta from an interrupted commit
  if(t->result && !g_strcmp0(state, t->result)) return DT_EDIT_UNCHANGED;
  if(conflict && t->result) return DT_EDIT_UNCERTAIN;
  // loading it would set it up again, on top of what was done elsewhere
  if(conflict && (b->patch->relative || !_initialized(imgid))) return DT_EDIT_CONFLICT;

  dt_develop_t dev;
  if(!_initialized(imgid))
  {
    // set it up like opening it would, which is not a part of this edit
    dt_dev_init(&dev, FALSE);
    dt_dev_load_image(&dev, imgid);
    dt_dev_cleanup(&dev);
    if(!_initialized(imgid)) return DT_EDIT_FAILED;
  }

  _forget(t);
  dt_history_hash_read(imgid, &t->before_hash);
  t->tagged = dt_is_tag_attached(_changed_tag(), imgid);
  dt_history_snapshot_undo_create(imgid, &t->before, &t->before_end);

  // reading the history may write it back already
  dt_database_start_transaction(darktable.db);
  dt_dev_init(&dev, FALSE);
  _load(&dev, b->patch, imgid);
  dt_dev_pop_history_items_ext(&dev, dev.history_end);

  GList *changed = NULL;
  dt_edit_status_t status = _patch(&dev, b->patch, &changed);
  if(status == DT_EDIT_APPLIED && !changed) status = DT_EDIT_UNCHANGED;
  if(status == DT_EDIT_APPLIED && conflict) status = DT_EDIT_CONFLICT;
  const gboolean apply = status == DT_EDIT_APPLIED;
  if(apply)
  {
    for(GList *it = changed; it; it = it->next)
      dt_dev_add_history_item_ext(&dev, it->data, FALSE, TRUE);
    dt_dev_write_history_ext(&dev, imgid);
  }
  gboolean ok = _written(&dev, imgid, apply ? changed : NULL);
  // a crash after commit must not add the same delta a second time
  if(ok && apply && b->patch->relative)
  {
    g_free(t->result);
    t->result = _history_state(imgid, NULL);
    ok = *t->result && _write_journal(b);
  }
  if(ok) dt_database_release_transaction(darktable.db);
  else dt_database_rollback_transaction(darktable.db);
  // a full disk only shows when the transaction is committed
  ok = ok && _written(&dev, imgid, apply ? changed : NULL);
  if(ok && apply)
  {
    dt_history_snapshot_undo_create(imgid, &t->after, &t->after_end);
    dt_history_hash_read(imgid, &t->after_hash);
    t->saved = TRUE;
    dt_tag_attach(_changed_tag(), imgid, FALSE, FALSE);
    _refresh(imgid);
  }
  else
  {
    if(!ok && !_is_state(imgid, &t->before_hash))
    {
      dt_history_snapshot_restore(imgid, imgid, t->before, t->before_end);
      _write_hash(imgid, &t->before_hash);
    }
    if(apply)
    {
      dt_print(DT_DEBUG_ALWAYS, "[edit_batch] could not write the edit of image %d", imgid);
      status = DT_EDIT_FAILED;
    }
    dt_history_snapshot_clear(imgid, t->before);
    _forget(t);
  }
  g_list_free(changed);
  dt_dev_cleanup(&dev);
  return status;
}

static gboolean _in_editor(const dt_imgid_t imgid)
{
  return dt_view_get_current() == DT_VIEW_DARKROOM && dt_dev_is_current_image(darktable.develop, imgid);
}

static void _apply(_batch_t *b, _target_t *t, const gboolean opening)
{
  g_autofree gchar *file = _file(t->imgid);
  if(!file || g_strcmp0(file, t->file)) t->status = DT_EDIT_FAILED;
  else if(!opening && _in_editor(t->imgid)) t->status = DT_EDIT_OPEN;
  else if(!_initialized(t->imgid) && !_decode(t->imgid)) t->status = DT_EDIT_MISSING;
  else
  {
    dt_lock_image(t->imgid);
    g_autofree gchar *before = g_strdup(t->expected);
    t->status = _edit(b, t);
    if(t->status == DT_EDIT_APPLIED || t->status == DT_EDIT_UNCHANGED)
    {
      // later batches were submitted when this edit was already on its way
      gboolean pristine;
      g_autofree gchar *now = _history_state(t->imgid, &pristine);
      for(GList *it = g_list_next(g_list_find(_state.queue, b)); it; it = it->next)
      {
        _batch_t *next = it->data;
        _target_t *later = _pending(next, t->imgid);
        if(!later || g_strcmp0(later->expected, before)) continue;
        g_free(later->expected);
        later->expected = g_strdup(now);
        later->pristine = pristine;
        next->stale = TRUE;
      }
    }
    dt_unlock_image(t->imgid);
  }
  b->modified |= t->status == DT_EDIT_APPLIED;
}

/* queue */

static void _changed(void)
{
  DT_CONTROL_SIGNAL_RAISE(DT_SIGNAL_EDIT_BATCH_CHANGED);
}

// drop finished batches. The photos are listed again once, at the end
static void _settle(void)
{
  gboolean modified = FALSE;
  for(GList *it = _state.queue, *next; it; it = next)
  {
    next = it->next;
    _batch_t *b = it->data;
    if(_pending(b, NO_IMGID)) continue;
    modified |= b->modified;
    b->modified = FALSE;
    _remove_journal(b);
    _state.queue = g_list_delete_link(_state.queue, it);
    _unref(b);
  }
  if(modified)
    dt_collection_update_query(darktable.collection, DT_COLLECTION_CHANGE_RELOAD,
                               DT_COLLECTION_PROP_UNDEF, NULL);
}

static gboolean _decode_done(gpointer data)
{
  _state.decoded = _state.decoding;
  _state.decoded_ok = GPOINTER_TO_INT(data);
  _state.decoding = NO_IMGID;
  _schedule(0);
  return G_SOURCE_REMOVE;
}

static int32_t _decode_job(dt_job_t *job)
{
  g_idle_add(_decode_done, GINT_TO_POINTER(_decode(GPOINTER_TO_INT(dt_control_job_get_params(job)))));
  return 0;
}

static gboolean _tick(gpointer data)
{
  _state.tick = 0;
  if(_state.held || !_state.queue || dt_is_valid_imgid(_state.decoding)) return G_SOURCE_REMOVE;
  _batch_t *b = _state.queue->data;
  _target_t *t = _pending(b, NO_IMGID);
  if(t && b->stale) _write_journal(b);
  if(t && !_initialized(t->imgid) && _state.decoded != t->imgid)
  {
    // the first edit of a photo needs its raw data for the automatic
    // adjustments. Decode it without blocking the interface
    dt_job_t *job = dt_control_job_create(_decode_job, "decode image %d for a linked edit", t->imgid);
    if(job)
    {
      _state.decoding = t->imgid;
      dt_control_job_set_params(job, GINT_TO_POINTER(t->imgid), NULL);
      dt_control_add_job(DT_JOB_QUEUE_USER_FG, job);
      return G_SOURCE_REMOVE;
    }
  }
  if(t)
  {
    if(_state.decoded == t->imgid && !_state.decoded_ok) t->status = DT_EDIT_MISSING;
    else
    {
      // a thumbnail being rendered holds the photo for as long as it decodes
      dt_pthread_mutex_t *lock = &darktable.db_image[t->imgid & (DT_IMAGE_DBLOCKS - 1)];
      if(dt_pthread_mutex_trylock(lock))
      {
        _schedule(20);
        return G_SOURCE_REMOVE;
      }
      _apply(b, t, FALSE);
      dt_pthread_mutex_unlock(lock);
    }
    _state.decoded = NO_IMGID;
  }
  _settle();
  if(_state.queue) _schedule(0);
  _changed();
  return G_SOURCE_REMOVE;
}

static void _schedule(const guint delay)
{
  if(_state.tick) return;
  _state.tick = delay ? g_timeout_add(delay, _tick, NULL)
                      : g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, _tick, NULL, NULL);
}

static void _enqueue(_batch_t *b)
{
  if(g_list_find(_state.queue, b)) return;
  if(!_state.queue)
  {
    g_list_free_full(_state.recent, _unref);
    _state.recent = NULL;
  }
  _state.queue = g_list_append(_state.queue, _ref(b));
  if(!g_list_find(_state.recent, b)) _state.recent = g_list_append(_state.recent, _ref(b));
  _schedule(0);
}

/* undo */

static gboolean _swap(_target_t *t, const gboolean undo)
{
  if(_in_editor(t->imgid)) return FALSE;
  dt_lock_image(t->imgid);
  // never discard an edit made after this one
  const gboolean ok = _is_state(t->imgid, undo ? &t->after_hash : &t->before_hash);
  if(ok)
  {
    dt_history_snapshot_restore(t->imgid, t->imgid, undo ? t->before : t->after,
                                undo ? t->before_end : t->after_end);
    // restoring only keeps the current hash, and the others tell whether a
    // photo was edited at all
    _write_hash(t->imgid, undo ? &t->before_hash : &t->after_hash);
    if(!undo || t->tagged) dt_tag_attach(_changed_tag(), t->imgid, FALSE, FALSE);
    _refresh(t->imgid);
  }
  dt_unlock_image(t->imgid);
  return ok;
}

static void _undo(gpointer user_data, const dt_undo_type_t type, dt_undo_data_t data,
                  const dt_undo_action_t action, GList **imgs)
{
  _batch_t *b = data;
  const gboolean undo = action == DT_ACTION_UNDO;
  gboolean waiting = FALSE;
  for(guint i = 0; i < b->targets->len; i++)
  {
    _target_t *t = g_ptr_array_index(b->targets, i);
    if(undo && t->status == DT_EDIT_PENDING)
    {
      t->status = DT_EDIT_CANCELED;
      t->undone = TRUE;
    }
    else if(!undo && t->undone)
    {
      t->status = DT_EDIT_PENDING;
      t->undone = FALSE;
      waiting = TRUE;
    }
    else if(t->saved && t->status == (undo ? DT_EDIT_APPLIED : DT_EDIT_REVERTED))
    {
      if(!_swap(t, undo)) t->status = b->patch->relative ? DT_EDIT_UNCERTAIN : DT_EDIT_CONFLICT;
      else
      {
        t->status = undo ? DT_EDIT_REVERTED : DT_EDIT_APPLIED;
        *imgs = g_list_prepend(*imgs, GINT_TO_POINTER(t->imgid));
      }
    }
  }
  if(waiting)
  {
    _write_journal(b);
    _enqueue(b);
  }
  _settle();
  _changed();
}

/* interface */

gboolean dt_edit_batch_submit(dt_edit_patch_t *patch, GList *targets, const gboolean join_undo)
{
  _batch_t *b = _new_batch(patch);
  sqlite3_stmt *stmt;
  DT_DEBUG_SQLITE3_PREPARE_V2(dt_database_get(darktable.db),
                              "SELECT filename, lower(hex(current_hash)),"
                              " current_hash IS NULL OR current_hash = basic_hash OR current_hash = auto_hash"
                              " FROM main.images LEFT JOIN main.history_hash ON imgid = id WHERE id = ?1",
                              -1, &stmt, NULL);
  for(GList *it = targets; it && patch->changes; it = it->next)
  {
    const dt_imgid_t id = GPOINTER_TO_INT(it->data);
    if(id == patch->source || _pending(b, id)) continue;
    _target_t *t = g_new0(_target_t, 1);
    t->imgid = id;
    DT_DEBUG_SQLITE3_BIND_INT(stmt, 1, id);
    if(sqlite3_step(stmt) == SQLITE_ROW)
    {
      t->file = g_strdup((const char *)sqlite3_column_text(stmt, 0));
      t->expected = g_strdup((const char *)sqlite3_column_text(stmt, 1));
      t->pristine = sqlite3_column_int(stmt, 2);
    }
    sqlite3_reset(stmt);
    g_ptr_array_add(b->targets, t);
  }
  sqlite3_finalize(stmt);
  g_list_free(targets);
  _ref(b);
  const gboolean any = b->targets->len > 0;
  if(any)
  {
    _write_journal(b);
    _enqueue(b);
    dt_undo_record_with_last(darktable.undo, NULL, DT_UNDO_LT_HISTORY,
                             join_undo ? DT_UNDO_HISTORY : DT_UNDO_NONE, _ref(b), _undo, _unref);
    _changed();
  }
  _unref(b);
  return any;
}

gboolean dt_edit_batch_can_export(const GList *images)
{
  for(const GList *it = images; it; it = it->next)
  {
    const dt_imgid_t id = GPOINTER_TO_INT(it->data);
    for(GList *l = _state.interrupted; l; l = l->next)
      if(_pending(l->data, id))
      {
        dt_control_log(_("finish or dismiss the interrupted linked edit before exporting"));
        return FALSE;
      }
    for(GList *l = _state.queue; l; l = l->next)
      if(_pending(l->data, id)) goto busy;
  }
  if(!_state.held) return TRUE;
busy:
  dt_control_log(_("linked edit in progress, export again when it finishes"));
  return FALSE;
}

void dt_edit_batch_hold(const gboolean hold)
{
  if(_state.held == hold) return;
  _state.held = hold;
  if(!hold && _state.queue) _schedule(0);
}

void dt_edit_batch_finish(const dt_imgid_t imgid)
{
  if(!dt_is_valid_imgid(imgid)) return;
  gboolean any = FALSE;
  for(GList *it = _state.queue; it; it = it->next)
  {
    _target_t *t = _pending(it->data, imgid);
    if(!t) continue;
    _apply(it->data, t, TRUE);
    any = TRUE;
  }
  if(!any) return;
  _settle();
  _changed();
}

void dt_edit_batch_cancel(void)
{
  if(!_state.queue)
  {
    g_list_free_full(_state.recent, _unref);
    _state.recent = NULL;
  }
  for(GList *it = _state.queue; it; it = it->next)
    for(_target_t *t; (t = _pending(it->data, NO_IMGID));) t->status = DT_EDIT_CANCELED;
  _settle();
  _changed();
}

static gboolean _retryable(const dt_edit_status_t status)
{
  return status == DT_EDIT_CONFLICT || status == DT_EDIT_OPEN || status == DT_EDIT_MISSING
      || status == DT_EDIT_FAILED;
}

void dt_edit_batch_retry(void)
{
  // _enqueue() clears the list of recent batches when the queue is empty
  GList *batches = g_list_copy_deep(_state.recent, (GCopyFunc)_ref, NULL);
  for(GList *it = batches; it; it = it->next)
  {
    _batch_t *b = it->data;
    gboolean any = FALSE;
    for(guint i = 0; i < b->targets->len; i++)
    {
      _target_t *t = g_ptr_array_index(b->targets, i);
      if(!_retryable(t->status)) continue;
      // asking again accepts the edits made in the meantime
      _expect(t);
      t->status = DT_EDIT_PENDING;
      any = TRUE;
    }
    if(!any) continue;
    _write_journal(b);
    _enqueue(b);
  }
  g_list_free_full(batches, _unref);
  _changed();
}

void dt_edit_batch_progress(dt_edit_progress_t *progress)
{
  *progress = (dt_edit_progress_t){ .running = _state.queue != NULL };
  for(GList *it = _state.recent; it; it = it->next)
  {
    const _batch_t *b = it->data;
    for(guint i = 0; i < b->targets->len; i++)
    {
      const dt_edit_status_t status = ((_target_t *)g_ptr_array_index(b->targets, i))->status;
      if(status == DT_EDIT_CANCELED || status == DT_EDIT_REVERTED) continue;
      progress->total++;
      progress->done += status != DT_EDIT_PENDING;
      progress->issues += status >= DT_EDIT_SKIPPED_INPUT;
      progress->retry += _retryable(status);
    }
  }
}

static const char *_reason(const dt_edit_status_t status)
{
  switch(status)
  {
    case DT_EDIT_SKIPPED_INPUT: return _("not available for this file type");
    case DT_EDIT_SKIPPED_CAMERA: return _("different camera or lens");
    case DT_EDIT_SKIPPED_LAYER: return _("missing or ambiguous layer");
    case DT_EDIT_UNCERTAIN: return _("edited since the adjustment, check history before applying again");
    case DT_EDIT_CONFLICT: return _("edited in the meantime");
    case DT_EDIT_OPEN: return _("open in the editor");
    case DT_EDIT_MISSING: return _("original unavailable");
    case DT_EDIT_FAILED: return _("could not be saved");
    default: return NULL;
  }
}

void dt_edit_batch_issues(void (*visit)(dt_imgid_t imgid, const char *reason, gpointer data), gpointer data)
{
  for(GList *it = _state.recent; it; it = it->next)
  {
    const _batch_t *b = it->data;
    for(guint i = 0; i < b->targets->len; i++)
    {
      const _target_t *t = g_ptr_array_index(b->targets, i);
      const char *reason = _reason(t->status);
      if(reason) visit(t->imgid, reason, data);
    }
  }
}

int dt_edit_batch_interrupted(void)
{
  if(!_state.scanned)
  {
    _state.scanned = TRUE;
    char path[PATH_MAX] = { 0 };
    GDir *dir = dt_assets_dir("batches", path, sizeof(path)) ? g_dir_open(path, 0, NULL) : NULL;
    GList *names = NULL;
    for(const gchar *name; dir && (name = g_dir_read_name(dir));)
      if(g_str_has_suffix(name, ".json")) names = g_list_prepend(names, g_strdup(name));
    if(dir) g_dir_close(dir);
    names = g_list_sort(names, (GCompareFunc)strcmp);
    for(GList *it = names; it; it = it->next)
    {
      g_autofree gchar *file = g_build_filename(path, it->data, NULL);
      _batch_t *b = _read_journal(file);
      if(b && b->targets->len) _state.interrupted = g_list_append(_state.interrupted, b);
      else if(b)
      {
        _remove_journal(b);
        _unref(b);
      }
    }
    g_list_free_full(names, g_free);
  }
  GHashTable *photos = g_hash_table_new(NULL, NULL);
  for(GList *it = _state.interrupted; it; it = it->next)
  {
    const _batch_t *b = it->data;
    for(guint i = 0; i < b->targets->len; i++)
      g_hash_table_add(photos, GINT_TO_POINTER(((_target_t *)g_ptr_array_index(b->targets, i))->imgid));
  }
  const int count = g_hash_table_size(photos);
  g_hash_table_destroy(photos);
  return count;
}

void dt_edit_batch_recover(const gboolean finish)
{
  GList *batches = _state.interrupted;
  _state.interrupted = NULL;
  for(GList *it = batches; it; it = it->next)
  {
    _batch_t *b = it->data;
    if(!finish || !_pending(b, NO_IMGID)) _remove_journal(b);
    else
    {
      _enqueue(b);
      dt_undo_record(darktable.undo, NULL, DT_UNDO_LT_HISTORY, _ref(b), _undo, _unref);
    }
  }
  g_list_free_full(batches, _unref);
  _changed();
}

void dt_edit_batch_cleanup(void)
{
  if(_state.tick) g_source_remove(_state.tick);
  for(GList *it = _state.queue; it; it = it->next)
  {
    _batch_t *b = it->data;
    for(guint i = 0; i < b->targets->len; i++)
    {
      _target_t *t = g_ptr_array_index(b->targets, i);
      // do not delay quitting to decode photos: the journal keeps them
      if(t->status == DT_EDIT_PENDING && _initialized(t->imgid)) _apply(b, t, FALSE);
    }
    if(_pending(b, NO_IMGID)) _write_journal(b);
    else _remove_journal(b);
  }
  g_list_free_full(_state.queue, _unref);
  g_list_free_full(_state.recent, _unref);
  g_list_free_full(_state.interrupted, _unref);
  memset(&_state, 0, sizeof(_state));
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
