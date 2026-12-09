#include "PanelHost.h"

#include "Theme.h"

#include <cstdlib>
#include <vector>

namespace djr
{

namespace
{
    constexpr int minVisibleTitleWidth = 90;
}

PanelHost::PanelHost()
{
    setInterceptsMouseClicks(true, true);
}

PanelWindow& PanelHost::addPanel(const juce::String& panelId,
                                 const juce::String& title,
                                 Icon icon,
                                 juce::Component& content)
{
    auto* panel = panels.add(new PanelWindow(title, icon));
    panelIds.add(panelId);

    panel->setContent(&content);
    panel->onCloseRequested = [this, panelId] { setPanelOpen(panelId, false); };
    panel->onLayoutChanged = [this] (PanelWindow&)
    {
        if (! applyingLayout)
        {
            userArranged = true;
            layoutSize = getLocalBounds();
        }

        notifyStateChanged();
    };
    panel->onBroughtToFront = [] (PanelWindow& source) { source.toFront(false); };
    panel->onSnap = [this] (const PanelWindow& source, juce::Rectangle<int> bounds, PanelWindow::SnapEdges edges)
    {
        juce::Array<SnapGuide> found;
        const auto snapped = snapPanelBounds(source, bounds, edges, &found);
        showSnapGuides(found);
        return snapped;
    };
    panel->addMouseListener(this, true);

    addAndMakeVisible(panel);
    return *panel;
}

void PanelHost::addFloatingPanel(PanelWindow& panel)
{
    if (floatingPanels.contains(&panel))
        return;

    floatingPanels.add(&panel);
    panel.onBroughtToFront = [] (PanelWindow& source) { source.toFront(false); };
    panel.onSnap = [this] (const PanelWindow& source, juce::Rectangle<int> bounds, PanelWindow::SnapEdges edges)
    {
        juce::Array<SnapGuide> found;
        const auto snapped = snapPanelBounds(source, bounds, edges, &found);
        showSnapGuides(found);
        return snapped;
    };
    panel.addMouseListener(this, true);
    addAndMakeVisible(panel);
}

void PanelHost::removeFloatingPanel(PanelWindow& panel)
{
    if (! floatingPanels.contains(&panel))
        return;

    panel.removeMouseListener(this);
    panel.onSnap = nullptr;
    panel.onBroughtToFront = nullptr;
    floatingPanels.removeFirstMatchingValue(&panel);
    removeChildComponent(&panel);
    showSnapGuides({});
}

PanelWindow* PanelHost::findPanel(const juce::String& panelId) const
{
    const auto index = panelIds.indexOf(panelId);
    return juce::isPositiveAndBelow(index, panels.size()) ? panels[index] : nullptr;
}

juce::StringArray PanelHost::getPanelIds() const
{
    return panelIds;
}

bool PanelHost::isPanelOpen(const juce::String& panelId) const
{
    const auto* panel = findPanel(panelId);
    return panel != nullptr && panel->isVisible();
}

void PanelHost::setPanelOpen(const juce::String& panelId, bool shouldBeOpen)
{
    auto* panel = findPanel(panelId);
    if (panel == nullptr || panel->isVisible() == shouldBeOpen)
        return;

    panel->setVisible(shouldBeOpen);

    // The rest make room for it, or close up the room it leaves.
    if (tidyOnOpenClose)
        retileOpenPanels();

    if (shouldBeOpen)
    {
        if (panel->isMaximised() || panel->isRolledUp() || ! tidyOnOpenClose || ! layoutBuilder)
            keepPanelOnScreen(*panel);

        panel->toFront(false);
    }

    notifyStateChanged();
}

void PanelHost::togglePanel(const juce::String& panelId)
{
    setPanelOpen(panelId, ! isPanelOpen(panelId));
}

void PanelHost::showOrHidePanel(const juce::String& panelId)
{
    auto* panel = findPanel(panelId);

    if (panel == nullptr)
        return;

    if (! panel->isVisible())
    {
        setPanelOpen(panelId, true);
        panel->toFront(false);
        return;
    }

    if (isPanelCovered(panelId))
    {
        panel->toFront(false);
        return;
    }

    setPanelOpen(panelId, false);
}

bool PanelHost::isPanelCovered(const juce::String& panelId) const
{
    const auto* panel = findPanel(panelId);

    if (panel == nullptr || ! panel->isVisible())
        return false;

    // Children later in the list are drawn over earlier ones.
    const auto bounds = panel->getBounds();

    for (auto i = getIndexOfChildComponent(panel) + 1; i < getNumChildComponents(); ++i)
    {
        const auto* other = dynamic_cast<const PanelWindow*>(getChildComponent(i));

        if (other != nullptr && other->isVisible() && other->getBounds().intersects(bounds))
            return true;
    }

    return false;
}

void PanelHost::setLayoutBuilder(std::function<void(PanelHost&, juce::Rectangle<int>)> builder)
{
    layoutBuilder = std::move(builder);
}

void PanelHost::resetLayout()
{
    if (! layoutBuilder || getWidth() <= 0 || getHeight() <= 0)
        return;

    const juce::ScopedValueSetter<bool> guard(applyingLayout, true);

    for (auto* panel : panels)
    {
        panel->setMaximised(false);
        panel->setRolledUp(false);
    }

    layoutBuilder(*this, getLocalBounds());
    userArranged = false;
    layoutSize = getLocalBounds();
    notifyStateChanged();
}

void PanelHost::retileOpenPanels()
{
    if (! layoutBuilder || getWidth() <= 0 || getHeight() <= 0)
        return;

    const juce::ScopedValueSetter<bool> guard(applyingLayout, true);
    layoutBuilder(*this, getLocalBounds());
    userArranged = false;
    layoutSize = getLocalBounds();
}

juce::Rectangle<int> PanelHost::snapPanelBounds(const PanelWindow& panel, juce::Rectangle<int> bounds,
                                                PanelWindow::SnapEdges edges,
                                                juce::Array<SnapGuide>* guides) const
{
    // A line an edge can be pulled onto, and the stretch of the other axis
    // it belongs to - the workspace's full height, or the panel it came from.
    struct Line { int position; juce::Range<int> span; };
    std::vector<Line> xs { { 0, { 0, getHeight() } }, { getWidth(), { 0, getHeight() } } };
    std::vector<Line> ys { { 0, { 0, getWidth() } }, { getHeight(), { 0, getWidth() } } };

    const auto facing = [] (juce::Range<int> a, juce::Range<int> b)
    {
        return a.expanded(snapReach).intersects(b);
    };

    for (const auto* other : panels)
    {
        if (other == &panel || ! other->isVisible() || other->isMaximised())
            continue;

        const auto o = other->getBounds();
        const juce::Range<int> oy(o.getY(), o.getBottom()), ox(o.getX(), o.getRight());

        if (facing(oy, { bounds.getY(), bounds.getBottom() }))
            for (const auto x : { o.getX(), o.getRight(), o.getX() - Metrics::gap, o.getRight() + Metrics::gap })
                xs.push_back({ x, oy });

        if (facing(ox, { bounds.getX(), bounds.getRight() }))
            for (const auto y : { o.getY(), o.getBottom(), o.getY() - Metrics::gap, o.getBottom() + Metrics::gap })
                ys.push_back({ y, ox });
    }

    // The shortest pull onto a line within reach, and which line, or none.
    struct Pull { int delta = 0; const Line* line = nullptr; };
    const auto pull = [] (const std::vector<Line>& lines, int edge)
    {
        Pull best;
        auto bestDistance = snapReach + 1;

        for (const auto& line : lines)
        {
            const auto distance = std::abs(line.position - edge);

            if (distance < bestDistance)
            {
                bestDistance = distance;
                best = { line.position - edge, &line };
            }
        }

        return best;
    };

    const auto shorter = [] (Pull a, Pull b)
    {
        if (a.line == nullptr) return b;
        if (b.line == nullptr) return a;
        return std::abs(a.delta) <= std::abs(b.delta) ? a : b;
    };

    std::vector<std::pair<bool, Pull>> used;

    if (edges.moving)
    {
        const auto px = shorter(pull(xs, bounds.getX()), pull(xs, bounds.getRight()));
        const auto py = shorter(pull(ys, bounds.getY()), pull(ys, bounds.getBottom()));
        bounds.translate(px.delta, py.delta);
        used = { { true, px }, { false, py } };
    }
    else
    {
        const auto apply = [&] (bool stretched, bool vertical, int edge, auto setEdge)
        {
            if (! stretched)
                return;

            const auto p = pull(vertical ? xs : ys, edge);
            setEdge(edge + p.delta);
            used.push_back({ vertical, p });
        };

        apply(edges.left,   true,  bounds.getX(),      [&] (int v) { bounds.setLeft(v); });
        apply(edges.right,  true,  bounds.getRight(),  [&] (int v) { bounds.setRight(v); });
        apply(edges.top,    false, bounds.getY(),      [&] (int v) { bounds.setTop(v); });
        apply(edges.bottom, false, bounds.getBottom(), [&] (int v) { bounds.setBottom(v); });
    }

    if (guides != nullptr)
    {
        guides->clearQuick();

        for (const auto& [vertical, p] : used)
        {
            if (p.line == nullptr)
                continue;

            const juce::Range<int> own = vertical ? juce::Range<int>(bounds.getY(), bounds.getBottom())
                                                  : juce::Range<int>(bounds.getX(), bounds.getRight());
            guides->add({ vertical, p.line->position, own.getUnionWith(p.line->span) });
        }
    }

    return bounds;
}

void PanelHost::showSnapGuides(const juce::Array<SnapGuide>& guides)
{
    if (guides == snapGuides)
        return;

    // Only the strips the lines cover: repainting the whole host repaints
    // every panel in it, once per mouse move.
    for (const auto& guide : snapGuides)
        repaint(guideArea(guide));

    snapGuides = guides;

    for (const auto& guide : snapGuides)
        repaint(guideArea(guide));
}

juce::Rectangle<int> PanelHost::guideArea(const SnapGuide& guide) const
{
    constexpr int thickness = 2;
    const auto start = guide.span.getStart(), length = guide.span.getLength();

    return guide.vertical ? juce::Rectangle<int>(guide.position - thickness / 2, start, thickness, length)
                          : juce::Rectangle<int>(start, guide.position - thickness / 2, length, thickness);
}

void PanelHost::paintOverChildren(juce::Graphics& g)
{
    if (snapGuides.isEmpty())
        return;

    g.setColour(Theme::accent().withAlpha(0.85f));

    for (const auto& guide : snapGuides)
        g.fillRect(guideArea(guide));
}

void PanelHost::mouseUp(const juce::MouseEvent&)
{
    showSnapGuides({});
}

juce::var PanelHost::getLayoutState() const
{
    juce::Array<juce::var> entries;

    for (int i = 0; i < panels.size(); ++i)
    {
        const auto* panel = panels[i];

        if (panel == nullptr)
            continue;

        // Store the restored bounds, not the live ones: a maximised or rolled
        // up panel should come back to where it actually lives.
        const auto bounds = panel->getRestoredBounds();

        auto* object = new juce::DynamicObject();
        object->setProperty("id", panelIds[i]);
        object->setProperty("x", bounds.getX());
        object->setProperty("y", bounds.getY());
        object->setProperty("width", bounds.getWidth());
        object->setProperty("height", bounds.getHeight());
        object->setProperty("open", panel->isVisible());
        object->setProperty("rolledUp", panel->isRolledUp());
        object->setProperty("maximised", panel->isMaximised());
        // What window the bounds were made for, so they can be fitted to
        // whichever window the project is opened in.
        object->setProperty("hostWidth", getWidth());
        object->setProperty("hostHeight", getHeight());
        entries.add(object);
    }

    return entries;
}

void PanelHost::applyLayoutState(const juce::var& state)
{
    auto* entries = state.getArray();

    if (entries == nullptr || entries->isEmpty())
        return;

    const juce::ScopedValueSetter<bool> guard(applyingLayout, true);

    // The size of window this layout was made for: stored since the host size
    // was saved with it, otherwise read off the open panels' own extent.
    juce::Rectangle<int> savedFor;

    for (const auto& entry : *entries)
    {
        auto* object = entry.getDynamicObject();

        if (object == nullptr)
            continue;

        const auto hostWidth = static_cast<int>(object->getProperty("hostWidth"));
        const auto hostHeight = static_cast<int>(object->getProperty("hostHeight"));

        if (hostWidth > 0 && hostHeight > 0)
            savedFor = { hostWidth, hostHeight };
        else if (static_cast<bool>(object->getProperty("open")))
            savedFor = savedFor.getUnion({ 0, 0,
                                           static_cast<int>(object->getProperty("x")) + static_cast<int>(object->getProperty("width")),
                                           static_cast<int>(object->getProperty("y")) + static_cast<int>(object->getProperty("height")) });

        auto* panel = findPanel(object->getProperty("id").toString());

        if (panel == nullptr)
            continue;

        panel->setMaximised(false);
        panel->setRolledUp(false);

        const juce::Rectangle<int> bounds(static_cast<int>(object->getProperty("x")),
                                          static_cast<int>(object->getProperty("y")),
                                          juce::jmax(180, static_cast<int>(object->getProperty("width"))),
                                          juce::jmax(60, static_cast<int>(object->getProperty("height"))));

        panel->setRestoredBounds(bounds);
        panel->setVisible(static_cast<bool>(object->getProperty("open")));
        panel->setRolledUp(static_cast<bool>(object->getProperty("rolledUp")));
        panel->setMaximised(static_cast<bool>(object->getProperty("maximised")));
    }

    // A restored layout is the user's own arrangement, so stop auto re-tiling -
    // but fit it to this window rather than keep the size it was saved at.
    userArranged = true;
    layoutSize = savedFor;
    fitLayoutToHost();

    for (auto* panel : panels)
        if (! panel->isMaximised())
            keepPanelOnScreen(*panel);

    notifyStateChanged();
}

void PanelHost::fitLayoutToHost()
{
    const auto host = getLocalBounds();

    if (host.isEmpty() || layoutSize.isEmpty()
        || (layoutSize.getWidth() == host.getWidth() && layoutSize.getHeight() == host.getHeight()))
    {
        if (! host.isEmpty())
            layoutSize = host;

        return;
    }

    const auto sx = static_cast<double>(host.getWidth()) / layoutSize.getWidth();
    const auto sy = static_cast<double>(host.getHeight()) / layoutSize.getHeight();

    for (auto* panel : panels)
    {
        const auto restored = panel->getRestoredBounds();

        if (restored.isEmpty())
            continue;

        const auto left = juce::roundToInt(restored.getX() * sx);
        const auto right = juce::roundToInt(restored.getRight() * sx);
        const auto y0 = juce::roundToInt(restored.getY() * sy);
        const auto bottom = juce::roundToInt(restored.getBottom() * sy);
        const juce::Rectangle<int> scaled(left, y0, juce::jmax(180, right - left), juce::jmax(60, bottom - y0));

        panel->setRestoredBounds(scaled);

        if (panel->isMaximised())
            panel->setBounds(host);
        else if (panel->isRolledUp())
            panel->setBounds(scaled.withHeight(panel->getHeight()));
    }

    layoutSize = host;
}

void PanelHost::paint(juce::Graphics& g)
{
    g.fillAll(Theme::windowBackground());

    // Faint workspace grid, so an empty desktop still reads as a surface.
    g.setColour(Theme::outline().withAlpha(0.35f));

    for (int x = 24; x < getWidth(); x += 24)
        for (int y = 24; y < getHeight(); y += 24)
            g.fillRect(x, y, 1, 1);
}

void PanelHost::resized()
{
    if (getWidth() <= 0 || getHeight() <= 0)
        return;

    // Before the user has arranged anything, follow the host so the default
    // tiling always fits the real window instead of a stale startup size.
    if (! userArranged && layoutBuilder)
    {
        resetLayout();
        return;
    }

    fitLayoutToHost();

    for (auto* panel : panels)
    {
        if (panel->isMaximised())
            panel->setBounds(getLocalBounds());
        else
            keepPanelOnScreen(*panel);
    }

    for (auto* panel : floatingPanels)
    {
        if (panel->isMaximised())
            panel->setBounds(getLocalBounds());
        else
            keepPanelOnScreen(*panel);
    }
}

void PanelHost::mouseDown(const juce::MouseEvent& event)
{
    for (auto* panel : floatingPanels)
    {
        if (event.eventComponent == panel || panel->isParentOf(event.eventComponent))
        {
            panel->toFront(false);
            return;
        }
    }

    for (auto* panel : panels)
    {
        if (event.eventComponent == panel || panel->isParentOf(event.eventComponent))
        {
            panel->toFront(false);
            return;
        }
    }
}

void PanelHost::keepPanelOnScreen(PanelWindow& panel)
{
    auto bounds = panel.getBounds();

    if (! panel.isRolledUp())
        bounds.setSize(juce::jmin(bounds.getWidth(), juce::jmax(180, getWidth())),
                       juce::jmin(bounds.getHeight(), juce::jmax(60, getHeight())));

    bounds.setX(juce::jlimit(minVisibleTitleWidth - bounds.getWidth(),
                             juce::jmax(0, getWidth() - minVisibleTitleWidth),
                             bounds.getX()));
    bounds.setY(juce::jlimit(0, juce::jmax(0, getHeight() - Metrics::panelTitleHeight), bounds.getY()));

    panel.setBounds(bounds);

    if (! panel.isRolledUp())
        panel.setRestoredBounds(bounds);
}

void PanelHost::notifyStateChanged()
{
    if (onPanelStateChanged)
        onPanelStateChanged();
}

} // namespace djr
