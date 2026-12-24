# 1B. gfx::DrawContext on RI

**Goal:** an implementation of `libs/gfx/draw.h` on RI (Metal; keep the code free of Metal specifics, Vulkan follows later), with a test program.

**Owned:** new `libs/gfx/draw_ri.{h,cpp}` and helpers `libs/gfx/draw_*`, `libs/gfx/shaders/*`, `libs/gfx/test/*`, `libs/gfx/device.*`,
`libs/ui/atlas.*` if the font needs it (`ui-test` has to keep passing). Not `libs/gfx/draw.h`: 1A may extend it at the same time. Report needed changes.

Read `libs/gfx/device.*`, `libs/ui/renderer.*` (a complete small RI renderer: pipelines, streaming, uploads, descriptors), `libs/ri/README.md` and
`libs/ri/test/smoke.cpp` first. Compile shaders like `ui.3d` in the `Makefile`.

## Interface to provide
- `gfx::RIDrawDevice : gfx::DrawDevice` with `init( Device&, shader path, font file, font size )` and `shutdown()`.
- `gfx::View`: an offscreen colour and depth target. `resize( width, height, samples )`; `render( RICmd&, const std::function<void( DrawContext& )>& )`, which
  keeps the previous content unless `clear()` is called, as the 2D view redraws only its overlay on top of a cached image; `RITextureView&` of the resolved
  colour for `ui::Renderer::addTexture()`. Samples 1, 2, 4, 8 as far as supported.
- A drawing pass has to work at any time before the UI pass of the same command buffer. Memory of draw calls may be reused right after the call.

## Mapping
| OpenGL behaviour | RI |
|---|---|
| Quads, polygons, fans, strips, line loops | Indexed triangles / line lists |
| `State::fill == false` | Lines along the polygon edges, without diagonals; honour `Arrays::edges` |
| Line width, point size | Triangles in screen space. Lines of width 1 have to look like GL's: 1 pixel, not blurred |
| Line stipple | Fragment shader; distance along the line in pixels, continuous along strips and loops, restarting for each `Lines` segment |
| Polygon stipple, alpha test, fog | Fragment shader |
| Flat shading | Last vertex of each primitive (first for `Polygon`) |
| Lighting | Vertex shader: one directional light, material = colour, no global specular; GL's default global ambient 0.2 applies |
| Depth -1..1 | In the vertex shader: `z = ( z + w ) / 2` |
| Polygon offset | Pipeline depth bias. Check sign and scale for the depth format |
| Occlusion points | Any visible pixel makes the whole point visible. For example end the pass and sample the resolved depth in the vertex shader |
| Text | Glyphs from `ui::Font`/`ui::Atlas`, placed at whole pixels |
| Bump, depth fill, skybox | Ports of `setup/data/tools/gl/*.glsl` to Slang. Attenuation textures 3 and 4 are clamped: border black for x and y, 3; border in s and edge in t, 4 |

Pipelines are cached by the state that affects them. Batches of the same state should not need a new pipeline or descriptor.
Maps have hundreds of thousands of vertices, and the 2D view draws most brushes as separate small line loops: merge consecutive draws with equal state and
matrices, or make small draws cheap.

## Checks
- `make gfx-test`: renders offscreen and checks pixels for every primitive, every member of `State` (each has a case that fails if the member is ignored),
  occlusion points (visible, hidden, half hidden), text, labels, textures with mipmaps, cube maps, matrices, clear, and content kept between passes.
- Clean with `MTL_DEBUG_LAYER=1` and `MTL_SHADER_VALIDATION=1`.
- A timing for 100000 small line loops of 4 vertices and for a textured mesh of 500000 triangles: CPU and GPU milliseconds in the report.
- `ui-test` and `ri-smoke` still pass.
