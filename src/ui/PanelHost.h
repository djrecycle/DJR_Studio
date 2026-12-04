#pragma once

#include "PanelWindow.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace djr
{

/** Workspace that hosts the floating PanelWindows, keeps them inside its bounds
    and raises whichever one you click.
*/
class PanelHost final : public juce::Component
{
public:
    PanelHost();

    /** Adds a panel wrapping `content`. The host owns the window, not the content. */
    PanelWindow& addPanel(const juce::String& panelId,
                          const juce::String& title,
                          Icon icon,
                          juce::Component& content);

    PanelWindow* findPanel(const juce::String& panelId) const;
    juce::StringArray getPanelIds() const;

    bool isPanelOpen(const juce::String& panelId) const;
    void setPanelOpen(const juce::String& panelId, bool shouldBeOpen);
    void togglePanel(const juce::String& panelId);

    /** Supplies the tiling used by resetLayout() and on first show. It is
        asked to place only the open panels, side by side, never overlapping.
    */
    void setLayoutBuilder(std::function<void(PanelHost&, juce::Rectangle<int>)> builder);
    /** Tidies every open panel into place: none maximised or rolled up, none
        over another, the workspace filled.
    */
    void resetLayout();

    /** Whether opening or closing a panel tidies the others round it. On by
        default; the panels stay free to move and resize in between.
    */
    void setTidyOnOpenClose(bool shouldTidy) noexcept { tidyOnOpenClose = shouldTidy; }

    /** Pulls `bounds` onto an edge within reach: the workspace's, or another
        open panel's - flush beside it, a gap away, or lined up with it.
    */
    juce::Rectangle<int> snapPanelBounds(const PanelWindow& panel, juce::Rectangle<int> bounds,
                                         PanelWindow::SnapEdges edges) const;
    /** How close an edge has to come before it is pulled in. */
    static constexpr int snapReach = 10;

    /** Panel positions and states, for saving with the project. */
    juce::var getLayoutState() const;
    void applyLayoutState(const juce::var& state);

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& event) override;

    std::function<void()> onPanelStateChanged;

private:
    void keepPanelOnScreen(PanelWindow& panel);
    void notifyStateChanged();
    /** Stretches every panel's restored bounds from `layoutSize` to the host's
        current size, edges scaled rather than sizes so panels that touched
        keep touching.
    */
    void fitLayoutToHost();

    juce::OwnedArray<PanelWindow> panels;
    juce::StringArray panelIds;
    std::function<void(PanelHost&, juce::Rectangle<int>)> layoutBuilder;
    /** Until the user arranges a panel by hand, resizing the host re-tiles. */
    bool userArranged = false;
    bool applyingLayout = false;
    bool tidyOnOpenClose = true;
    /** The builder over the open panels, keeping maximised and rolled-up ones as they are. */
    void retileOpenPanels();
    /** The host size the current arrangement was made for. A user or restored
        layout is scaled from this when the window changes size, so it keeps
        filling the window instead of staying at the size it was made at.
    */
    juce::Rectangle<int> layoutSize;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PanelHost)
};

} // namespace djr
