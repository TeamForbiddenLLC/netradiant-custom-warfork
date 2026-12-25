# 4C: other plugins

Port the files in place: keep the logic and replace the Qt part. The original is in `../netradiant-qt-reference/contrib`. Compare each file with it from top to bottom at the end,
and list what is missing. Use `include/ipluginui.h`; examples are named in the README.

- `init()` gets null instead of the main window; remove the variables for it. `m_pfnMessageBox`, `m_pfnFileDialog` and `m_pfnColorDialog` have no parent parameter any more
- Message boxes show plain text: replace `<br>` by line breaks, and links by their address
- Dialogs that are modal in the original stay modal, the others are windows from `createWindow()`. Labels, order, tooltips, defaults, ranges, steps, and what is remembered until
  the next time stay the same. Fields that are disabled or hidden in the original in some states are here too
- Makefile: change only the lines of your plugins, like those of `brushexport`, and add them to `binaries-radiant-plugins`

Owned: `contrib/{prtview,terrain_generator,shaderplug,ufoaiplug,bkgrnd2d}/*`, new tests `plugin-<name>*.txt`

- `terrain_generator`: window that stays open while the user picks a texture or selects something else. The original blocks its command meanwhile with an event loop; here it returns. Rows
  that depend on the shape and on the mode, the sizes of the selection, stored sizes, remembered values. The terrain uses random numbers or noise: compare maps with the same seed if there is one
- `prtview`: configuration window whose changes are visible at once, file dialog, saved settings. Its drawing (`portals.cpp`: lines, polygons, fog, cubic clipper, depth modes) was converted in
  wave 1, but nobody has seen it: compare screenshots of 3D and 2D views with the Qt copy for all settings. If no .prt file can be found, write a small one by hand
- `shaderplug`, `ufoaiplug`: message boxes and toolbar only. ufoaiplug is meant for UFO:AI; find out what it needs to load, and test what is possible with a changed game file in a scratch directory
- `bkgrnd2d` was not built in the Qt editor either (GTK). Find out whether the 2D background image of the editor (`radiant/xywindow.cpp`) already does what it did; if so, change nothing and report it
- Test every command of the menu, with one that needs a certain selection also with a wrong one. Save the map after the same steps in the scripted Qt copy and compare the files
- Add interface tests `regression_tests/radiant/interface/plugin-*.txt`
