#pragma once

#include "Icons.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace djr
{

/** FL Studio style floating panel: a compact title bar you can drag, resizable
    edges, and roll-up / maximise / close buttons.

    The panel does not own its content - the owner keeps the real view alive and
    hands it over with setContent().
*/
class PanelWindow final : public juce::Component
{
public:
    PanelWindow(const juce::String& panelTitle, Icon panelIcon);
    ~PanelWindow() override;

    void setContent(juce::Component* newContent);

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;

    /** Roll the panel up so only its title bar is left. */
    void setRolledUp(bool shouldRollUp);
    bool isRolledUp() const noexcept;

    /** Fill the whole workspace. */
    void setMaximised(bool shouldMaximise);
    bool isMaximised() const noexcept;

    void toggleRollUp();
    void toggleMaximise();

    /** Bounds the panel returns to when un-maximised / un-rolled. */
    void setRestoredBounds(juce::Rectangle<int> bounds);
    juce::Rectangle<int> getRestoredBounds() const noexcept;

    juce::Rectangle<int> getContentBounds() const;
    /** Sizes the panel so that its content gets `width` by `height`. */
    void setContentSize(int width, int height);
    /** The smallest the content may be dragged to. */
    void setMinimumContentSize(int width, int height);
    juce::String getPanelTitle() const;

    /** Which edges a drag is moving: all four when the whole panel moves,
        only the stretched ones when it is resized.
    */
    struct SnapEdges { bool top = false, left = false, bottom = false, right = false, moving = false; };
    /** Pulls bounds being dragged or resized onto nearby edges - the
        workspace's, the other panels' - like a magnet. Unset, nothing snaps.
    */
    std::function<juce::Rectangle<int>(const PanelWindow&, juce::Rectangle<int>, SnapEdges)> onSnap;

    std::function<void()> onCloseRequested;
    std::function<void(PanelWindow&)> onBroughtToFront;
    std::function<void(PanelWindow&)> onLayoutChanged;

private:
    class TitleButton final : public juce::Button
    {
    public:
        TitleButton(const juce::String& buttonName, Icon buttonIcon);
        void setIcon(Icon newIcon);
        void setDangerHover(bool shouldUseDanger);
        void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

    private:
        Icon icon;
        bool danger = false;
    };

    juce::Rectangle<int> getTitleBarBounds() const;
    void applyRestoredBounds();
    void notifyLayoutChanged();

    juce::String title;
    Icon icon;
    juce::Component* content = nullptr;

    TitleButton rollUpButton { "Gulung panel", Icon::minimise };
    TitleButton maximiseButton { "Perbesar penuh", Icon::restore };
    TitleButton closeButton { "Tutup panel", Icon::close };

    /** The resize border's limits, plus the magnet on the edges it stretches. */
    class SnappingConstrainer final : public juce::ComponentBoundsConstrainer
    {
    public:
        explicit SnappingConstrainer(PanelWindow& owner) : panel(owner) {}
        void checkBounds(juce::Rectangle<int>& bounds, const juce::Rectangle<int>& previous,
                         const juce::Rectangle<int>& limits, bool stretchingTop, bool stretchingLeft,
                         bool stretchingBottom, bool stretchingRight) override;

    private:
        PanelWindow& panel;
    };

    /** The resize border. Its top strip lies over the title bar, so a double
        click there still maximises - it used to fall into the border and be lost.
    */
    class BorderResizer final : public juce::ResizableBorderComponent
    {
    public:
        BorderResizer(PanelWindow& owner, juce::ComponentBoundsConstrainer* limits)
            : juce::ResizableBorderComponent(&owner, limits), panel(owner) {}
        void mouseDoubleClick(const juce::MouseEvent& event) override;

    private:
        PanelWindow& panel;
    };

    std::unique_ptr<BorderResizer> resizer;
    SnappingConstrainer constrainer { *this };
    juce::ComponentDragger dragger;

    juce::Rectangle<int> restoredBounds;
    bool rolledUp = false;
    bool maximised = false;
    bool draggingTitle = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PanelWindow)
};

/** True when `component` sits in a PanelWindow that another open panel, above
    it in the workspace, covers completely - a maximised playlist over the
    mixer, say. JUCE still paints a covered component whenever it asks for a
    repaint (and everything over it in that area with it), so timers that only
    animate - meters, playheads - should skip their repaint while this holds.
*/
bool isCoveredByPanelAbove(const juce::Component& component);

} // namespace djr
