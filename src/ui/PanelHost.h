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

    /** Shows `panel` in the workspace without making it part of the layout:
        not tiled, not saved with the project, not owned. For a plugin's
        window, which comes and goes with the plugin. It still snaps, comes
        forward when clicked and is kept on screen.
    */
    void addFloatingPanel(PanelWindow& panel);
    void removeFloatingPanel(PanelWindow& panel);
    int getNumFloatingPanels() const noexcept { return floatingPanels.size(); }
    juce::StringArray getPanelIds() const;

    bool isPanelOpen(const juce::String& panelId) const;
    void setPanelOpen(const juce::String& panelId, bool shouldBeOpen);
    void togglePanel(const juce::String& panelId);
    /** FL's F5/F8/F9: a panel that is open but has another over it is brought
        forward; one that is shown on top is closed; a closed one is opened. */
    void showOrHidePanel(const juce::String& panelId);
    /** Open, and some other open panel lies over part of it. */
    bool isPanelCovered(const juce::String& panelId) const;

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
    /** An edge a panel was just pulled onto, drawn while the drag lasts. */
    struct SnapGuide
    {
        bool vertical = true;   ///< a line at x = position, else at y = position
        int position = 0;
        juce::Range<int> span;  ///< how far along the other axis to draw it

        bool operator==(const SnapGuide& other) const noexcept
        {
            return vertical == other.vertical && position == other.position && span == other.span;
        }
    };

    /** Only edges of panels that face `bounds` - beside it, above or under
        it - pull; a panel far off along the other axis has nothing to line up
        with. `guides`, given, receives the edges that pulled.
    */
    juce::Rectangle<int> snapPanelBounds(const PanelWindow& panel, juce::Rectangle<int> bounds,
                                         PanelWindow::SnapEdges edges,
                                         juce::Array<SnapGuide>* guides = nullptr) const;
    /** How close an edge has to come before it is pulled in. 10 px was too
        little to feel: a normal drag went past before it took hold.
    */
    static constexpr int snapReach = 18;
    /** The guides of the drag in progress, empty when none is. */
    const juce::Array<SnapGuide>& getSnapGuides() const noexcept { return snapGuides; }

    /** Panel positions and states, for saving with the project. */
    juce::var getLayoutState() const;
    void applyLayoutState(const juce::var& state);

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;

    std::function<void()> onPanelStateChanged;

private:
    void keepPanelOnScreen(PanelWindow& panel);
    void showSnapGuides(const juce::Array<SnapGuide>& guides);
    juce::Rectangle<int> guideArea(const SnapGuide& guide) const;

    juce::Array<SnapGuide> snapGuides;
    void notifyStateChanged();
    /** Stretches every panel's restored bounds from `layoutSize` to the host's
        current size, edges scaled rather than sizes so panels that touched
        keep touching.
    */
    void fitLayoutToHost();

    juce::OwnedArray<PanelWindow> panels;
    juce::Array<PanelWindow*> floatingPanels;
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
