/*
 * SlintJuce.h — a minimal SDK for embedding Slint (.slint) UIs inside a JUCE
 * audio plugin editor.
 *
 * Strategy:
 *   - Slint's built-in windowing backends (winit/qt) are not used. We register a
 *     custom slint::platform::Platform + WindowAdapter that drives the Slint
 *     scene graph from JUCE's message thread.
 *   - Rendering uses slint::platform::SoftwareRenderer, which paints the Slint
 *     scene into an RGB8 pixel buffer. We blit that buffer into a juce::Image
 *     and draw it in the editor's paint() callback. This is fully portable
 *     across AU/VST3/AUv3/Standalone and across macOS/Windows/Linux, because it
 *     only relies on JUCE's software graphics context — no native child windows,
 *     no OpenGL/Metal contexts, no host window-parenting headaches.
 *   - JUCE mouse/key events are forwarded into Slint's Window dispatch API.
 *   - Slint animations/timers are advanced on a JUCE Timer.
 *
 * Usage by a novice:
 *
 *   // 1. Declare your UI in a .slint file (exported component `MyUI`):
 *   //      export component MyUI inherits Window {
 *   //          in-out property <float> gain;
 *   //          callback gain-changed(float);
 *   //          ...
 *   //      }
 *   //
 *   // 2. In CMakeLists.txt (after juce_add_plugin):
 *   //      slint_target_sources(${PROJECT_NAME} ui/my_ui.slint NAMESPACE ui)
 *   //      target_link_libraries(SharedCode INTERFACE Slint::Slint)
 *   //
 *   // 3. In your editor:
 *   //      SlintJuceView<ui::MyUI> view;
 *   //      addAndMakeVisible(view);
 *   //      view.ui->set_gain(...);
 *   //      view.ui->set_gain_changed([](float v){ ... });
 *
 * Slint is dual-licensed (GPLv3 / commercial). Distribution of a closed-source
 * plugin requires a Slint commercial license.
 */

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <slint.h>
#include <slint-platform.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace slint_juce
{

class JuceSlintWindowAdapter;

//==============================================================================
/// Interface back to the hosting JUCE Component. The WindowAdapter calls these
/// to query size/scale and to request repaints.
class SlintJuceViewBase
{
public:
    virtual ~SlintJuceViewBase() = default;
    virtual int  getViewWidth() const = 0;
    virtual int  getViewHeight() const = 0;
    virtual double getScaleFactor() const = 0;
    virtual void triggerRepaint() = 0;

    /// Thread-local pointer to the view whose Slint window is currently being
    /// created. Set by the SlintJuceViewBase constructor, consumed by
    /// JuceSlintPlatform::create_window_adapter (which Slint calls during
    /// ComponentHandle::create()), then cleared.
    static SlintJuceViewBase*& pendingView()
    {
        thread_local SlintJuceViewBase* v = nullptr;
        return v;
    }

    /// Filled in by the platform while the Slint window is created, so the view
    /// can grab a pointer to its adapter after construction.
    JuceSlintWindowAdapter* createdAdapter = nullptr;

protected:
    SlintJuceViewBase() { pendingView() = this; }
};

//==============================================================================
/// A slint::platform::WindowAdapter that renders into an in-memory RGB8 buffer
/// and forwards redraw/size requests to a JUCE Component.
class JuceSlintWindowAdapter : public slint::platform::WindowAdapter
{
public:
    explicit JuceSlintWindowAdapter (SlintJuceViewBase& view)
        : view_ (view),
          renderer_ (slint::platform::SoftwareRenderer::RepaintBufferType::NewBuffer)
    {
    }

    slint::platform::AbstractRenderer& renderer() override { return renderer_; }

    slint::PhysicalSize size() override
    {
        const double s = view_.getScaleFactor();
        return slint::PhysicalSize ({ static_cast<uint32_t> (juce::jmax (1, view_.getViewWidth()) * s),
                                      static_cast<uint32_t> (juce::jmax (1, view_.getViewHeight()) * s) });
    }

    void set_visible (bool visible) override
    {
        if (visible)
        {
            // Initialise Slint's notion of scale and size on first show.
            window().dispatch_scale_factor_change_event (static_cast<float> (view_.getScaleFactor()));
            window().dispatch_resize_event (
                slint::LogicalSize ({ static_cast<float> (juce::jmax (1, view_.getViewWidth())),
                                      static_cast<float> (juce::jmax (1, view_.getViewHeight())) }));
        }
    }

    void request_redraw() override { view_.triggerRepaint(); }

    /// Render the Slint scene into the given RGB8 buffer. The buffer must hold
    /// at least width*height pixels; stride must be >= width.
    void renderInto (std::span<slint::Rgb8Pixel> buffer, std::size_t stride)
    {
        // Ignore the returned dirty region — we always blit the full image.
        (void) renderer_.render (buffer, stride);
    }

    bool hasActiveAnimations() const { return window().has_active_animations(); }

    slint::Window& slintWindow() { return window(); }

private:
    SlintJuceViewBase& view_;
    slint::platform::SoftwareRenderer renderer_;
};

//==============================================================================
/// Process-wide Slint platform. Slint requires a single global platform; this
/// is set once and then hands out a pre-enqueued WindowAdapter each time a
/// ComponentHandle::show() is called.
class JuceSlintPlatform : public slint::platform::Platform
{
public:
    static void ensure()
    {
        static std::once_flag flag;
        std::call_once (flag, []
        {
            auto platform = std::make_unique<JuceSlintPlatform>();
            rawInstance() = platform.get();
            slint::platform::set_platform (std::move (platform));
        });
    }

    static JuceSlintPlatform& instance()
    {
        ensure();
        return *rawInstance();
    }

    /// Called by Slint during ComponentHandle::create() (and on re-show). We
    /// build the adapter for whichever SlintJuceView is currently under
    /// construction (tracked via SlintJuceViewBase::pendingView()), and hand
    /// back a raw pointer to it via `createdAdapter`.
    std::unique_ptr<slint::platform::WindowAdapter> create_window_adapter() override
    {
        auto* view = SlintJuceViewBase::pendingView();
        jassert (view != nullptr);
        auto adapter = std::make_unique<JuceSlintWindowAdapter> (*view);
        view->createdAdapter = adapter.get();
        SlintJuceViewBase::pendingView() = nullptr;
        return adapter;
    }

    // Clipboard: route through JUCE so Slint text fields share with the OS.
    void set_clipboard_text (const slint::SharedString& text, Clipboard) override
    {
        juce::SystemClipboard::copyTextToClipboard (
            juce::String::fromUTF8 (text.data(), (int) text.size()));
    }

    std::optional<slint::SharedString> clipboard_text (Clipboard) override
    {
        auto s = juce::SystemClipboard::getTextFromClipboard();
        return s.isEmpty() ? std::optional<slint::SharedString> {}
                           : slint::SharedString (s.toRawUTF8());
    }

private:
    static JuceSlintPlatform*& rawInstance()
    {
        static JuceSlintPlatform* p = nullptr;
        return p;
    }
};

//==============================================================================
/// Helper base whose constructor installs the global Slint platform. As a base
/// class, it runs before any member (such as the Slint component handle) is
/// initialised, so the platform is in place before `SlintComponent::create()`.
class SlintPlatformInitializer
{
protected:
    SlintPlatformInitializer() { JuceSlintPlatform::ensure(); }
};

//==============================================================================
/// A JUCE Component that hosts a Slint UI of type @p SlintComponent.
///
/// The component is opaque and paints the Slint scene by rendering it into an
/// RGB8 buffer and blitting into a juce::Image. Mouse and key events are
/// forwarded to Slint. A 60Hz JUCE Timer advances Slint animations/timers.
template <typename SlintComponent>
class SlintJuceView : public juce::Component,
                      private juce::Timer,
                      public SlintJuceViewBase,
                      private SlintPlatformInitializer
{
public:
    /// The generated Slint component handle. Use this to set properties and
    /// register callbacks (e.g. view.ui->set_gain(...),
    /// view.ui->on_gain_changed(...)).
    slint::ComponentHandle<SlintComponent> ui { SlintComponent::create() };

    SlintJuceView()
    {
        setOpaque (true);
        setWantsKeyboardFocus (true);

        // The platform was installed by the SlintPlatformInitializer base, and
        // the SlintJuceViewBase base registered `this` as the pending view, so
        // by the time `ui` was initialised Slint had already created a window
        // adapter for us (via create_window_adapter()). Grab the raw pointer.
        adapter_ = createdAdapter;
        jassert (adapter_ != nullptr);

        // Show the window: this calls set_visible(true) on our adapter, which
        // dispatches the initial scale-factor/size to Slint.
        ui->show();

        startTimerHz (60);
    }

    ~SlintJuceView() override
    {
        // Stop the timer so we don't get a callback during destruction.
        stopTimer();
        // Dropping `ui` destroys the Slint window and (with it) the adapter
        // that Slint owns. adapter_ becomes dangling but is never used again.
    }

    //==========================================================================
    // SlintJuceViewBase
    int getViewWidth() const override { return getWidth(); }
    int getViewHeight() const override { return getHeight(); }
    double getScaleFactor() const override
    {
        auto s = juce::Component::getApproximateScaleFactorForComponent (this);
        return s > 0.0 ? s : 1.0;
    }
    void triggerRepaint() override
    {
        needsRedraw_.store (true, std::memory_order_relaxed);
        repaint();
    }

    //==========================================================================
    void paint (juce::Graphics& g) override
    {
        const int w = getWidth();
        const int h = getHeight();
        if (w <= 0 || h <= 0 || adapter_ == nullptr)
        {
            g.fillAll (juce::Colours::black);
            return;
        }

        // The physical pixel scale of the graphics context (e.g. 2.0 on
        // retina). We render Slint at physical resolution and draw the
        // resulting image into the logical bounds — JUCE's context maps that
        // 1:1 to physical pixels, so text and shapes stay crisp.
        const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();

        // Keep Slint's notion of scale in sync (in case the window moved to a
        // display with a different DPI between frames).
        if (std::abs (scale - lastDispatchedScale_) > 0.01f && adapter_ != nullptr)
        {
            lastDispatchedScale_ = scale;
            adapter_->slintWindow().dispatch_scale_factor_change_event (scale);
            adapter_->slintWindow().dispatch_resize_event (
                slint::LogicalSize ({ static_cast<float> (w),
                                      static_cast<float> (h) }));
        }

        const int pw = juce::roundToInt (static_cast<float> (w) * scale);
        const int ph = juce::roundToInt (static_cast<float> (h) * scale);

        ensureBuffer (pw, ph);

        // Render the Slint scene at physical resolution.
        adapter_->renderInto (std::span<slint::Rgb8Pixel> { pixels_.data(), pixels_.size() },
                              static_cast<std::size_t> (pw));

        // Copy RGB8 pixels into a JUCE ARGB image (one uint32 per pixel).
        {
            juce::Image::BitmapData bd (image_, juce::Image::BitmapData::readWrite);
            for (int y = 0; y < ph; ++y)
            {
                auto* dst = reinterpret_cast<uint32_t*> (bd.getLinePointer (y));
                const auto* src = pixels_.data()
                                  + static_cast<std::size_t> (y) * static_cast<std::size_t> (pw);
                for (int x = 0; x < pw; ++x)
                {
                    const auto& px = src[x];
                    dst[x] = 0xff000000u
                             | (static_cast<uint32_t> (px.r) << 16)
                             | (static_cast<uint32_t> (px.g) << 8)
                             | static_cast<uint32_t> (px.b);
                }
            }
        }

        // Draw the physical-resolution image into the logical bounds; JUCE's
        // graphics context handles the physical↔logical mapping so the image
        // appears at 1:1 physical pixel density.
        g.drawImage (image_, getLocalBounds().toFloat());
        needsRedraw_.store (false, std::memory_order_relaxed);
    }

    void resized() override
    {
        if (adapter_ != nullptr && getWidth() > 0 && getHeight() > 0)
        {
            adapter_->slintWindow().dispatch_resize_event (
                slint::LogicalSize ({ static_cast<float> (getWidth()),
                                      static_cast<float> (getHeight()) }));
        }
    }

    void visibilityChanged() override
    {
        if (isVisible())
            startTimerHz (60);
        else
            stopTimer();
    }

    //==========================================================================
    // Mouse / pointer forwarding
    void mouseDown (const juce::MouseEvent& e) override { dispatchPress (e, true); }
    void mouseUp (const juce::MouseEvent& e) override { dispatchPress (e, false); }
    void mouseDrag (const juce::MouseEvent& e) override { dispatchMove (e); }
    void mouseMove (const juce::MouseEvent& e) override { dispatchMove (e); }
    void mouseExit (const juce::MouseEvent&) override
    {
        if (adapter_ != nullptr)
            adapter_->slintWindow().dispatch_pointer_move_event (lastPos_);
    }

    //==========================================================================
    // Keyboard forwarding (minimal mapping — extend as needed).
    bool keyPressed (const juce::KeyPress& key) override
    {
        if (adapter_ == nullptr)
            return false;

        adapter_->slintWindow().dispatch_key_press_event (toSlintKeyText (key));
        needsRedraw_.store (true, std::memory_order_relaxed);
        return true;
    }

    bool keyStateChanged (bool) override { return false; }

private:
    //==========================================================================
    void dispatchPress (const juce::MouseEvent& e, bool down)
    {
        if (adapter_ == nullptr)
            return;
        lastPos_ = toLogical (e.position);
        if (down)
            adapter_->slintWindow().dispatch_pointer_press_event (lastPos_, toSlintButton (e.mods));
        else
            adapter_->slintWindow().dispatch_pointer_release_event (lastPos_, toSlintButton (e.mods));
        needsRedraw_.store (true, std::memory_order_relaxed);
    }

    void dispatchMove (const juce::MouseEvent& e)
    {
        if (adapter_ == nullptr)
            return;
        lastPos_ = toLogical (e.position);
        adapter_->slintWindow().dispatch_pointer_move_event (lastPos_);
        needsRedraw_.store (true, std::memory_order_relaxed);
    }

    static slint::LogicalPosition toLogical (juce::Point<float> p)
    {
        return slint::LogicalPosition ({ p.x, p.y });
    }

    static slint::PointerEventButton toSlintButton (const juce::ModifierKeys& mods)
    {
        if (mods.isRightButtonDown()) return slint::PointerEventButton::Right;
        if (mods.isMiddleButtonDown()) return slint::PointerEventButton::Middle;
        return slint::PointerEventButton::Left;
    }

    static slint::SharedString toSlintKeyText (const juce::KeyPress& key)
    {
        // JUCE's key-code constants are `static const int` (not constexpr), so
        // they can't be used as case labels — use an if/else chain.
        using namespace slint::platform::key_codes;
        const int code = key.getKeyCode();
        if (code == juce::KeyPress::backspaceKey) return Backspace;
        if (code == juce::KeyPress::tabKey)       return Tab;
        if (code == juce::KeyPress::returnKey)    return Return;
        if (code == juce::KeyPress::escapeKey)    return Escape;
        if (code == juce::KeyPress::deleteKey)    return Delete;
        if (code == juce::KeyPress::upKey)        return UpArrow;
        if (code == juce::KeyPress::downKey)      return DownArrow;
        if (code == juce::KeyPress::leftKey)      return LeftArrow;
        if (code == juce::KeyPress::rightKey)     return RightArrow;
        if (code == juce::KeyPress::homeKey)      return Home;
        if (code == juce::KeyPress::endKey)       return End;
        if (code == juce::KeyPress::pageUpKey)    return PageUp;
        if (code == juce::KeyPress::pageDownKey)  return PageDown;
        auto ch = key.getTextCharacter();
        if (ch != 0)
            return slint::SharedString (juce::String::charToString (ch).toRawUTF8());
        return slint::SharedString {};
    }

    //==========================================================================
    void timerCallback() override
    {
        // Advance Slint timers/animations once per frame.
        slint::platform::update_timers_and_animations();

        const bool animating = (adapter_ != nullptr && adapter_->hasActiveAnimations());
        if (animating || needsRedraw_.load (std::memory_order_relaxed))
            repaint();
    }

    void ensureBuffer (int pw, int ph)
    {
        const std::size_t n = static_cast<std::size_t> (pw) * static_cast<std::size_t> (ph);
        if (pixels_.size() != n)
            pixels_.assign (n, slint::Rgb8Pixel { 0, 0, 0 });
        if (image_.getWidth() != pw || image_.getHeight() != ph)
            image_ = juce::Image (juce::Image::ARGB, pw, ph, false);
    }

    //==========================================================================
    JuceSlintWindowAdapter* adapter_ = nullptr;
    std::vector<slint::Rgb8Pixel> pixels_;
    juce::Image image_;
    slint::LogicalPosition lastPos_;
    float lastDispatchedScale_ = 0.0f;
    std::atomic<bool> needsRedraw_ { false };
};

} // namespace slint_juce
