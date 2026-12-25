# User interface

Immediate mode interface on microui and RI. It replaces Qt in the editor.

- `libs/microui`: microui with small changes
- `libs/gfx`: RI device, swapchain, frames, offscreen rendering
- `libs/ui`: fonts, icons, themes, renderer, widgets (`ui.h`), text editing, shortcuts (same text form as `QKeySequence`)
- `libs/shell`: window, input, timers and file dialogs with SDL3; also works offscreen (`make shell-test`)

`make ui-test SLANGC=/path/to/slangc` drives the demo page with simulated input and renders it offscreen;
`UI_TEST_OUTPUT=<directory>` saves screenshots. `make ui-demo` builds a window with every widget: run
`install/ui-demo.<exe> install/`. It needs SDL3.

Rules for build functions:

- They may run several times per frame. Do not change the program state except in response to a widget.
- Pass actions that open modal dialogs or rebuild large parts of the program to `Ui::post()`.
- Strings that identify widgets have to be unique in their region.

`extern/`: stb_truetype, stb_image_write and stb_dxt (public domain; the latter for libs/gfx), nanosvg (zlib license).
