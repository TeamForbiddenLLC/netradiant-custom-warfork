# 3C: surface inspector and patch inspector

Port the files in place: keep the logic and replace the Qt part. The original is in `../netradiant-qt-reference/radiant`, the declarations that the
rest of the editor uses are in the (already Qt-free) headers. Go through the original from top to bottom at the end and list what is missing.

Owned: `radiant/{surfacedialog,patchdialog,texturetools}.*`, new `regression_tests/radiant/interface/{surface,patch}-*.txt`

- `radiant/texturetools.cpp` has the parts of `surfacedialog.cpp` and `patchdialog.cpp` that need no window (copy, paste, paint, fit, project, `Scene_Patch*Texture_Selected`). Keep them there
- Surface inspector: `ToolWindow`. Texture field with autocompletion, shift, scale, rotate with their steps and "match grid", fit with width and height, project,
  natural, CSG and patch buttons, surface flags and content flags, the value field, patch texturing controls: everything of the original in its order
- Values: update by the idle callbacks of the original, not each frame. Changes of a spin box while it is dragged make one undo step, if they did in the original. Same undo names
- UV editor of the patch and face, if the original has it in the dialog: `ViewWidget`
- Patch inspector: rows and columns, vertex fields, texture functions
- Preferences page "Surface Inspector" and all saved settings, with the names from the original
- For every button that changes something, save the map in both editors after the same steps and compare the files (`grep` the commands in both `script.cpp`; the
  Qt one can only run commands and mouse input in the views, so test functions that commands reach that way and compare the code of the others)
