/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <curl/curl.h>
#include <glib.h>
#include <string.h>

static char public_key[65];

static CURLcode _fixture(CURL *curl)
{
  char *url = NULL;
  g_assert_cmpint(curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &url), ==, CURLE_OK);
  const char *prefix = "https://github.com/CaillouMalade/Develop/releases/";
  g_assert_true(g_str_has_prefix(url, prefix));
  const char *path = url + strlen(prefix);
  g_assert_true(!strcmp(path, "latest/download/latest.json")
                || !strcmp(path, "latest/download/latest.json.sig")
                || !strcmp(path, "download/v0.2.0/Develop-0.2.0-windows-x64.zip"));
  g_autofree char *local = g_canonicalize_filename(strrchr(url, '/') + 1, NULL);
  g_autofree char *uri = g_filename_to_uri(local, NULL, NULL);
  g_assert_cmpint(curl_easy_setopt(curl, CURLOPT_URL, uri), ==, CURLE_OK);
  return curl_easy_perform(curl);
}

#define DEVELOP_UPDATE_VERSION "0.1.0"
#define DEVELOP_UPDATE_PUBLIC_KEY_HEX public_key
#define curl_easy_perform _fixture
#undef curl_easy_getinfo
#define curl_easy_getinfo(handle, info, status) (*(status) = 200)
#include "../common/update.c"

static void _sign(const char *json)
{
  guint8 key[32], sig[64];
  size_t len = sizeof(key), n = sizeof(sig);
  EVP_PKEY *pair = EVP_PKEY_Q_keygen(NULL, NULL, "ED25519");
  EVP_MD_CTX *ctx = EVP_MD_CTX_new();
  g_assert_true(pair && ctx && EVP_PKEY_get_raw_public_key(pair, key, &len) == 1);
  for(int i = 0; i < 32; i++) g_snprintf(public_key + 2*i, 3, "%02x", key[i]);
  g_assert_cmpint(EVP_DigestSignInit(ctx, NULL, NULL, NULL, pair), ==, 1);
  g_assert_cmpint(EVP_DigestSign(ctx, sig, &n, (guint8 *)json, strlen(json)), ==, 1);
  EVP_MD_CTX_free(ctx);
  EVP_PKEY_free(pair);
  g_assert_true(g_file_set_contents("latest.json.sig", (char *)sig, n, NULL));
  g_assert_true(g_file_set_contents("latest.json", json, -1, NULL));
}

int main(int argc, char **argv)
{
  if(argc == 1) return !g_file_set_contents("restored", "ok", -1, NULL);
  g_assert_cmpint(argc, ==, 2);
  dt_update_t u = { 0 };
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  if(strlen(argv[1]) == 64)
  {
    g_strlcpy(public_key, argv[1], sizeof(public_key));
    g_assert_true(dt_update_check(&u, cancel));
    g_assert_true(dt_update_stage(&u, cancel));
    g_assert_cmpint(u.progress, ==, 100);
    dt_update_discard(&u);
    return 0;
  }
  g_autofree char *json = NULL;
  g_assert_true(g_file_get_contents("manifest", &json, NULL, NULL));
  g_assert_true(_newer("1.10.0", "1.9.99"));
  const char *bad[] = { "1.9.99", "1.8.0", "01.10.0", "2.0.0-rc1", "2.0.0\n",
                        "v2.0.0", "2.0", "2.0.0.1", "2.+1.0", "1000000000.0.0" };
  for(int i = 0; i < G_N_ELEMENTS(bad); i++) g_assert_false(_newer(bad[i], "1.9.99"));
  _sign(json);
  if(!strcmp(argv[1], "invalid"))
  {
    g_assert_false(dt_update_check(&u, cancel));
    return 0;
  }
  g_assert_true(dt_update_check(&u, cancel));
  g_autofree char *changed = g_strconcat(json, "\n", NULL);
  g_assert_true(g_file_set_contents("latest.json", changed, -1, NULL));
  g_assert_false(dt_update_check(&u, cancel));
  g_assert_true(g_file_set_contents("latest.json", json, -1, NULL));
  public_key[0] = public_key[0] == '0' ? '1' : '0';
  g_assert_false(dt_update_check(&u, cancel));
  g_assert_true(g_file_set_contents("latest.json.sig", "short", -1, NULL));
  g_assert_false(dt_update_check(&u, cancel));
  if(!strcmp(argv[1], "cancel")) g_cancellable_cancel(cancel);
  if(!strcmp(argv[1], "stage") || !strcmp(argv[1], "apply"))
  {
    g_assert_true(dt_update_stage(&u, cancel));
    g_assert_cmpint(u.progress, ==, 100);
    if(!strcmp(argv[1], "apply")) dt_update_apply(&u);
  }
  else g_assert_false(dt_update_stage(&u, cancel));
  if(strcmp(argv[1], "apply")) dt_update_discard(&u);
  return 0;
}
