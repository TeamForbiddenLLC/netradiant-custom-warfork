# 2A: 2D views

The step before converted the files quickly and only checked what the comparison scripts do. Compare every function with the original in
`../netradiant-qt-reference/radiant`, find what got lost or behaves differently, fix it, and add interface tests for it.

Owned: `radiant/{xywindow,clippertool,grid,windowobservers}.*`, `radiant/selection_mtor_*`, the input part of `radiant/selection.cpp`,
`libs/gtkutil/{cursor,event,mousepresses}.h`, `libs/gtkutil/xorrectangle.*`, new `regression_tests/radiant/interface/xy-*.txt`

Check in particular:

- Context menu (right click without motion): content, conditions of `aboutToShow`, submenus, entity creation at the clicked place, "Move to layer" is a placeholder of 3E
- Pan with the right button, zoom with wheel, keys and dragging (`MotionDelta`, frozen pointer), zoom to the mouse, zoom limits
- "Chase mouse" while dragging out of the view, and that it stops
- Rectangle selection with its modifiers, drawn as overlay without redrawing the scene; paint selection
- Clicks with more than one button pressed; release outside of the view; a view that is hidden or whose window loses the focus during a drag
- Clipper: points with the mouse, moving them, cursor shape, quick clip, `Clipper_modeChanged`, its preferences
- Every manipulator by mouse, with modifiers (`selection_mtor_*`), and that Escape or a modifier change in the middle does what it did
- Switching between XY, XZ, YZ, all layouts (`Preferences > Interface > Layout`, needs a restart: start values can be given with `-LayoutName value`, see `environment`/`preferences`)
- Background image, coordinates and names at interface scales 1 and 2 (text must not overlap much), camera icon dragging
- Grid menu, status bar text while dragging
