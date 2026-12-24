# 3E: layers, issues, console, filters, debug window

Port the files in place: keep the logic and replace the Qt part. The original is in `../netradiant-qt-reference/radiant`, the declarations that the
rest of the editor uses are in the (already Qt-free) headers. Go through the original from top to bottom at the end and list what is missing.

Owned: `radiant/{layerswindow,issuebrowser,console,filterbar,filters,feedback}.*`, new `regression_tests/radiant/interface/{layers,issues,console,filters}*.txt`

- Layers browser: tree with names, icons for visibility, colour, active layer, drag and drop to change order and parent, renaming, context menu, buttons,
  double click, everything with undo as in the original. `LayersBrowser_createMoveSelectionMenu()`, `Layers_registerCommands()`, `Layers_registerShortcuts()`,
  and the commands `ExpandSelectionToLayers`, `LayersMenu` that are placeholders in `Unported_registerCommands()`
- Issue browser: list, its buttons and types, selection and focus of the issue, updates
- Console: compare with the original: colours, levels, limit of lines, context menu, copying, font, scrolling stays when new text comes while the user has scrolled up, speed with 100000 lines
- Filter bar and filters: compare with the original
- q3map2 debug window (`feedback.cpp`): `ToolWindow`; its drawing in the views (nobody has seen it yet: feed it a file from a script or a small test)
