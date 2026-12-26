// SPDX-License-Identifier: GPL-3.0-or-later

// test_enhance loads this through DT_ORT_LIBRARY to fail a tile after inference
#include <gmodule.h>
#include <onnxruntime_c_api.h>

static const OrtApi *_runtime;
static OrtApi _api;
static int _calls, _tile;
static gboolean _repeat;

G_MODULE_EXPORT int dt_test_fail_tile(const int tile, const gboolean repeat)
{
  const int calls = _calls;
  _calls = 0;
  _tile = tile;
  _repeat = repeat;
  return calls;
}

static OrtStatus *ORT_API_CALL _run(OrtSession *session, const OrtRunOptions *options,
                                    const char *const *names, const OrtValue *const *inputs,
                                    size_t count, const char *const *outputs, size_t n, OrtValue **values)
{
  OrtStatus *status = _runtime->Run(session, options, names, inputs, count, outputs, n, values);
  if(status) return status;
  _calls++;
  if(_tile && (_calls == _tile || (_repeat && _calls > _tile)))
    return _runtime->CreateStatus(ORT_EP_FAIL, "injected denoise inference failure");
  return NULL;
}

static const OrtApi *ORT_API_CALL _get_api(uint32_t version)
{
  return version == ORT_API_VERSION ? &_api : NULL;
}

G_MODULE_EXPORT const OrtApiBase *ORT_API_CALL OrtGetApiBase(void)
{
  static OrtApiBase base;
  if(!_runtime)
  {
    GModule *module = g_module_open(DT_TEST_RUNTIME, G_MODULE_BIND_LAZY | G_MODULE_BIND_LOCAL);
    const OrtApiBase *(ORT_API_CALL *get_base)(void) = NULL;
    if(!module || !g_module_symbol(module, "OrtGetApiBase", (gpointer *)&get_base))
      g_error("cannot load test runtime: %s", g_module_error());
    base = *get_base();
    _runtime = base.GetApi(ORT_API_VERSION);
    if(!_runtime) g_error("incompatible test runtime");
    _api = *_runtime;
    _api.Run = _run;
    base.GetApi = _get_api;
  }
  return &base;
}

// clang-format off
// modelines: These editor modelines have been set for all relevant files by tools/update_modelines.py
// vim: shiftwidth=2 expandtab tabstop=2 cindent
// kate: tab-indents: off; indent-width 2; replace-tabs on; indent-mode cstyle; remove-trailing-spaces modified;
// clang-format on
