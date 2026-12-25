# RI

Render interface: a thin layer over Metal (macOS) and Vulkan (Linux, Windows).

- `include/graphics/`, `src/`: the `RI*` files of Soma's HPL2 (`HPL2/core`), copied at commit `f80f2211`. No other engine code is used.
- `compat/`: small replacements, written for this project, for the few engine headers those files include (logging, hashing, shader file access).
- `extern/`: third party libraries RI depends on.
- `test/`: smoke test.

## Changes to the copied files

- The `hpl` namespace is removed.
- `RIProgram.cpp`: `fmt` replaced with `std::string` in one debug message.
- `RIGpuProfiler.cpp`: the Tracy include is only used with `TRACY_ENABLE`.
- `RIPhysicalAdapter::isTextureCompressionBCSupported` is new (Metal and Vulkan).

## Not built

- `RID3D12*`: that backend is not used.
- `RIPogoBuffer.cpp`, `RIProgramHelpers.cpp`: they call the HPL2 engine.

The Vulkan backend compiles but does not work yet. Run directly on MoltenVK, the smoke test crashes
in its first barrier on a null function pointer. It has not been tried on Linux or Windows.

## Smoke test

`make ri-smoke SLANGC=/path/to/slangc` renders a triangle offscreen and checks the pixels.
It needs a Slang compiler with `-reflection-json` (2026.24.2 works, 2024.13 is too old).
Set `MTL_DEBUG_LAYER=1` in the environment to enable Metal API validation.
