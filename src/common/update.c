/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common/update.h"
#include "whereami.h"
#include <curl/curl.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifdef _WIN32
#include <archive.h>
#include <archive_entry.h>
#include <windows.h>
#include <shobjidl.h>
#include <io.h>
#else
#include "osx/update_security.h"
#include <mach-o/loader.h>
#include <sys/xattr.h>
#include <stdlib.h>
#include <time.h>
#endif

#define RELEASES "https://github.com/CaillouMalade/Develop/releases/"
#define MAX_PACKAGE (G_GINT64_CONSTANT(4) << 30)

static gboolean _version(const char *s, guint64 parts[3])
{
  if(!s) return FALSE;
  for(int i = 0; i < 3; i++)
  {
    const char *start = s;
    while(g_ascii_isdigit(*s)) s++;
    if(s == start || s - start > 9 || (s - start > 1 && *start == '0')) return FALSE;
    parts[i] = g_ascii_strtoull(start, NULL, 10);
    if(i < 2 && *s++ != '.') return FALSE;
  }
  return !*s;
}

static gboolean _newer(const char *version, const char *current)
{
  guint64 a[3], b[3];
  if(!_version(version, a) || !_version(current, b)) return FALSE;
  for(int i = 0; i < 3; i++)
    if(a[i] != b[i]) return a[i] > b[i];
  return FALSE;
}

static gboolean _verify(const guint8 *bytes, gsize length, const guint8 *sig, gsize siglen,
                        const char *hex)
{
  guint8 key[32];
  if(siglen != 64 || strlen(hex) != 64) return FALSE;
  for(int i = 0; i < 32; i++)
  {
    const int hi = g_ascii_xdigit_value(hex[2*i]);
    const int lo = g_ascii_xdigit_value(hex[2*i+1]);
    if(hi < 0 || lo < 0) return FALSE;
    key[i] = hi * 16 + lo;
  }
  EVP_PKEY *public_key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, key, sizeof(key));
  EVP_MD_CTX *ctx = EVP_MD_CTX_new();
  const gboolean valid = public_key && ctx
    && EVP_DigestVerifyInit(ctx, NULL, NULL, NULL, public_key) == 1
    && EVP_DigestVerify(ctx, sig, siglen, bytes, length) == 1;
  EVP_MD_CTX_free(ctx);
  EVP_PKEY_free(public_key);
  return valid;
}

static JsonObject *_object(JsonObject *parent, const char *key, guint count)
{
  JsonNode *node = json_object_get_member(parent, key);
  if(!node || !JSON_NODE_HOLDS_OBJECT(node)) return NULL;
  JsonObject *object = json_node_get_object(node);
  return json_object_get_size(object) == count ? object : NULL;
}

static gint64 _number(JsonObject *object, const char *key)
{
  JsonNode *node = json_object_get_member(object, key);
  return node && json_node_get_value_type(node) == G_TYPE_INT64 ? json_node_get_int(node) : -1;
}

static gboolean _manifest(dt_update_t *u, const guint8 *bytes, gsize length, const char *current)
{
  // schema 1 has eleven members and no escaped strings or colons in values
  guint members = 0;
  for(gsize i = 0; i < length; i++)
  {
    if(!bytes[i] || bytes[i] == '\\') return FALSE;
    if(bytes[i] == ':') members++;
  }
  g_autoptr(JsonParser) parser = json_parser_new();
  json_parser_set_strict(parser, TRUE);
  if(members != 11 || !json_parser_load_from_data(parser, (const char *)bytes, length, NULL))
    return FALSE;
  JsonNode *node = json_parser_get_root(parser);
  if(!node || !JSON_NODE_HOLDS_OBJECT(node)) return FALSE;
  JsonObject *root = json_node_get_object(node);
  if(json_object_get_size(root) != 3 || _number(root, "schema") != 1) return FALSE;
  const char *version = json_object_get_string_member_with_default(root, "version", NULL);
  JsonObject *assets = _object(root, "assets", 2);
  if(!assets || !_newer(version, current)) return FALSE;
  const char *platform[] = { "windows-x64", "macos-arm64" };
  for(int i = 0; i < 2; i++)
  {
    JsonObject *file = _object(assets, platform[i], 3);
    if(!file) return FALSE;
    const char *name = json_object_get_string_member_with_default(file, "name", NULL);
    const char *hash = json_object_get_string_member_with_default(file, "sha256", NULL);
    const gint64 size = _number(file, "size");
    g_autofree char *expected = g_strdup_printf("Develop-%s-%s.%s", version, platform[i], i ? "dmg" : "zip");
    if(g_strcmp0(name, expected) || size <= 0 || size > MAX_PACKAGE
       || !hash || strlen(hash) != 64 || strspn(hash, "0123456789abcdef") != 64)
      return FALSE;
#ifdef _WIN32
    if(i == 0)
#else
    if(i == 1)
#endif
    {
      g_strlcpy(u->version, version, sizeof(u->version));
      g_strlcpy(u->name, name, sizeof(u->name));
      g_strlcpy(u->sha256, hash, sizeof(u->sha256));
      u->size = size;
    }
  }
  return TRUE;
}

typedef struct transfer_t
{
  GCancellable *cancel;
  guint8 *buffer;
  FILE *file;
  GChecksum *hash;
  gint *progress;
  gint64 limit, received;
} transfer_t;

static size_t _write_bytes(char *data, size_t size, size_t count, void *user)
{
  transfer_t *t = user;
  const size_t n = size * count;
  if(n > (guint64)(t->limit - t->received) || g_cancellable_is_cancelled(t->cancel)) return 0;
  if(t->file)
  {
    if(fwrite(data, 1, n, t->file) != n) return 0;
    g_checksum_update(t->hash, (guchar *)data, n);
  }
  else memcpy(t->buffer + t->received, data, n);
  t->received += n;
  if(t->progress) g_atomic_int_set(t->progress, (gint)(100 * t->received / t->limit));
  return n;
}

static int _cancel(void *user, curl_off_t total, curl_off_t now, curl_off_t up, curl_off_t sent)
{
  return g_cancellable_is_cancelled(user);
}

static gboolean _fetch(const char *url, transfer_t *t)
{
  CURL *curl = curl_easy_init();
  if(!curl) return FALSE;
  long status = 0;
#define SET(option, value) if(curl_easy_setopt(curl, option, value) != CURLE_OK) goto done
  SET(CURLOPT_URL, url);
  SET(CURLOPT_USERAGENT, "Develop-Updater");
  SET(CURLOPT_NOSIGNAL, 1L);
  SET(CURLOPT_CONNECTTIMEOUT, 8L);
  SET(CURLOPT_TIMEOUT, t->file ? 1800L : 15L);
  SET(CURLOPT_LOW_SPEED_LIMIT, 128L);
  SET(CURLOPT_LOW_SPEED_TIME, 30L);
  SET(CURLOPT_FOLLOWLOCATION, 1L);
  SET(CURLOPT_MAXREDIRS, 5L);
#if LIBCURL_VERSION_NUM >= 0x075500
  SET(CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
  SET(CURLOPT_REDIR_PROTOCOLS, (long)CURLPROTO_HTTPS);
#endif
  SET(CURLOPT_FAILONERROR, 1L);
  SET(CURLOPT_XFERINFOFUNCTION, _cancel);
  SET(CURLOPT_XFERINFODATA, t->cancel);
  SET(CURLOPT_NOPROGRESS, 0L);
  SET(CURLOPT_WRITEFUNCTION, _write_bytes);
  SET(CURLOPT_WRITEDATA, t);
  if(curl_easy_perform(curl) == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
#undef SET
done:
  curl_easy_cleanup(curl);
  return status == 200 && !g_cancellable_is_cancelled(t->cancel);
}

gboolean dt_update_check(dt_update_t *u, GCancellable *cancel)
{
  guint8 bytes[16384], sig[64];
  transfer_t json = { .cancel = cancel, .buffer = bytes, .limit = sizeof(bytes) };
  transfer_t signature = { .cancel = cancel, .buffer = sig, .limit = sizeof(sig) };
  return _fetch(RELEASES "latest/download/latest.json", &json)
      && _fetch(RELEASES "latest/download/latest.json.sig", &signature)
      && _verify(bytes, json.received, sig, signature.received, DEVELOP_UPDATE_PUBLIC_KEY_HEX)
      && _manifest(u, bytes, json.received, DEVELOP_UPDATE_VERSION);
}

static gboolean _regular(const char *root, const char *relative)
{
  g_autofree char *path = g_build_filename(root, relative, NULL);
  return g_file_test(path, G_FILE_TEST_IS_REGULAR) && !g_file_test(path, G_FILE_TEST_IS_SYMLINK);
}

#ifdef _WIN32
static gboolean _directory(const char *path)
{
  g_autofree gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
  if(!wide) return FALSE;
  const DWORD attr = GetFileAttributesW((const wchar_t *)wide);
  return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)
         && !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
}

static gboolean _component(const char *name)
{
  const gsize n = strlen(name);
  if(!n || name[n-1] == '.' || name[n-1] == ' ' || strpbrk(name, "\\:*?\"<>|")) return FALSE;
  for(const char *p = name; *p; p++)
    if((guchar)*p < 32 || (guchar)*p > 126) return FALSE;
  g_autofree char *base = g_ascii_strup(name, strcspn(name, ". "));
  return strcmp(base, "CON") && strcmp(base, "PRN") && strcmp(base, "AUX")
    && strcmp(base, "NUL") && strcmp(base, "CONIN$") && strcmp(base, "CONOUT$")
    && !(strlen(base) == 4 && (g_str_has_prefix(base, "COM") || g_str_has_prefix(base, "LPT"))
         && g_ascii_isdigit(base[3]));
}

static gboolean _extract(struct archive *zip, const char *stage, GCancellable *cancel)
{
  struct archive_entry *entry;
  gint64 remaining = G_GINT64_CONSTANT(12) << 30;
  int result, entries = 0;
  char buffer[65536];
  while((result = archive_read_next_header(zip, &entry)) == ARCHIVE_OK)
  {
    const char *name = archive_entry_pathname_utf8(entry);
    if(!name || !g_str_has_prefix(name, "Develop/") || strlen(name) > 512 || ++entries > 100000
       || archive_entry_filetype(entry) != AE_IFREG || archive_entry_symlink(entry)
       || archive_entry_hardlink(entry) || archive_entry_is_encrypted(entry)
       || archive_entry_size(entry) < 0 || archive_entry_size(entry) > remaining)
      return FALSE;
    g_auto(GStrv) parts = g_strsplit(name, "/", -1);
    g_autofree char *path = g_strdup(stage);
    for(int i = 0; parts[i]; i++)
    {
      if(!_component(parts[i])) return FALSE;
      char *next = g_build_filename(path, parts[i], NULL);
      g_free(path);
      path = next;
      if(parts[i+1] && g_mkdir(path, 0700) && !_directory(path)) return FALSE;
    }
    FILE *out = g_fopen(path, "wbx");
    if(!out) return FALSE;
    gint64 written = 0;
    la_ssize_t n;
    while((n = archive_read_data(zip, buffer, sizeof(buffer))) > 0)
    {
      if(g_cancellable_is_cancelled(cancel) || n > remaining || fwrite(buffer, 1, n, out) != (size_t)n)
        break;
      written += n;
      remaining -= n;
    }
    if(fclose(out) || n != 0 || written != archive_entry_size(entry)) return FALSE;
  }
  return result == ARCHIVE_EOF;
}

static gboolean _x64(const char *root, const char *name)
{
  g_autofree char *path = g_build_filename(root, "bin", name, NULL);
  FILE *file = g_fopen(path, "rb");
  if(!file) return FALSE;
  IMAGE_DOS_HEADER dos;
  IMAGE_NT_HEADERS64 nt;
  const gboolean ok = fread(&dos, sizeof(dos), 1, file) == 1 && dos.e_magic == IMAGE_DOS_SIGNATURE
    && dos.e_lfanew > 0 && !fseek(file, dos.e_lfanew, SEEK_SET)
    && fread(&nt, sizeof(nt), 1, file) == 1 && nt.Signature == IMAGE_NT_SIGNATURE
    && nt.FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 && !(nt.FileHeader.Characteristics & IMAGE_FILE_DLL)
    && nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC;
  fclose(file);
  return ok;
}

static gboolean _layout(const char *root)
{
  return _directory(root) && _regular(root, "bin/libdarktable.dll")
    && _regular(root, "bin/develop-update.exe") && _regular(root, "share/darktable/darktablerc");
}

gboolean dt_update_windows_trust(const dt_update_t *u)
{
  g_autofree char *exe = g_build_filename(u->stage, "Develop", "bin",
                                         u->installed ? "darktable.exe" : "Develop.exe", NULL);
  g_autofree char *url = g_strdup_printf(RELEASES "download/v%s/%s", u->version, u->name);
  g_autofree gunichar2 *local = g_utf8_to_utf16(exe, -1, NULL, NULL, NULL);
  g_autofree gunichar2 *origin = g_utf8_to_utf16(url, -1, NULL, NULL, NULL);
  if(!local || !origin || FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return FALSE;
  IAttachmentExecute *attachment = NULL;
  gboolean ok = FALSE;
  if(SUCCEEDED(CoCreateInstance(&CLSID_AttachmentServices, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IAttachmentExecute, (void **)&attachment)))
  {
    ok = SUCCEEDED(attachment->lpVtbl->SetLocalPath(attachment, (LPCWSTR)local))
      && SUCCEEDED(attachment->lpVtbl->SetSource(attachment, (LPCWSTR)origin))
      && attachment->lpVtbl->Save(attachment) == S_OK;
    attachment->lpVtbl->Release(attachment);
  }
  CoUninitialize();
  return ok;
}

static gboolean _prepare(dt_update_t *u, FILE *file, const char *package, GCancellable *cancel)
{
  struct archive *zip = archive_read_new();
  if(!zip) return FALSE;
  const gboolean ok = archive_read_support_format_zip_seekable(zip) == ARCHIVE_OK
    && archive_read_open_fd(zip, fileno(file), 65536) == ARCHIVE_OK
    && _extract(zip, u->stage, cancel);
  archive_read_free(zip);
  g_autofree char *next = g_build_filename(u->stage, "Develop", NULL);
  if(!ok || !_layout(next) || !_x64(next, "Develop.exe") || !_x64(next, "develop-update.exe"))
    return FALSE;
  if(u->installed)
  {
    g_autofree char *from = g_build_filename(next, "bin", "Develop.exe", NULL);
    g_autofree char *to = g_build_filename(next, "bin", "darktable.exe", NULL);
    if(g_file_test(to, G_FILE_TEST_EXISTS) || g_rename(from, to)) return FALSE;
  }
  g_autofree char *helper = g_build_filename(u->root, "bin", "develop-update.exe", NULL);
  g_autofree char *copy = g_build_filename(u->stage, "apply.exe", NULL);
  g_autoptr(GFile) source = g_file_new_for_path(helper);
  g_autoptr(GFile) dest = g_file_new_for_path(copy);
  return g_file_copy(source, dest, G_FILE_COPY_NONE, cancel, NULL, NULL, NULL);
}
#else
static gboolean _run(char **argv)
{
  int status;
  return g_spawn_sync("/", argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, NULL, NULL, &status, NULL) && status == 0;
}

static gboolean _bundle_tree(const char *root, const char *path)
{
  g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
  if(!dir) return FALSE;
  const char *name;
  while((name = g_dir_read_name(dir)))
  {
    g_autofree char *child = g_build_filename(path, name, NULL);
    struct stat st;
    if(lstat(child, &st)) return FALSE;
    if(S_ISLNK(st.st_mode))
    {
      g_autofree char *link = g_file_read_link(child, NULL);
      g_autofree char *target = realpath(child, NULL);
      if(!link || g_path_is_absolute(link) || !target || !g_str_has_prefix(target, root)
         || target[strlen(root)] != '/') return FALSE;
    }
    else if(S_ISDIR(st.st_mode))
    {
      if(!_bundle_tree(root, child)) return FALSE;
    }
    else if(!S_ISREG(st.st_mode)) return FALSE;
  }
  return TRUE;
}

static gboolean _prepare(dt_update_t *u, FILE *file, const char *package, GCancellable *cancel)
{
  g_autofree char *mount = g_build_filename(u->stage, "volume", NULL);
  g_autofree char *app = g_build_filename(mount, "Develop.app", NULL);
  g_autofree char *next = g_build_filename(u->stage, "Develop.app", NULL);
  if(!_run((char *[]){ "/usr/bin/hdiutil", "attach", "-readonly", "-nobrowse", "-noautoopen",
                       "-mountpoint", mount, (char *)package, NULL })) return FALSE;
  g_autofree char *resolved = realpath(app, NULL);
  const gboolean ok = resolved && !strcmp(resolved, app) && _regular(app, "Contents/MacOS/darktable")
    && _bundle_tree(app, app) && !g_cancellable_is_cancelled(cancel)
    && _run((char *[]){ "/usr/bin/ditto", app, next, NULL });
  if(!_run((char *[]){ "/usr/bin/hdiutil", "detach", mount, NULL }) || !ok) return FALSE;
  g_autofree char *exe = g_build_filename(next, "Contents/MacOS/darktable", NULL);
  FILE *binary = g_fopen(exe, "rb");
  if(!binary) return FALSE;
  struct mach_header_64 header;
  const gboolean arm64 = fread(&header, sizeof(header), 1, binary) == 1
    && header.magic == MH_MAGIC_64 && header.cputype == CPU_TYPE_ARM64 && header.filetype == MH_EXECUTE;
  fclose(binary);
  if(!arm64 || access(exe, X_OK)) return FALSE;
  g_autofree char *quarantine = g_strdup_printf("0081;%lx;Develop;", (unsigned long)time(NULL));
  return !setxattr(next, "com.apple.quarantine", quarantine, strlen(quarantine), 0, 0)
    && _run((char *[]){ "/usr/bin/codesign", "--verify", "--deep", "--strict",
                        "-R=identifier \"com.cailloumalade.develop\"", next, NULL })
    && dt_mac_update_identity(next, u->version, u->cdhash);
}
#endif

static gboolean _location(dt_update_t *u)
{
  const int length = wai_getExecutablePath(NULL, 0, NULL);
  if(length <= 0) return FALSE;
  g_autofree char *exe = g_malloc0(length + 1);
  if(wai_getExecutablePath(exe, length, NULL) != length) return FALSE;
  g_autofree char *bin = g_path_get_dirname(exe);
  g_autofree char *prefix = g_path_get_dirname(bin);
#ifdef _WIN32
  g_autofree char *name = g_path_get_basename(exe);
  g_autofree char *dir = g_path_get_basename(bin);
  g_autofree char *folder = g_path_get_basename(prefix);
  u->installed = !g_ascii_strcasecmp(name, "darktable.exe");
  if((!u->installed && g_ascii_strcasecmp(name, "Develop.exe")) || g_ascii_strcasecmp(dir, "bin")
     || (g_ascii_strcasecmp(folder, "Develop") && g_ascii_strcasecmp(folder, "darktable"))
     || !_directory(bin) || !_layout(prefix) || g_path_skip_root(prefix) == NULL
     || !*g_path_skip_root(prefix) || g_str_has_prefix(prefix, "\\\\")) return FALSE;
  u->root = g_strdup(prefix);
#else
  if(!g_str_has_suffix(exe, "/Develop.app/Contents/MacOS/darktable")) return FALSE;
  u->root = g_path_get_dirname(prefix);
#endif
  g_autofree char *parent = g_path_get_dirname(u->root);
  u->stage = g_build_filename(parent, ".Develop-update-XXXXXX", NULL);
  if(g_mkdtemp(u->stage)) return TRUE;
  g_clear_pointer(&u->stage, g_free);
  return FALSE;
}

static void _discard_tree(const char *path)
{
#ifdef _WIN32
  const gboolean directory = _directory(path);
#else
  struct stat st;
  const gboolean directory = !lstat(path, &st) && S_ISDIR(st.st_mode);
#endif
  if(directory)
  {
    g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
    const char *name;
    while(dir && (name = g_dir_read_name(dir)))
    {
      g_autofree char *child = g_build_filename(path, name, NULL);
      _discard_tree(child);
    }
    g_clear_pointer(&dir, g_dir_close);
    g_rmdir(path);
  }
  else g_unlink(path);
}

void dt_update_discard(dt_update_t *u)
{
  if(u->stage)
  {
#ifdef _WIN32
    g_autofree char *next = g_build_filename(u->stage, "Develop", NULL);
    g_autofree char *copy = g_build_filename(u->stage, "apply.exe", NULL);
    g_unlink(copy);
#else
    g_autofree char *next = g_build_filename(u->stage, "Develop.app", NULL);
#endif
    _discard_tree(next);
    g_rmdir(u->stage);
    g_clear_pointer(&u->stage, g_free);
  }
  g_clear_pointer(&u->root, g_free);
}

gboolean dt_update_stage(dt_update_t *u, GCancellable *cancel)
{
  if(g_cancellable_is_cancelled(cancel) || !_location(u)) return FALSE;
  g_autofree char *path = g_build_filename(u->stage, u->name, NULL);
  FILE *file = g_fopen(path, "w+bx");
  if(!file) return FALSE;
  g_autofree char *url = g_strdup_printf(RELEASES "download/v%s/%s", u->version, u->name);
  g_autoptr(GChecksum) hash = g_checksum_new(G_CHECKSUM_SHA256);
  transfer_t t = { .cancel = cancel, .file = file, .limit = u->size, .hash = hash,
                   .progress = &u->progress };
  const gboolean ok = _fetch(url, &t) && t.received == u->size
    && !strcmp(g_checksum_get_string(hash), u->sha256) && !fflush(file) && !fseek(file, 0, SEEK_SET)
    && _prepare(u, file, path, cancel);
  fclose(file);
  g_unlink(path);
  return ok && !g_cancellable_is_cancelled(cancel);
}

void dt_update_apply(dt_update_t *u)
{
#ifdef _WIN32
  g_autofree char *helper = g_build_filename(u->stage, "apply.exe", NULL);
  g_autofree char *pid = g_strdup_printf("%lu", GetCurrentProcessId());
  char *argv[] = { helper, pid, u->root, u->installed ? "darktable.exe" : "Develop.exe", NULL };
  if(!g_spawn_async(u->stage, argv, NULL, 0, NULL, NULL, NULL, NULL))
    MessageBoxW(NULL, L"Windows blocked the update. Reopen Develop or install manually from GitHub Releases.",
                L"Develop", MB_OK | MB_ICONWARNING);
#else
  g_autofree char *helper = g_build_filename(u->root, "Contents/MacOS/develop-update", NULL);
  g_autofree char *stage = g_path_get_basename(u->stage);
  g_autofree char *pid = g_strdup_printf("%d", getpid());
  g_autofree char *pin = g_base64_encode(u->cdhash, sizeof(u->cdhash));
  char *argv[] = { helper, pid, stage, u->version, pin, NULL };
  if(!g_spawn_async("/", argv, NULL, 0, NULL, NULL, NULL, NULL))
    _run((char *[]){ "/usr/bin/osascript", "-e",
      "display alert \"Could not start the update. The original Develop.app is unchanged.\"", NULL });
#endif
}
