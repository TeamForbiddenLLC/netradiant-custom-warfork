# 3B: texture browser

Port the files in place: keep the logic and replace the Qt part. The original is in `../netradiant-qt-reference/radiant`, the declarations that the
rest of the editor uses are in the (already Qt-free) headers. Go through the original from top to bottom at the end and list what is missing.

Owned: `radiant/{texwindow,findtexturedialog,textures}.*`, `radiant/textureentry.h`, new `regression_tests/radiant/interface/texture*.txt`

- `TextureBrowser_constructWindow()` returns the panel. Drawing: a class derived from `ViewWidget`, with the drawing code of the original (converted to `gfx::DrawContext`
  already or easy to convert). Parts: toolbar, filter field, directory tree, tag list, view with scroll bar
- All commands and preferences that `Unported_registerCommands()` registers for you: move them back with their shortcuts, defaults and the preferences page.
  Don't remove the lines of other packages (`ExpandSelectionToLayers`, `LayersMenu`: 3E; `SurfaceInspector`: 3C)
- Mouse: select, scroll by dragging with the right button (frozen pointer) and wheel, zoom of the thumbnails, context menu with the shader's
  name and path, shift and other modifiers, middle button, double click; tooltip with the name and size; drag and drop if the original has it
- Loading a directory shows progress and must not run in a build function. The view of the selected shader scrolls into place
- Tags: `xmltagbuilder`, all commands, assigning several, saving
- Find / Replace textures: `ToolWindow` with autocompletion; clicking a texture fills the active field
- Order, name filter, "hide unused", fixed size, notex, alpha: pictures of the same directory have to match the Qt editor (`regression_tests/radiant/rendering`; add a script and run it in both editors)
- Title of the page (`TextureBrowser_exportTitle`)
