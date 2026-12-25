# 4A: bobToolz

Port the files in place: keep the logic and replace the Qt part. The original is in `../netradiant-qt-reference/contrib`. Compare each file with it from top to bottom at the end,
and list what is missing. Use `include/ipluginui.h`; examples are named in the README.

- `init()` gets null instead of the main window; remove the variables for it. `m_pfnMessageBox`, `m_pfnFileDialog` and `m_pfnColorDialog` have no parent parameter any more
- Message boxes show plain text: replace `<br>` by line breaks, and links by their address
- Dialogs that are modal in the original stay modal, the others are windows from `createWindow()`. Labels, order, tooltips, defaults, ranges, steps, and what is remembered until
  the next time stay the same. Fields that are disabled or hidden in the original in some states are here too
- Makefile: change only the lines of your plugins, like those of `brushexport`, and add them to `binaries-radiant-plugins`

Owned: `contrib/bobtoolz/*`, new `plugin-bobtoolz*.txt` tests

- `dialogs/dialogs-gtk.cpp`: 10 modal dialogs. The combo boxes with an editable text are text fields with the list as suggestions (`FieldOptions`), and have a way to
  show the whole list. The aperture door dialog has tabs in tabs that share fields
- `DVisDrawer`: window with a table that can be sorted by its columns (numbers, not text), `ui::table`. Moving through it by keys updates the drawing; its keys don't trigger shortcuts
- Drawing of `DBobView`, `DTrainDrawer`, `DVisDrawer` was converted in wave 1, but nobody has seen it: compare screenshots with the Qt copy (path plotter, plot splines, vis viewer).
  The vis viewer needs a .bsp file next to the map; look into `bsploader.cpp`. If none can be found, build the smallest one that shows something in a script
- Toolbar buttons and their icons; the tree planter button is a toggle
- Test every command of the menu, with one that needs a certain selection also with a wrong one. Save the map after the same steps in the scripted Qt copy and compare the files
- Add interface tests `regression_tests/radiant/interface/plugin-*.txt`
