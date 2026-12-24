# 3A: entity inspector and entity list

Port the files in place: keep the logic and replace the Qt part. The original is in `../netradiant-qt-reference/radiant`, the declarations that the
rest of the editor uses are in the (already Qt-free) headers. Go through the original from top to bottom at the end and list what is missing.

Owned: `radiant/{entityinspector,entitylist,treemodel}.*`, new `regression_tests/radiant/interface/entity*.txt`

- `EntityInspector_constructWindow()` returns the panel of the page "Entities". Parts: class list (tree), description, spawnflags, attributes or key/value list,
  key and value fields, buttons. Splitters with saved ratios
- Every attribute type of the original (`StringAttribute`, model, sound, texture, colour, angle(s), direction, list, vector3, ...) with its buttons and dialogs
- Values that differ in the selection, deleting keys, Tab, Return and Escape in the fields, class name creation by double click and Return, undo names
- The inspector must not rebuild or ask the scene each frame: keep the idle update of the original (`g_EntityInspector_...`, `EntityInspector_updateGuiElements`)
- `GlobalEntityCreator().setKeyValueChangedFunc()` must stay set to something, else the editor crashes
- Entity list: `ToolWindow`, tree of the scene graph, selection in both directions, several selected rows, focus on the selected, names update.
  `treemodel.*` becomes a sorted tree without Qt. It must stay fast with 10000 nodes: only visible rows are drawn, rows are not collected each frame
- Drag and drop between entity list or views, if the original has it
