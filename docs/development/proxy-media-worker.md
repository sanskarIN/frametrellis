# Experimental content-bound proxy worker

`tools/proxy_media.py` is a standalone Python 3.11+ worker. It uses the
system's FFmpeg/ffprobe with software `libx264`. It does not change GUI
playback, project files, the native export pipeline or user preferences.

```sh
python tools/proxy_media.py --cache ./local-proxy-cache generate original.mov --preset draft --progress
python tools/proxy_media.py --cache ./local-proxy-cache resolve-preview original.mov --preset draft --sha256 <source-sha-from-receipt>
python tools/proxy_media.py --cache ./local-proxy-cache export-source original.mov --sha256 <source-sha-from-receipt>
```

`resolve-preview` is a read-only worker entry point for an editor to call
after loading or relinking local media. Supply the original SHA-256 recorded
when the media was added, and the intended proxy preset. A cache hit returns
`kind: "proxy"` and `reason: null`; otherwise the exact verified original is
returned with `kind: "original"` and `reason` set to `cache_miss`,
`cache_invalid`, or `encoder_unavailable`. Missing or mismatched originals
fail even when a proxy exists. This command never regenerates, repairs, or
deletes cache entries. It hashes media and should run off the UI thread.
Use `export-source`, not the preview path, for final exports. These commands do
not wire up the Qt editor.

The first command emits one JSON receipt on stdout and optional FFmpeg
encoding progress on stderr. The three named presets cap height at 360, 540
or 720, and width at twice the preset height, preserving display aspect
ratio without upscaling. Results are content-addressed by full original
bytes, preset, encoder version and cache schema. Reusing the same bytes
after an explicit relink needs no transcode. A changed original selects a
new cache key, even if size and mtime match. Discard obsolete entries only
while no workers are active. A malformed or corrupt entry is rejected
rather than silently overwritten.

Cache publication is an atomic directory rename: a concurrent worker either
gets an already complete entry or publishes a complete entry of its own.
An interrupted worker normally removes its staging directory; a hard kill
can leave a hidden `.stage-*` directory, which can be removed while workers
are stopped. Never use a project or operating-system directory as the cache.
The cache is not protected against malicious edits by an actor with access
to both the contents and metadata.

The worker fails closed unless it can certify one constant-rate,
unrotated SDR 8-bit YUV420 video stream and at most one audio stream with
verifiable timing, supported by the MOV container. It decodes display-order
timestamps before and after encoding and checks the frame count, rational
rate, duration, aspect ratio and color tags. Audio is stream-copied,
with stream format, start time, duration and SHA-256 of its concatenated
packet payload checked. Variable-rate, interlaced, HDR, unknown-duration,
multi-audio, and other unsupported inputs remain source-only. This is
not an A/V sync certification for arbitrary input media.

The second command cannot return a cache file and requires the exact
original hash before resolving a path, even if a proxy is copied outside
the cache. It is for a future native integration to call explicitly;
the current application's native media graph still uses originals and
does not consume these proxies.

## Verification

```sh
python -m unittest discover -s packaging/tests -p test_proxy_media.py -v
```

The fixtures are generated locally and assert 30000/1001 frame-grid and PCM
payload parity, cache hit/relink, same-size and same-mtime invalidation,
corrupt cache rejection, VFR rejection, concurrent commits, progress JSON
separation and a full-resolution FFmpeg render from the resolved original.
