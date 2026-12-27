# Editing keyframes

Select a single clip, pause playback, and put the playhead within the clip's
visible trim. The Inspector has separate Volume, Opacity, and Transform
sections where those properties are available.

- **Copy previous point** copies the exact previous authored point within
  the visible trim to an empty playhead frame. It does not sample the value
  between points or replace an occupied point. Use Undo to remove the copy.
- **Hold to next point** is available for an editable Transform segment
  between two visible points, with at least one frame between them. It adds
  an ordinary Transform point one frame before the next point, using the
  previous value. This gives a frame-accurate step while leaving both
  existing points unchanged. Undo removes the added point. The project
  format is unchanged; this is an editable point, not a new curve mode.
- Transform triangles on a timeline clip mark its authored visible points.
  The volume diamonds and opacity squares remain separate. At low zoom,
  Transform triangles in the same pixel are drawn once.

Copy and hold are unavailable on a locked track, during playback, outside
the trim, or when the curve cannot accept another point. Trimming does
not delete source points; a point outside the trim is not offered as a
copy source or hold boundary.
