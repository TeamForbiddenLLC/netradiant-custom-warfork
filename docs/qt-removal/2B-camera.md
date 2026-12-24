# 2B: camera

The step before converted the files quickly and only checked what the comparison scripts do. Compare every function with the original in
`../netradiant-qt-reference/radiant`, find what got lost or behaves differently, fix it, and add interface tests for it.

Owned: `radiant/{camwindow,points,viewwidget}.*`, `radiant/render*.*`, `libs/shell/*`, new `regression_tests/radiant/interface/camera-*.txt`

Check in particular:

- Freelook: right click toggles it, relative motion, keys (with keyup), wheel, leaving it by click, Escape, focus loss and by opening a dialog.
  Offscreen the script driver has no command for relative motion yet: add one (`radiant/script.cpp`, only that command)
- Strafe modes, discrete movement, "zoom to mouse", field of view, acceleration timers: motion has to depend on time, not on frames
- Context menu after holding the right button (`m_contextMenuHoldDelayMs`)
- Selection, painting of textures with the middle button and modifiers, rectangle selection, manipulators in the camera, cursor shapes
- Render modes, stats, far clip, workzone, size, MSAA setting (the old default 8 is reduced to what the GPU supports): changing it at run time
- Point files (`points.*`): loading, drawing in both kinds of views, next and previous spot
- View redraw: something that changes the scene redraws every view, nothing redraws while idle. Measure frame time with the script command
  `time camera 200` for `reference.map` against the Qt editor and report both numbers
- `ViewWidget`: hidden views don't render; resizing; no texture is used after it was removed (Metal validation is on in debug builds)
