# User interface

Immediate mode interface on microui and RI. It replaces Qt in the editor.

- `libs/microui`: microui with small changes
- `libs/gfx`: RI device, swapchain, frames, offscreen rendering
- `libs/ui`: fonts, icons, themes, renderer, widgets (`ui.h`), text editing, shortcuts (same text form as `QKeySequence`)
- `libs/shell`: window, input, timers and file dialogs with SDL3; also works offscreen (`make shell-test`)
  - All windows show areas of one interface: the main one at 0, extra ones far to the right (`Ui::c_windowSpacing`).
    `Shell::window()` shows one as long as it is called in each build; use `FloatingWindow` in `radiant/panel.h`.
    Offscreen these are inside of the main window, unless `RADIANT_SCRIPT_WINDOWS=1` simulates them for the scripts.

`make ui-test SLANGC=/path/to/slangc` drives the demo page with simulated input and renders it offscreen;
`UI_TEST_OUTPUT=<directory>` saves screenshots. `make ui-demo` builds a window with every widget: run
`install/ui-demo.<exe> install/`. It needs SDL3.

Rules for build functions:

- They may run several times per frame. Do not change the program state except in response to a widget.
- Pass actions that open modal dialogs or rebuild large parts of the program to `Ui::post()`.
- Strings that identify widgets have to be unique in their region.

Keyboard: between `Ui::beginNavigation()` and `Ui::endNavigation()` (dialogs and the active tool window have them)
Tab goes through the widgets in the order they are built, Space and the arrow keys use them, and Return presses a button.
`Ui::navigate()` handles these keys before anything is built, so dialogs only see a Return that no button has used.
Elsewhere they stay shortcuts. Own widgets take part by calling `Ui::control()` instead of `mu_update_control()`.

`extern/`: stb_truetype, stb_image_write and stb_dxt (public domain; the latter for libs/gfx), nanosvg (zlib license).
