# 3F: other dialogs

Port the files in place: keep the logic and replace the Qt part. The original is in `../netradiant-qt-reference/radiant`, the declarations that the
rest of the editor uses are in the (already Qt-free) headers. Go through the original from top to bottom at the end and list what is missing.

Owned: `radiant/{gtkdlgs,build,autosave,watchbsp,brushmanip}.*`, the dialog parts of `radiant/{map,csg,patchmanip}.cpp` (they call `Unported_show()`),
`libs/gtkutil/filechooser.*`, `libs/shell/*`, new `regression_tests/radiant/interface/{dialog,build}*.txt`

- `gtkdlgs.cpp`: project settings (`Game_constructPreferences`), arbitrary sides, about with its details, shader info, light intensity, installation of the
  developer files, shader and text editor with highlighting (`ui::textEditor`; if colours need a change in `libs/ui`, describe the interface you need and do without for now)
- `build.cpp`: customize dialog with lists that can be edited in place, saved as XML in the same format, the build menu, running a build with its output, recently executed build.
  Test saving and loading: the file written by the Qt editor must come back identical
- `map.cpp`: map info, find brush or entity, and any dialog that is missing. Region, import and export dialogs work already
- `csg.cpp`: CSG tool (`ToolWindow`) with all its buttons, options and saved settings
- `patchmanip.cpp`: patch density (new patch), deform, cap, thicken
- Which dialogs block and which don't has to be the same as in the original
- File dialogs (`libs/shell`, `libs/gtkutil/filechooser.*`): the title is ignored, and the chosen filter isn't returned, so a missing extension comes from the first filter. Fix both
