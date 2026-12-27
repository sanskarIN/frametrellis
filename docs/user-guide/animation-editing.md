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
- **Bake easing** lets you choose Ease in, Ease out, or Ease in/out for a
  visible Transform segment. The Inspector shows how many ordinary points
  will be created, one per intermediate frame. The existing endpoints stay
  unchanged, and one Undo removes the generated points. The operation is
  limited to 120 intermediate frames per segment and to remaining curve
  capacity: the endpoints can be at most 121 frames apart. Place the playhead
  on the left point or between the points. On an exact keyframe, Bake easing
  targets the segment to its right. The operation is unavailable while playing,
  on a locked track, outside the visible trim, or if either endpoint is hidden.
  It does not add a new project format or a custom curve editor.
- Transform triangles on a timeline clip mark its authored visible points.
  Volume diamonds, opacity squares, and Transform triangles use different
  shapes, but can overlap at the same frame. At low zoom, Transform triangles
  in the same pixel are drawn once; zoom in if the clip is too narrow to show
  triangles (8 pixels or less).

Copy and hold are unavailable on a locked track, during playback, outside
the trim, or when the curve cannot accept another point. Trimming does
not delete source points; a point outside the trim is not offered as a
copy source or hold boundary.

### Check easing on a short segment

On an unlocked video or image clip, set Transform X to 0% on the first
frame and 100% eight frames later, leaving Y, scale, and rotation unchanged.
Go to the frame two frames after the first point. Choose an easing and bake
it. The Inspector should show seven points to add before you bake. At that
quarter frame, X should be 6.25% for Ease in, 43.75% for Ease out, and 15.625%
for Ease in/out, before any display rounding. Undo once between tries to
remove all seven points. The two original endpoint values stay unchanged.

To check source anchoring, bake again and trim the clip's start to the
quarter frame. Save and reopen the project. The first visible frame should
retain the baked quarter-frame X, not revert to the original 0% endpoint.
