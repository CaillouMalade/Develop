# The .dtdata sidecar

Per-pixel data that belongs to an edit but does not fit an XMP: raster
masks today, depth maps and painted layers later. Design discussion:
https://github.com/darktable-org/darktable/issues/22226

## File

`IMG_0001.RAF.dtdata` next to `IMG_0001.RAF.xmp`; duplicates get the same
`_NN` suffix as their XMP. A flat zip with no manifest, its entries
stored rather than deflated, since PNGs are compressed already:

```
version                 "1"
mask-<sha1>.png         8-bit gray, an alpha mask
depth-<sha1>.png        16-bit gray
brush-<sha1>.png        8-bit gray
patch-<sha1>.png        pixels
```

An entry is named by the SHA-1 of its bytes and is never modified. A new
mask is a new entry; history steps point at different ones. Readers
ignore entries they do not know, writers keep entries they cannot
attribute, so an older darktable never drops what a newer one wrote.
Nothing in the file describes an entry: that lives with the reference.

## Reference

`dt_dtdata_ref_t` in `src/common/dtdata.h` is the only thing stored in
history: entry name, kind, origin (regenerable by a model or made by a
person), size, bit depth, producer. It has no path. The entry is looked
up in the sidecar beside the XMP the history came from, by the same rule
that finds the XMP, so moving a folder breaks nothing. Like the XMP, the
sidecar sits beside the original when it is reachable and beside the
local copy otherwise. Creating a local copy copies the sidecar into the
cache with it, so masks imported while the original is offline land in
the cache sidecar and earlier ones stay readable; a read that finds no
entry beside the original falls back to the cache sidecar while the
image has a local copy. Resetting the local copy merges the cache
sidecar back into the original's and deletes it; if the merge fails the
local copy is kept whole for a retry. On read the SHA-1 is
checked against the name; a missing or damaged entry is an empty mask
and a log line.

The reference is copied verbatim wherever module params travel. The
first consumer, `src/iop/rasterfile.c`, lays the fields out inline in its
params so introspection can see them.

## Private file

With sidecar writing set to "never", Develop keeps the masks it makes in
`<configdir>/assets/<library-uuid>/masks/<imgid>.dtdata`, a file of the
same format that belongs to the library. Reads look beside the original,
then beside the local copy, then there. Nothing but the database refers
to it, so sweeps clean it whatever the preference, and removing the image
from the library deletes it. Writing the XMP publishes it first, or logs
that the masks stay private. A copied library gets its own copy. An
in-memory library keeps them in a folder of its own under the temporary
directory, created at the first write and deleted at exit.

Nothing is written beside a photo in that mode: not by a paste, not by
resetting a local copy, whose sidecar may hold entries the original's does
not. When private storage is unavailable the write fails, a paste leaves
the destination's history alone and the local copy is kept.

## API

`src/common/dtdata.c`, libarchive for the zip and libpng in memory for
the entries:

- `dt_dtdata_enabled()`: FALSE when sidecar writing is "never". No new
  entry is written beside the photo then, and there is no database
  fallback. Existing sidecars are still read, but nothing is added to them
  and sweeps leave them alone: the xmp is no longer updated and may still
  reference what the sweep would drop.
  The rasterfile module falls back to its previous behavior in
  that case, a file referenced by path inside the raster mask root
  folder
- `dt_dtdata_writable()`: TRUE when an entry can be stored at all, beside
  the image or in the private file described above
- `dt_dtdata_path()`, `dt_dtdata_path_for_image()`, `dt_dtdata_write_path()`
- `dt_dtdata_publish()`: moves the private file beside the image once
  sidecars may be written. It is removed only after every entry was read
  back from its new place
- `dt_dtdata_write_gray()`, `dt_dtdata_read_gray()`, `dt_dtdata_list_entries()`
- `dt_dtdata_read_gray_from()`: the read, also naming the sidecar it used,
  for the object mask cache, which reads it again once that file is
  removed or put back
- `dt_dtdata_merge()` copies all entries when an entire sidecar is needed.
  Develop calls `dt_workflow_transfer_masks()` before changing history
  or processing order on paste. It looks up references for the selected
  operations and mask trees, verifies the PNG data and copies only the
  required entries. An unavailable reference stops that destination.
  A whole-history paste includes the masks needed by earlier steps.
- `dt_dtdata_register_scanner()`, `dt_dtdata_sweep()`:
  cleanup, see below
- `dt_dtdata_find_all()`: the sidecars of an image and its duplicates by
  name pattern, for the delete job, since an xmp may not exist yet
- `dt_dtdata_file_*`: the same on explicit paths, used by the cmocka test
  `src/tests/unittests/common/test_dtdata.c`

Writers rewrite the whole zip to a temp file and rename it, holding the
write side of a read-write lock; readers open the file per call under
the read side, since Windows refuses the rename while the file is open.
A zip that cannot be read to its end is never rewritten, swept or merged
from. The rasterfile module caches the decoded mask by its params hash,
and the SHA-1 in the entry name is part of those params, so the cache is
content-addressed for free.

## Cleanup

An entry is garbage when no row of the image's stored history references
it. That is decided only when the history is final: undo lives inside one
darkroom session and older history items can be clicked at any time, so
reset, instance delete and re-import never touch the file. The sweep runs
when the darkroom leaves or switches image, right after the history is
written, and from the lighttable "compress history" job, which has no
undo. "discard history" leaves the file alone, since the lighttable undo
can bring the history back; the sweep removes the orphaned entries, and
the file once it is empty, the next time the image is left in the darkroom
or compressed. With sidecar writing set to "never" the sweep only
cleans the private file.

Modules are plugins, so core code cannot read their params. A producer
registers a scanner from `init_global()`, "given a params blob and its
version, which entry does it reference", together with the entry kinds it
writes. The sweep only removes entries of a registered kind, so a build
that lacks the producer of some kind leaves those entries alone.
`rasterfile` registers for the `mask` kind.

A scanner returning -1 cancels the sweep for that image, but that only
covers rows that reach the sweep unchanged. Known limitation: history
loading (`src/develop/develop.c`) replaces a row whose params version is
newer than the module knows with default params before any sweep runs,
as it does for every module, so an older build sweeps away masks that
only newer-version rows referenced.

## Lifecycle

The sidecar follows the XMP in `dt_image_rename()` (move and rename; a
sidecar that cannot be moved is copied, since its masks exist nowhere
else), both branches of the delete job, and local-copy reset. It is refused as
an importable file. Copies and duplicates get their entries through the
history paste. Not handled yet: the "write sidecar files" action (the
file is written at import time, not synced from the database), the
crawler, XMP-only transfer, and styles carrying a reference to an entry
the target image does not have.
