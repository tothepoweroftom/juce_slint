# Slint + JUCE integration

This project embeds a [Slint](https://slint.dev) UI (`.slint` files) inside a
JUCE audio plugin editor. The UI is fully described in portable `.slint` markup
and rendered by Slint's software renderer into a JUCE `juce::Image`, which the
editor blits in `paint()`. No native child windows, no OpenGL/Metal contexts —
it works identically across AU / VST3 / AUv3 / Standalone and across
macOS / Windows / Linux.

## Files

| Path | Purpose |
| --- | --- |
| `source/slint_juce/SlintJuce.h` | The reusable SDK: a Slint `Platform`, a `WindowAdapter` + `SoftwareRenderer` bridge, and a `SlintJuceView<SlintComponent>` JUCE `Component`. Header-only. |
| `source/ui/GainUI.slint` | The Bauhaus-inspired Gain UI (knob + value readout). |
| `source/PluginEditor.{h,cpp}` | The plugin editor: hosts a `SlintJuceView<ui::GainUI>` and bridges it to the `gain` parameter. |
| `source/PluginProcessor.{h,cpp}` | APVTS with a single `gain` parameter (-24..+24 dB) and a one-line gain DSP. |
| `CMakeLists.txt` | Fetches Slint (static, software-renderer-only) and compiles `.slint` to C++. |

## How it works

1. **Slint is built static and backend-less.** `CMakeLists.txt` pins Slint
   `v1.17.0` via `FetchContent`, sets `BUILD_SHARED_LIBS=OFF` (so the runtime
   embeds into the plugin bundle — no `.dylib`/`.dll` to ship), and disables
   every built-in backend/renderer we don't use. We only need the software
   renderer, because JUCE hosts Slint via a custom platform.

2. **A custom Slint platform bridges to JUCE.** `SlintJuce.h` defines
   `JuceSlintPlatform` (a `slint::platform::Platform`) and
   `JuceSlintWindowAdapter` (a `slint::platform::WindowAdapter` holding a
   `slint::platform::SoftwareRenderer`). The platform is installed once,
   process-wide, before any UI is created.

3. **Rendering.** `SlintJuceView::paint()` calls
   `slint::platform::update_timers_and_animations()`, renders the Slint scene
   into an RGB8 pixel buffer, copies it into a `juce::Image` (ARGB), and draws
   it. A 60 Hz `juce::Timer` advances Slint animations and triggers repaints
   when Slint requests a redraw.

4. **Input.** JUCE `mouseDown/Up/Drag/Move/Exit` and `keyPressed` are forwarded
   to Slint's `Window::dispatch_pointer_*` / `dispatch_key_*` API.

5. **Parameters.** The editor reads the normalised parameter value into a Slint
   property (`view.ui->set_gain(...)`) on a 30 Hz timer, and a Slint callback
   (`view.ui->on_gain_changed(...)`) writes drags back to the parameter via
   `setValueNotifyingHost`. Because both use the 0..1 normalised range, no
   scaling is needed.

## Adding a new Slint UI (for novice coders)

1. **Write your UI** in a `.slint` file, e.g. `source/ui/MyUI.slint`:

   ```slint
   export component MyUI inherits Window {
       in-out property <float> gain;       // driven from C++
       callback gain-changed(float);       // fires on user interaction
       preferred-width: 300px;
       preferred-height: 380px;
       // ...your layout...
   }
   ```

2. **Register it in `CMakeLists.txt`** (after `juce_add_plugin`):

   ```cmake
   slint_target_sources("${PROJECT_NAME}"
       "${CMAKE_CURRENT_SOURCE_DIR}/source/ui/MyUI.slint"
       NAMESPACE ui)
   ```

   This generates `MyUI.h` (class `ui::MyUI`) and adds the build dir to the
   include path.

3. **Host it in your editor**:

   ```cpp
   #include "slint_juce/SlintJuce.h"
   #include "MyUI.h"

   slint_juce::SlintJuceView<ui::MyUI> view;
   // ...
   view.ui->set_gain(0.5f);                       // push a value to the UI
   view.ui->on_gain_changed([](float v) {        // react to the UI
       // write v back to a parameter...
   });
   ```

   Add `view` as a child component, `addAndMakeVisible(view)`, and `view.setBounds(...)`
   in `resized()`. That's the whole integration — `SlintJuceView` handles
   rendering, input, and the Slint event loop.

## Build prerequisites

- **Rust toolchain** (`rustc`/`cargo`, ≥ 1.92) — Slint is built from source.
  The first configure downloads the Slint repo and compiles the Rust runtime
  (slow, ~minutes; cached thereafter).
- Everything else is unchanged from Pamplejuce (CMake ≥ 3.25, Ninja
  recommended).

## Notes / limitations

- **HiDPI** is not yet handled (scale factor is fixed at 1.0). Rendering at the
  display scale and drawing the image with the correct transform is a
  straightforward extension in `SlintJuceView::paint`.
- **Multiple editors.** The Slint platform is process-global; the
  `SlintJuceView` uses a thread-local "pending view" so each editor gets its
  own adapter. JUCE editors are created on the message thread, so this is safe.
- **Licensing.** Slint is dual-licensed GPLv3 / commercial. Closed-source
  distribution requires a Slint commercial license. (Pamplejuce itself is MIT.)
