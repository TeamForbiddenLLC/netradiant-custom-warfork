# 4B: MeshTex

Port the files in place: keep the logic and replace the Qt part. The original is in `../netradiant-qt-reference/contrib`. Compare each file with it from top to bottom at the end,
and list what is missing. Use `include/ipluginui.h`; examples are named in the README.

- `init()` gets null instead of the main window; remove the variables for it. `m_pfnMessageBox`, `m_pfnFileDialog` and `m_pfnColorDialog` have no parent parameter any more
- Message boxes show plain text: replace `<br>` by line breaks, and links by their address
- Dialogs that are modal in the original stay modal, the others are windows from `createWindow()`. Labels, order, tooltips, defaults, ranges, steps, and what is remembered until
  the next time stay the same. Fields that are disabled or hidden in the original in some states are here too
- Makefile: change only the lines of your plugins, like those of `brushexport`, and add them to `binaries-radiant-plugins`

Owned: `contrib/meshtex/*`, new `plugin-meshtex*.txt` tests

- `GenericDialog`, `GenericPluginUI`: base classes with widgets that enable others (`RegisterWidgetDependence`). Replace them by something small that suits build functions;
  the code of the three dialogs should become shorter, not longer. Keep the undo names and messages
- Dialogs `GetInfoDialog`, `SetScaleDialog`, `GeneralFunctionDialog`: windows that stay open, with OK, Apply and Cancel. Find out what each does to the window, and whether values are kept
- Compare maps with the Qt copy for all commands and for many combinations of the options of both dialogs that change something: all alignments, both directions, natural scale and tiling,
  whole numbers, surface and control values, row and column references, and the values that `GetInfo` transfers to the others
- Test every command of the menu, with one that needs a certain selection also with a wrong one. Save the map after the same steps in the scripted Qt copy and compare the files
- Add interface tests `regression_tests/radiant/interface/plugin-*.txt`
