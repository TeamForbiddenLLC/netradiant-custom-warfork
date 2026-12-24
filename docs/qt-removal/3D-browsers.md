# 3D: model and prefab browsers

Port the files in place: keep the logic and replace the Qt part. The original is in `../netradiant-qt-reference/radiant`, the declarations that the
rest of the editor uses are in the (already Qt-free) headers. Go through the original from top to bottom at the end and list what is missing.

Owned: `radiant/{modelwindow,prefabwindow}.*`, new shared `radiant/filebrowser.*`, new `regression_tests/radiant/interface/{model,prefab}*.txt`

- The two files of the original are nearly the same. Write one shared class for what is the same, and compare both files with `diff` first to keep each difference
- `ModelBrowser_constructWindow()` and `PrefabBrowser_constructWindow()` return the panels: toolbar, directory tree, view of thumbnails with scroll bar. View: derived from `ViewWidget`
- Loading of what is visible, rotating a model with the mouse, scrolling, zoom, wheel, selection, double click or drag to insert or assign to the selected entity,
  copying of the path, tooltip, context menus, background colour, preferences page
- Preview geometry is freed when the directory changes and at exit (`*Browser_flushReferences`)
- `-prefabtest` (see `radiant/main.cpp`) needs a map with prefabs to be useful: make one in your scratch directory and run it in both editors
