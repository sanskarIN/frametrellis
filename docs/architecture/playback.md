# Preview playback

`PlaybackEngine` (`src/playback`) shows the timeline in real time.

* **One worker thread owns every MLT object** used for preview: an MLT profile at preview
  resolution (the project's aspect ratio, at most the monitor's size), a `TimelineGraphBuilder`
  and the current tractor. The GUI posts commands (set project, play, pause, seek, step, preview
  size, volume) to a queue.
* **Snapshots, not shared state.** `setProject` copies the project. Edits are debounced by
  30 ms in the UI and then rebuilt into a new tractor; source producers are cached per asset and
  track, so rebuilding does not reopen files.
* **Clock.** With an audio device (SDL 2 in push mode), the engine keeps about 120 ms of audio
  queued and shows each picture when its audio starts playing. At natural sequence end, the
  worker waits for the final queued samples instead of immediately discarding them. Controls can
  interrupt the wait. A seek or pause discards the old samples; queue-preserving controls do not
  extend the bounded drain deadline. A monitor-only resize does not replay the decoded final
  frame or append its audio a second time. Without audio, frames are paced by a monotonic clock;
  if rendering falls far behind, the clock resets instead of racing to catch up.
* **No backlog.** Seeks are coalesced (only the latest pending seek is kept) and the UI receives
  only the most recent frame through a single pending notification, so scrubbing or a slow
  repaint cannot pile up work. While paused, repeat requests for the same timeline frame reuse
  the last successful picture rather than seeking and decoding it again. A project/profile
  rebuild or entering play invalidates that one-picture cache; the generation check still
  applies to every request, even a cache hit.
* **Current requests win.** Picture-affecting commands advance a generation under the command
  lock. The worker tags frames with the applied generation; publication and GUI delivery both
  reject superseded frames. An older queued picture cannot reverse a newer seek or display a
  replaced project. Owner atomics and displayed-frame state are constructed before the worker
  starts, so even its first audio/position updates address initialized storage.
* **Display.** `FrameView` uploads the frame as a texture through the scene graph and draws it
  aspect-fitted. It works with every Qt Quick backend, including the software renderer.

Offline media appear as dark red placeholder frames during preview and are listed as warnings.
