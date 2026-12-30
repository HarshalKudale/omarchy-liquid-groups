// hyprliquid: floating windows that fuse into groups inside one liquid frame.

#define WLR_USE_UNSTABLE

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/config/ConfigValue.hpp>
#include <hyprland/src/config/supplementary/executor/Executor.hpp>
#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/ColorValue.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/ViewState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/LayerSurface.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/input/Keys.hpp>
#include <hyprland/src/ipc/s2/S2.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/space/Space.hpp>
#include <hyprland/src/layout/target/WindowTarget.hpp>
#include <hyprland/src/managers/SessionLockManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/pointer/cursor/CursorShapeOverrideController.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/state/MonitorState.hpp>

#include <GLES2/gl2ext.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <set>

#include "model.hpp"
#include "shaders.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

using namespace Render;
using namespace Render::GL;
using Desktop::View::IGeometric;

// Which source and Hyprland this was built from, so the loader can tell.
#ifndef LIQUID_BUILD
#define LIQUID_BUILD "dev"
#endif

static HANDLE           PHANDLE = nullptr;
static constexpr double SHADOW  = 48;

// ---------------------------------------------------------------- state

struct SConfig {
    SP<Config::Values::CIntValue>   padding, gap, rounding, snap, bar, barTextSize;
    SP<Config::Values::CFloatValue> opacity;
    SP<Config::Values::CColorValue> tint, barColor, barText;
    SP<Config::Values::CBoolValue>  closeGroup, single;
    SP<Config::Values::CStringValue> wallpaper, barFont;
};

struct SWin {
    PHLWINDOWREF w;
    SSpring      pad;
    bool         styled = false;
    CBox         reserved; // what decorations took when last looked at
    bool full = false; // fullscreen at the last tick
};

// The goo between a dragged window and the one it is close to.
struct SPull {
    PHLWINDOWREF        from, to, other; // `other` when it goes along two panes
    eSide               side = eSide::RIGHT; // of `to`
    SSpring             s;
    std::optional<CBox> edge; // where it would land, on its way there
};

struct SShape {
    CBox   box; // layout coordinates
    double r = 0, extra = 0;
};

// A group's titlebar.
struct SBar {
    CBox        box;
    int         group = 0, hover = -1, windows = 0;
    double      active = 0; // which of them, on its way there
    std::string title;
};

struct SBlob {
    std::vector<SBar>      bars;
    std::vector<PHLWINDOW> members;
    std::vector<SShape>    panes, bridges;
    std::optional<CBox>    handle, pull, mark, drop;
    double                 handleAlpha = 0, markAlpha = 0, dropAlpha = 0, focus = 0;
    CBox                   bounds;
    size_t                 hash = 0;
};

struct SGlass {
    GLuint                                tex[2] = {0, 0}, fbo[2] = {0, 0};
    int                                   w = 0, h = 0;
    WP<ITexture>                          source;
    std::chrono::steady_clock::time_point at;
    bool                                  ready = false;
};

struct SState {
    SConfig                              cfg;
    std::vector<PGroup>                  groups;
    std::map<Desktop::View::CWindow*, SWin> wins;
    std::vector<SPull>                   pulls;
    int                                  nextId     = 1, minimizes = 0;
    std::string                          shelved;

    std::vector<SBlob>                   blobs;
    std::map<int, SSpring>               groupFocus;
    std::map<int, double>                dots;
    std::map<int, CBox>                  marks; // around the active pane, from its group's corner

    std::weak_ptr<SNode>                 hover, sizing;
    SSpring                              handle;
    CBox                                 handleBox;
    bool                                 cursorSet = false;

    std::weak_ptr<SGroup>                barHover, barPress, barClicked;
    int                                  barButton = -1;
    bool                                 barDrag   = false, barTaken = false;
    std::chrono::steady_clock::time_point barClickedAt;
    std::map<int, std::pair<std::string, SP<ITexture>>> titles;

    PHLWINDOWREF                         dragged;
    eMouseBindMode                       dragMode = MBIND_INVALID;
    bool                                 torn = false, joining = false, busy = false, closing = false;

    std::chrono::steady_clock::time_point lastTick = std::chrono::steady_clock::now(), lastSize;

    std::vector<std::function<void()>>   later;
    UP<SEventLoopDoLaterLock>            laterLock;

    SP<CShader>                          liquid, down, downExt, blur;
    std::map<MONITORID, SGlass>          glass;
    CFunctionHook*                       closeHook = nullptr;
    SP<IPC::Socket1::SCommand>           command;
    std::vector<CHyprSignalListener>     listeners;
};

static std::unique_ptr<SState> S;

static void                    later(std::function<void()> fn) {
    S->later.push_back(std::move(fn));
    S->laterLock = g_pEventLoopManager->doLaterLock([] {
        if (!S)
            return;
        auto todo = std::move(S->later);
        S->later.clear();
        for (auto& f : todo)
            f();
    });
}

struct SBusy {
    bool old = S->busy;
    SBusy() {
        S->busy = true;
    }
    ~SBusy() {
        S->busy = old;
    }
};

// ---------------------------------------------------------------- windows

// Any but the special ones, whatever its layout: groups are made of what floats.
static bool liquidWorkspace(const PHLWORKSPACE& ws) {
    return ws && ws->type() == Workspace::eWorkspaceType::NORMAL;
}

static bool eligible(const PHLWINDOW& w) {
    if (!validMapped(w) || w->isHidden() || !w->isFloating() || (w->m_state & Desktop::View::WINDOW_STATE_PINNED))
        return false;
    const auto T = w->backend().traits();
    return !T.overrideRedirect && !T.modal && !T.suggestsNoBorder && !w->backend().parent();
}

static PGroup groupOf(const PHLWINDOW& w) {
    for (auto& g : S->groups)
        if (g->root->find(w))
            return g;
    return nullptr;
}

static bool liquid(const PHLWINDOW& w) {
    return eligible(w) && (liquidWorkspace(w->m_workspace) || groupOf(w));
}

static bool fullscreen(const PHLWINDOW& w) {
    return Fullscreen::controller()->isFullscreen(w);
}

// A pane is the window with its titlebar.
static CBox withBar(const PHLWINDOW& w, const CBox& inner) {
    return inner.copy().addExtents(w->getFullWindowReservedArea());
}

static CBox goalBox(const PHLWINDOW& w) {
    const auto T = w->layoutTarget();
    return withBar(w, T ? T->position() : w->geometricBox(IGeometric::GEOMETRIC_GOAL));
}

static double barHeight() {
    return std::max<double>(S->cfg.bar->value(), 0);
}

static CBox withTop(CBox b) {
    b.y -= barHeight();
    b.h += barHeight();
    return b;
}

// Where a group's panes go: under its titlebar.
static CBox inside(const PGroup& g) {
    return {g->box.x, g->box.y + barHeight(), g->box.w, g->box.h - barHeight()};
}

static CBox windowBox(const PHLWINDOW& w) {
    const auto T = w->layoutTarget();
    return T ? T->position() : w->geometricBox(IGeometric::GEOMETRIC_GOAL);
}

// The panes along the top of a group have its titlebar above them.
static CBox edged(const PHLWINDOW& w, const CBox& b) {
    const auto G = groupOf(w);
    if (!G)
        return b;
    return G->root->find(w)->box.y <= inside(G).y + 1 ? withTop(b) : b;
}

static CBox reservedOf(const PHLWINDOW& w) {
    const auto E = w->getFullWindowReservedArea();
    return {E.topLeft, E.bottomRight};
}

// A window in a group has no titlebar of its own. The tag is what a window rule
// for the titlebar plugin goes by.
static void bare(const PHLWINDOW& w, bool on) {
    const std::string TAG = "liquid-pane";
    on                    = on && barHeight() > 0;
    if (w->m_ruleApplicator->m_tagKeeper.isTagged(TAG) != on) {
        w->m_ruleApplicator->m_tagKeeper.applyTag((on ? "+" : "-") + TAG);
        w->m_ruleApplicator->propertiesChanged(Desktop::Rule::RULE_PROP_TAG);
        w->presentation().refreshValues();
        w->presentation().updateDecorations();
    }
    S->wins[w.get()].w        = w;
    S->wins[w.get()].reserved = reservedOf(w);
}

static CBox currentBox(const PHLWINDOW& w) {
    auto b = withBar(w, w->geometricBox(IGeometric::GEOMETRIC_CURRENT)).translate(w->presentation().floatingOffset());
    if (w->m_workspace)
        b.translate(w->m_workspace->m_renderOffset->value());
    return b;
}

static void place(const PHLWINDOW& w, const CBox& pane, bool warp) {
    const auto T = w->layoutTarget();
    if (!T || fullscreen(w))
        return;
    const auto E     = w->getFullWindowReservedArea();
    CBox       inner = {pane.pos() + E.topLeft, pane.size() - E.topLeft - E.bottomRight};
    inner.w          = std::max(inner.w, 40.0);
    inner.h          = std::max(inner.h, 40.0);
    inner.round();
    if (T->position() != inner) {
        // Through the layout: it notes the box, and goes back to it when the window
        // leaves fullscreen.
        if (T->space())
            g_layoutManager->setTargetGeom(inner, T);
        if (T->position() != inner)
            T->setPositionGlobal(inner);
        T->rememberFloatingSize(inner.size());
    }
    if (warp)
        T->warpPositionSize();
}

static CBox workArea(const PHLWINDOW& w) {
    const auto M = w->m_monitor.lock();
    if (!M)
        return {};
    return M->logicalBoxMinusReserved().copy().expand(-(S->cfg.padding->value() + 6.0));
}

// How small a window lets itself be made.
static Vector2D leastOf(const PHLWINDOW& w) {
    const auto T = w ? w->layoutTarget() : nullptr;
    const auto M = T ? T->minSize() : std::nullopt;
    return M ? Vector2D{std::ceil(std::max(M->x, 0.0)), std::ceil(std::max(M->y, 0.0))} : Vector2D{};
}

static Vector2D measure(SNode& n, double gap) {
    if (n.leaf()) {
        const auto W = n.window.lock();
        n.least      = leastOf(W);
        if (W) {
            const auto E = W->getFullWindowReservedArea();
            n.least      = n.least + E.topLeft + E.bottomRight;
        }
        return n.least;
    }
    const auto A = measure(*n.a, gap), B = measure(*n.b, gap);
    n.least = n.horizontal ? Vector2D{A.x + gap + B.x, std::max(A.y, B.y)} : Vector2D{std::max(A.x, B.x), A.y + gap + B.y};
    return n.least;
}

// A pane smaller than its window allows would have the window grow back over
// the others, so the group gets longer first. Its titlebar stays in reach.
static void makeRoom(const PGroup& g) {
    const auto     NEED = measure(*g->root, S->cfg.gap->value()) + Vector2D{0.0, barHeight()};
    const auto     WINS = g->root->windows();
    const CBox     A    = WINS.empty() ? CBox{} : workArea(WINS[0]);
    auto           axis = [](double& pos, double& size, double need, double from, double room) {
        if (size >= need)
            return;
        size = need;
        if (room > 1 && pos + size > from + room)
            pos = std::max(std::min(pos, from), from + room - size);
    };
    axis(g->box.x, g->box.w, NEED.x, A.x, A.w);
    axis(g->box.y, g->box.h, NEED.y, A.y, A.h);
}

static void applyGroup(const PGroup& g, bool warp, const PHLWINDOW& skip = nullptr) {
    SBusy b;
    g->box.round();
    for (auto& w : g->root->windows())
        bare(w, true);
    makeRoom(g);
    g->root->layout(inside(g), S->cfg.gap->value());
    g->root->each([&](SNode& n) {
        if (n.leaf())
            if (auto w = n.window.lock(); w && w != skip)
                place(w, n.box, warp);
    });
}

static void fitTo(CBox& b, const CBox& area) {
    if (area.w < 1 || area.h < 1)
        return;
    b.w = std::min(b.w, area.w);
    b.h = std::min(b.h, area.h);
    b.x = std::clamp(b.x, area.x, area.x + area.w - b.w);
    b.y = std::clamp(b.y, area.y, area.y + area.h - b.h);
}

static void style(const PHLWINDOW& w, bool on) {
    auto& st = S->wins[w.get()];
    st.w     = w;
    if (st.styled == on)
        return;
    st.styled = on;

    using namespace Desktop::Types;
    auto& R = *w->m_ruleApplicator;
    if (on) {
        R.rounding().set(S->cfg.rounding->value(), PRIORITY_SET_PROP);
        R.borderSize().set(0, PRIORITY_SET_PROP);
        R.noShadow().set(true, PRIORITY_SET_PROP);
    } else {
        R.rounding().unset(PRIORITY_SET_PROP);
        R.borderSize().unset(PRIORITY_SET_PROP);
        R.noShadow().unset(PRIORITY_SET_PROP);
    }
    w->presentation().invalidateBorderSize();
    w->presentation().updateDecorations();
    g_pHyprRenderer->damageWindow(w);
}

// ---------------------------------------------------------------- groups

static void forget(const PGroup& g) {
    std::erase(S->groups, g);
    S->groupFocus.erase(g->id);
    S->marks.erase(g->id);
    S->dots.erase(g->id);
    S->titles.erase(g->id);
}

// Every window is on its own again, where it stands, with its own titlebar.
static void dropGroup(const PGroup& g) {
    std::vector<std::pair<PHLWINDOW, CBox>> out;
    g->root->each([&](SNode& n) {
        if (const auto w = n.leaf() ? n.window.lock() : nullptr; validMapped(w))
            out.emplace_back(w, n.box.y <= inside(g).y + 1 ? withTop(n.box) : n.box);
    });
    forget(g);
    SBusy busy;
    for (auto& [w, box] : out) {
        bare(w, false);
        if (w->isFloating())
            place(w, box, false);
    }
}

// How long a row or column is, by the sizes its parts have now.
static double extent(const SNode& n, bool horizontal, double gap) {
    if (!n.leaf() && n.horizontal == horizontal)
        return extent(*n.a, horizontal, gap) + gap + extent(*n.b, horizontal, gap);
    return horizontal ? n.box.w : n.box.h;
}

// Sets the splits of a row or column so that its parts keep their sizes.
static void keepSizes(SNode& n, bool horizontal, double gap) {
    if (n.leaf() || n.horizontal != horizontal)
        return;
    const double A = extent(*n.a, horizontal, gap), B = extent(*n.b, horizontal, gap);
    n.ratio = A / (A + B);
    keepSizes(*n.a, horizontal, gap);
    keepSizes(*n.b, horizontal, gap);
}

// Take a pane out. What stays keeps its size, so the group gets smaller by the
// pane. Only where that would leave a hole, beside something as long as the two
// were, does the neighbour it shared that room with have it back.
static void removeNode(const PGroup& G, SNode* n) {
    auto p = n->parent;
    if (!p) {
        dropGroup(G);
        return;
    }

    const double GAP = S->cfg.gap->value();
    const bool   H   = p->horizontal;
    const CBox   OUT = n->box, IN = inside(G);
    SNode*       run = p;
    while (run->parent && run->parent->horizontal == H)
        run = run->parent;
    const bool  SHRINK = !run->parent;

    const PNode HOLD = p->a.get() == n ? p->a : p->b; // alive until we return
    const PNode KEEP = p->a.get() == n ? p->b : p->a;
    const PNode ROOT = G->root;
    KEEP->parent     = p->parent;
    if (auto gp = p->parent)
        (gp->a.get() == p ? gp->a : gp->b) = KEEP;
    else
        G->root = KEEP;

    if (SHRINK) {
        keepSizes(*G->root, H, GAP);
        const double BY = (H ? OUT.w : OUT.h) + GAP;
        (H ? G->box.w : G->box.h) -= BY;
        if (H ? OUT.x <= IN.x + 1 : OUT.y <= IN.y + 1)
            (H ? G->box.x : G->box.y) += BY;
        G->restore.reset();
    }

    if (G->root->leaf()) {
        dropGroup(G);
        return;
    }
    applyGroup(G, false);
}

static void removeWindow(const PHLWINDOW& w) {
    const auto G = groupOf(w);
    if (!G)
        return;
    if (validMapped(w) && G->root->find(w)->parent)
        bare(w, false);
    removeNode(G, G->root->find(w));
}

static PNode leafFor(const PHLWINDOW& w) {
    auto n    = std::make_shared<SNode>();
    n->window = w;
    n->box    = goalBox(w);
    return n;
}

static double sideOf(const CBox& b, eSide s) {
    return s == eSide::LEFT ? b.x : s == eSide::RIGHT ? b.x + b.w : s == eSide::TOP ? b.y : b.y + b.h;
}

// Columns next to each other, or rows, however the tree holds them: a, b and c
// are three in a row both as (a b) c and as a (b c).
struct SSpan {
    SNode*             run = nullptr;
    std::vector<PNode> items;
    size_t             at    = 0;     // this one and the next
    bool               whole = false; // or all of the group
};

static void flatten(const SNode& run, bool horizontal, std::vector<PNode>& out) {
    for (auto& n : {run.a, run.b}) {
        if (!n->leaf() && n->horizontal == horizontal)
            flatten(*n, horizontal, out);
        else
            out.push_back(n);
    }
}

// What a drop on this side goes along: with `other` the pane past the seam, the
// two columns there, with `other` the pane itself, the whole side of the group.
static std::optional<SSpan> spanOf(const PGroup& g, const PHLWINDOW& to, const PHLWINDOW& other, eSide side) {
    if (!g || !to || !other || !g->root->find(to) || !g->root->find(other))
        return std::nullopt;
    SSpan        out;
    SNode* const LEAF = g->root->find(to);
    const auto   ENDS = [&](SNode* n) { return std::abs(sideOf(n->box, side) - sideOf(LEAF->box, side)) < 1.5; };
    if (to == other) {
        out.run   = g->root.get();
        out.whole = true;
        return ENDS(out.run) && out.run != LEAF ? std::optional{out} : std::nullopt;
    }
    const bool H = !sideHorizontal(side);
    out.run      = LEAF;
    while (out.run && !out.run->find(other))
        out.run = out.run->parent;
    if (!out.run || out.run->horizontal != H)
        return std::nullopt;
    while (out.run->parent && out.run->parent->horizontal == H)
        out.run = out.run->parent;
    if (!ENDS(out.run))
        return std::nullopt;
    flatten(*out.run, H, out.items);
    for (size_t i = 0; i + 1 < out.items.size(); i++) {
        auto &x = *out.items[i], &y = *out.items[i + 1];
        if ((x.find(to) && y.find(other)) || (x.find(other) && y.find(to))) {
            out.at = i;
            return out;
        }
    }
    return std::nullopt;
}

// Makes the two one part of the tree, with everything staying where it is.
static SNode* gather(const SSpan& s, double gap) {
    if (s.whole || s.items.size() == 2)
        return s.run;
    const bool H    = s.run->horizontal;
    auto       size = [H](const PNode& n) { return H ? n->box.w : n->box.h; };
    auto       join = [&](SNode& n, const PNode& a, const PNode& b) {
        n.horizontal = H;
        n.a          = a;
        n.b          = b;
        n.ratio      = size(a) / (size(a) + size(b));
        a->parent = b->parent = &n;
        const CBox A = a->box, B = b->box;
        n.box = H ? CBox{A.x, A.y, A.w + gap + B.w, A.h} : CBox{A.x, A.y, A.w, A.h + gap + B.h};
    };
    auto items = s.items;
    auto pair  = std::make_shared<SNode>();
    join(*pair, items[s.at], items[s.at + 1]);
    items[s.at] = pair;
    items.erase(items.begin() + s.at + 1);
    while (items.size() > 2) {
        auto rest = std::make_shared<SNode>();
        join(*rest, items[items.size() - 2], items.back());
        items.pop_back();
        items.back() = rest;
    }
    join(*s.run, items[0], items[1]);
    return pair.get();
}

static bool merge(const PHLWINDOW& from, const PHLWINDOW& to, eSide side, const PHLWINDOW& other = nullptr) {
    if (!from || !to || from == to || !eligible(from) || !eligible(to) || fullscreen(from) || fullscreen(to))
        return false;

    auto src = groupOf(from), dst = groupOf(to);
    if (src && src == dst)
        return false;

    const int COUNT = (src ? src->root->windows().size() : 1) + (dst ? dst->root->windows().size() : 1);
    if (COUNT > MAX_PANES)
        return false;

    PNode      add    = src ? src->root : leafFor(from);
    const CBox ADDBOX = src ? inside(src) : windowBox(from);
    if (src)
        forget(src);

    if (!dst) {
        dst       = std::make_shared<SGroup>();
        dst->id   = S->nextId++;
        dst->root = leafFor(to);
        dst->box  = withTop(windowBox(to));
        S->groups.push_back(dst);
    }
    dst->restore.reset();
    dst->active = from;
    dst->root->layout(inside(dst), S->cfg.gap->value());

    const double GAP   = S->cfg.gap->value();
    const bool   H     = sideHorizontal(side);
    const bool   FIRST = side == eSide::LEFT || side == eSide::TOP;
    const auto   SPAN  = spanOf(dst, to, other, side);
    SNode*       leaf  = SPAN ? gather(*SPAN, GAP) : dst->root->find(to);
    const CBox   L = leaf->box, B = inside(dst);

    // Along a whole edge of the group it makes the group longer. Anywhere else it
    // shares the room of what it was dropped against. Its own size has no say.
    const bool OUTSIDE = side == eSide::LEFT ? L.x <= B.x + 1 :
        side == eSide::RIGHT                 ? L.x + L.w >= B.x + B.w - 1 :
        side == eSide::TOP                   ? L.y <= B.y + 1 :
                                               L.y + L.h >= B.y + B.h - 1;
    const bool   EXTEND = OUTSIDE && (H ? L.h >= B.h - 1 : L.w >= B.w - 1);

    auto         split = std::make_shared<SNode>();
    split->horizontal  = H;

    if (EXTEND) {
        // The group stays where it is, and what is added takes the room there is
        // next to it. Where that is next to none, the group gives up some.
        const CBox   A     = workArea(to);
        const double FULL  = H ? A.w : A.h;
        const double ROOM  = FULL < 1 ? 1e9 :
             side == eSide::LEFT          ? dst->box.x - A.x - GAP :
             side == eSide::RIGHT         ? A.x + A.w - dst->box.x - dst->box.w - GAP :
             side == eSide::TOP           ? dst->box.y - A.y - GAP :
                                            A.y + A.h - dst->box.y - dst->box.h - GAP;
        const auto   NEEDA = measure(*add, GAP), NEEDB = measure(*dst->root, GAP);
        const double WANT = H ? ADDBOX.w : ADDBOX.h, WAS = H ? B.w : B.h;
        const double LEAST = std::max(H ? NEEDA.x : NEEDA.y, std::min(WANT, FULL / 4));
        const double NEW   = std::round(std::max(LEAST, std::min(WANT, ROOM)));
        const double FLOOR = std::min(WAS, std::max(H ? NEEDB.x : NEEDB.y, 120.0));
        const double GIVE  = std::clamp(NEW - ROOM, 0.0, WAS - FLOOR);
        const double OLD   = WAS - GIVE;
        split->ratio = FIRST ? NEW / (OLD + NEW) : OLD / (OLD + NEW);
        split->a     = FIRST ? add : dst->root;
        split->b     = FIRST ? dst->root : add;
        dst->root    = split;
        (H ? dst->box.w : dst->box.h) += NEW + GAP - GIVE;
        if (FIRST)
            (H ? dst->box.x : dst->box.y) -= NEW + GAP - GIVE;
        // Not even then: only now does it move.
        if (NEW - ROOM > GIVE + 1) {
            double& pos = H ? dst->box.x : dst->box.y;
            const double LOW = H ? A.x : A.y;
            pos              = std::max(LOW, std::min(pos, LOW + FULL - (H ? dst->box.w : dst->box.h)));
        }
    } else {
        PNode self = leaf->parent ? (leaf->parent->a.get() == leaf ? leaf->parent->a : leaf->parent->b) : dst->root;
        split->parent = leaf->parent;
        if (leaf->parent)
            (leaf->parent->a.get() == leaf ? leaf->parent->a : leaf->parent->b) = split;
        else
            dst->root = split;
        split->a = FIRST ? add : self;
        split->b = FIRST ? self : add;
    }
    split->a->parent = split->b->parent = split.get();

    if (from->m_workspace != to->m_workspace && to->m_workspace)
        for (auto& w : add->windows())
            w->layoutTarget()->assignToSpace(to->m_workspace->space());

    applyGroup(dst, false);
    return true;
}

static bool eject(const PHLWINDOW& w) {
    const auto G = groupOf(w);
    if (!G)
        return false;
    const CBox GB = G->box;
    removeWindow(w);
    CBox b = goalBox(w); // with its own titlebar now, on top of the size it had

    // Out through the nearest side of the group, if there is room on it.
    const auto   A   = workArea(w);
    const double OUT = S->cfg.snap->value() + 24;
    const double L = b.x - GB.x, R = GB.x + GB.w - b.x - b.w, T = b.y - GB.y, D = GB.y + GB.h - b.y - b.h;
    const double M = std::min({L, R, T, D});
    if (M == R)
        b.x += OUT;
    else if (M == L)
        b.x -= OUT;
    else if (M == D)
        b.y += OUT;
    else
        b.y -= OUT;
    fitTo(b, A);
    SBusy busy;
    place(w, b, false);
    Desktop::windowState()->raise(w);
    return true;
}

// A member was moved or resized by something else: a drag, a key, a script.
// Moving it moves the group. Resizing it moves the divider on that side, or the
// group's own edge.
static void adopt(const PHLWINDOW& w, bool warp) {
    const auto G = groupOf(w);
    if (!G || fullscreen(w))
        return;
    SNode*       n   = G->root->find(w);
    const CBox   NOW = goalBox(w), WAS = n->box;
    double       L = NOW.x - WAS.x, R = NOW.x + NOW.w - WAS.x - WAS.w, T = NOW.y - WAS.y, B = NOW.y + NOW.h - WAS.y - WAS.h;

    // It only grew to the least it takes, about its middle. That is no reason to
    // go anywhere: the group makes room and puts it back.
    const auto LEAST = leastOf(w);
    const bool GREWX = L < 0 && R > 0 && std::abs(L + R) < 2.5 && std::abs(windowBox(w).w - LEAST.x) < 1.5;
    const bool GREWY = T < 0 && B > 0 && std::abs(T + B) < 2.5 && std::abs(windowBox(w).h - LEAST.y) < 1.5;
    if (GREWX)
        L = R = 0;
    if (GREWY)
        T = B = 0;
    if ((GREWX || GREWY) && std::max({std::abs(L), std::abs(R), std::abs(T), std::abs(B)}) < 1.5) {
        applyGroup(G, warp);
        return;
    }
    if (std::abs(L) < 1.5 && std::abs(R) < 1.5 && std::abs(T) < 1.5 && std::abs(B) < 1.5)
        return;

    G->restore.reset();

    const double GAP = S->cfg.gap->value(), MIN = 120;

    auto         axis = [&](bool h, double lo, double hi) {
        double& pos  = h ? G->box.x : G->box.y;
        double& size = h ? G->box.w : G->box.h;
        if (std::abs(lo - hi) < 1.5) {
            pos += lo;
            return;
        }
        auto edge = [&](bool high, double by) {
            if (std::abs(by) < 1)
                return;
            for (SNode *c = n, *p = n->parent; p; c = p, p = p->parent) {
                if (p->horizontal != h || (p->a.get() == c) != high)
                    continue;
                const double SPAN  = (h ? p->box.w : p->box.h) - GAP;
                const double FIRST = std::clamp((h ? p->a->box.w : p->a->box.h) + by, std::min(MIN, SPAN / 2), std::max(SPAN - MIN, SPAN / 2));
                p->ratio           = FIRST / SPAN;
                return;
            }
            const double FLOOR = std::max(2 * MIN, h ? G->root->least.x : G->root->least.y + barHeight());
            const double TO    = std::max(high ? size + by : size - by, std::min(size, FLOOR));
            if (!high)
                pos += size - TO;
            size = TO;
        };
        edge(false, lo);
        edge(true, hi);
    };
    axis(true, L, R);
    axis(false, T, B);
    applyGroup(G, warp, nullptr);
}

static bool toggleSplit(const PHLWINDOW& w) {
    const auto G = groupOf(w);
    if (!G)
        return false;
    auto n = G->root->find(w);
    if (!n->parent)
        return false;
    n->parent->horizontal = !n->parent->horizontal;
    applyGroup(G, false);
    return true;
}

// ---------------------------------------------------------------- dragging

static double overlap(double a0, double a1, double b0, double b1) {
    return std::min(a1, b1) - std::max(a0, b0);
}

struct SNear {
    PHLWINDOW to, other; // the pane, and what spanOf() makes of it
    eSide     side = eSide::RIGHT;
    double    gap  = 1e9;
};

// Which pane a window lands on is up to where the pointer is, not how large the
// window is. At the seam between two columns it lands along both, at an end of
// the group along all.
static SNear nearest(const PHLWINDOW& w, const CBox& box, const Vector2D& pointer, double reach, std::optional<eSide> only = std::nullopt) {
    SNear        best;
    const auto   MINE = groupOf(w);
    const double GAP  = S->cfg.gap->value();
    for (auto& o : Desktop::windowState()->windows()) {
        if (o == w || o->m_workspace != w->m_workspace || !liquid(o) || fullscreen(o))
            continue;
        const auto OG = groupOf(o);
        if (OG && OG == MINE)
            continue;
        const CBox P = goalBox(o), T = edged(o, P), BODY = OG ? OG->box : P;
        auto       consider = [&](eSide s, double gap) {
            if ((only && *only != s) || gap < -reach * 0.6 || gap > reach || std::abs(gap) >= std::abs(best.gap))
                return;
            // Along the edge: x for a drop above or below, y for one beside.
            const bool   X = !sideHorizontal(s);
            const double B0 = X ? BODY.x : BODY.y, B1 = B0 + (X ? BODY.w : BODY.h);
            const double T0 = X ? T.x : T.y, T1 = T0 + (X ? T.w : T.h);
            const double W0 = X ? box.x : box.y, W1 = W0 + (X ? box.w : box.h);
            if (overlap(W0, W1, B0, B1) < (only ? 1.0 : std::min(W1 - W0, B1 - B0) * 0.3))
                return;
            const double AT = std::clamp(X ? pointer.x : pointer.y, B0 + 1, B1 - 1);
            if (AT < T0 - GAP / 2 || AT > T1 + GAP / 2)
                return;
            best = {o, nullptr, s, gap};
            if (!OG || only)
                return;
            const double NEAR = GAP / 2 + std::clamp((T1 - T0) * 0.15, 20.0, 56.0);
            // Either end of the group is for all of it.
            if ((AT < B0 + NEAR || AT > B1 - NEAR) && spanOf(OG, o, o, s)) {
                best.other = o;
                return;
            }
            for (auto& m : OG->root->windows()) {
                if (m == o)
                    continue;
                const CBox   M  = edged(m, goalBox(m));
                const double M0 = X ? M.x : M.y, M1 = M0 + (X ? M.w : M.h);
                const bool   PAST = (std::abs(M0 - T1 - GAP) < 3 && AT > T1 - NEAR) || (std::abs(T0 - M1 - GAP) < 3 && AT < T0 + NEAR);
                if (PAST && std::abs(sideOf(M, s) - sideOf(T, s)) < 1.5 && spanOf(OG, o, m, s)) {
                    best.other = m;
                    return;
                }
            }
        };
        consider(eSide::RIGHT, box.x - T.x - T.w);
        consider(eSide::LEFT, T.x - box.x - box.w);
        consider(eSide::BOTTOM, box.y - T.y - T.h);
        consider(eSide::TOP, T.y - box.y - box.h);
    }
    return best;
}

static double pullGoal(double gap) {
    const double REACH = S->cfg.snap->value();
    return std::clamp(1.15 * (1.0 - std::max(gap - S->cfg.gap->value(), 0.0) / REACH), 0.0, 1.0);
}

// The keys that make a drag join and part windows. Without them it only moves.
static bool joinKeys() {
    const auto MODS = g_pInputManager->getModsFromAllKBs();
    return (MODS & Input::HL_MODIFIER_SHIFT) && (MODS & Input::HL_MODIFIER_META);
}

static void onDragMotion() {
    const auto& C = g_layoutManager->dragController();
    const auto  T = C->target();
    const auto  w = T ? T->window() : nullptr;
    if (!w || !C->dragThresholdReached())
        return;

    const bool FRESH = S->dragged.lock() != w;
    S->dragged       = w;
    S->dragMode      = C->mode();

    if (S->dragMode != MBIND_MOVE) {
        adopt(w, true);
        return;
    }

    if (FRESH) {
        S->torn    = false;
        S->joining = false;
        if (groupOf(w) && !S->barDrag && joinKeys()) {
            removeWindow(w);
            S->torn = true;
        }
    }

    adopt(w, true);

    // Once is enough, so the keys may be let go before the button.
    S->joining = S->joining || joinKeys();
    if (!S->joining || !liquid(w))
        return;

    const auto   G     = groupOf(w);
    const double REACH = S->cfg.snap->value();
    auto         near  = nearest(w, G ? G->box : goalBox(w), g_pInputManager->getMouseCoordsInternal(), REACH);

    // Fresh out of a group it is still next to it: let it get away first.
    if (S->torn) {
        if (near.to && near.gap < REACH * 0.6)
            near = {};
        else
            S->torn = false;
    }

    // Along the same side of the same body the goo slides over.
    for (auto& p : S->pulls)
        if (const auto T = p.to.lock(); near.to && T && p.from.lock() == w && p.side == near.side && p.s.goal > 0 && groupOf(T) && groupOf(T) == groupOf(near.to)) {
            p.to    = near.to;
            p.other = near.other;
        }

    bool have = false;
    for (auto& p : S->pulls) {
        const bool SAME = near.to && p.from.lock() == w && p.to.lock() == near.to && p.side == near.side;
        p.s.goal        = SAME ? pullGoal(near.gap) : 0;
        have |= SAME;
    }
    if (near.to && !have) {
        SPull p{w, near.to, near.other, near.side, {}, {}};
        p.s.goal = pullGoal(near.gap);
        S->pulls.push_back(p);
    }
}

static void onDragEnd() {
    const auto w    = S->dragged.lock();
    const auto MODE = S->dragMode;
    S->dragged.reset();
    S->dragMode = MBIND_INVALID;
    S->torn     = false;
    if (!w)
        return;

    // The controller is still unwinding.
    later([ref = PHLWINDOWREF{w}, MODE] {
        const auto w = ref.lock();
        SPull      best;
        for (auto& p : S->pulls) {
            if (MODE == MBIND_MOVE && p.from.lock() == w && p.s.goal > best.s.goal)
                best = p;
            p.s.goal = 0;
        }
        if (!validMapped(w) || !w->isFloating())
            return;
        // Joined up means joined: the same point where the neck closes.
        if (best.s.goal >= 0.55 && merge(w, best.to.lock(), best.side, best.other.lock()))
            std::erase_if(S->pulls, [&](const auto& p) { return p.from.lock() == w; });
    });
}

// ---------------------------------------------------------------- divider

// The group under the pointer, with nothing else in the way.
static PGroup groupAt(const Vector2D& pos) {
    if (S->groups.empty() || g_pSessionLockManager->isSessionLocked())
        return nullptr;
    const auto M = State::monitorState()->query().vec(pos).run();
    if (!M)
        return nullptr;
    const auto  ON = M->m_activeSpecialWorkspace ? M->m_activeSpecialWorkspace : M->m_activeWorkspace;
    const auto& Z  = Desktop::windowState()->windows();
    PGroup      hit;
    for (auto it = Z.rbegin(); it != Z.rend(); ++it) {
        const auto& w = *it;
        if (!w->mapped() || w->isHidden() || !w->isFloating() || (w->m_workspace != ON && !(w->m_state & Desktop::View::WINDOW_STATE_PINNED)))
            continue;
        const auto G = groupOf(w);
        if (!(G ? G->box : goalBox(w)).containsPoint(pos))
            continue;
        hit = G;
        break;
    }
    if (!hit || std::ranges::any_of(hit->root->windows(), fullscreen))
        return nullptr;
    Vector2D local;
    PHLLS    ls;
    for (int layer : {3, 2})
        if (Desktop::viewState()->hitTest().layerSurfaceAt(pos, &M->m_layerSurfaceLayers[layer], &local, &ls))
            return nullptr;
    return hit;
}

static std::shared_ptr<SNode> dividerAt(const PGroup& g, const Vector2D& pos) {
    if (!g)
        return nullptr;
    std::shared_ptr<SNode>                             hit;
    std::function<void(const std::shared_ptr<SNode>&)> walk = [&](const std::shared_ptr<SNode>& n) {
        if (n->leaf())
            return;
        if (n->gapBox().expand(1).containsPoint(pos))
            hit = n;
        walk(n->a);
        walk(n->b);
    };
    walk(g->root);
    return hit;
}

static void setHover(const std::shared_ptr<SNode>& n) {
    using namespace Pointer::Cursor;
    if (n) {
        overrideController->setOverride(n->horizontal ? "col-resize" : "row-resize", CURSOR_OVERRIDE_WINDOW_EDGE);
        S->cursorSet = true;
    } else if (S->cursorSet) {
        overrideController->unsetOverride(CURSOR_OVERRIDE_WINDOW_EDGE);
        S->cursorSet = false;
    }
    if (S->hover.lock() == n)
        return;
    S->hover       = n;
    S->handle.goal = n ? 1 : 0;
    if (n)
        g_pHyprRenderer->damageBox(n->box);
    else
        g_pHyprRenderer->damageBox(S->handleBox.copy().expand(4));
}

// ---------------------------------------------------------------- titlebar

// From the right, spaced as the titlebars of single windows have them.
enum eButton { CLOSE, MAXIMIZE, MINIMIZE, BUTTONS };

static bool onBar(const PGroup& g, const Vector2D& pos) {
    return g && pos.y < g->box.y + barHeight();
}

static int buttonAt(const PGroup& g, const Vector2D& pos) {
    const double FROM = g->box.x + g->box.w - 14 - pos.x;
    const int    I    = static_cast<int>(std::floor(FROM / 28));
    return FROM >= 0 && I < BUTTONS ? I : -1;
}

static void setBarHover(const PGroup& g, int button) {
    using namespace Pointer::Cursor;
    if (g && !S->cursorSet) {
        overrideController->setOverride("default", CURSOR_OVERRIDE_WINDOW_EDGE);
        S->cursorSet = true;
    }
    if (S->barHover.lock() == g && S->barButton == button)
        return;
    for (auto& o : {S->barHover.lock(), g})
        if (o)
            g_pHyprRenderer->damageBox(CBox{o->box.x, o->box.y, o->box.w, barHeight()});
    S->barHover  = g;
    S->barButton = button;
}

static PHLWINDOW activeOf(const PGroup& g) {
    const auto w = g->active.lock();
    return w && g->root->find(w) ? w : g->root->windows().front();
}

static void toggleMaximize(const PGroup& g) {
    if (g->restore) {
        g->box = *g->restore;
        g->restore.reset();
    } else {
        g->restore = g->box;
        g->box     = workArea(activeOf(g));
    }
    applyGroup(g, false);
}

static void pressBar(const PGroup& g, const Vector2D& pos, bool dragOnly) {
    const auto NOW    = std::chrono::steady_clock::now();
    const auto w      = activeOf(g);
    const int  BUTTON = dragOnly ? -1 : buttonAt(g, pos);
    const bool TWICE  = S->barClicked.lock() == g && NOW - S->barClickedAt < std::chrono::milliseconds(400);
    S->barClicked.reset();

    Desktop::focusState()->fullWindowFocus(w, Desktop::FOCUS_REASON_CLICK);
    for (auto& m : g->root->windows())
        Desktop::windowState()->raise(m);

    if (BUTTON == CLOSE) {
        S->closing = true;
        for (auto& m : g->root->windows())
            m->sendClose();
        S->closing = false;
    } else if (BUTTON == MINIMIZE)
        Config::Supplementary::executor()->spawn("hyprctl eval 'o.liquid.minimize()'");
    else if (BUTTON == MAXIMIZE || TWICE)
        toggleMaximize(g);
    else {
        S->barPress     = g;
        S->barClicked   = g;
        S->barClickedAt = NOW;
    }
}

static PGroup groupOfNode(const std::shared_ptr<SNode>& n) {
    const SNode* r = n.get();
    while (r->parent)
        r = r->parent;
    for (auto& g : S->groups)
        if (g->root.get() == r)
            return g;
    return nullptr;
}

static void moveDivider(const std::shared_ptr<SNode>& n, const Vector2D& pos, bool force) {
    const auto NOW = std::chrono::steady_clock::now();
    // Every step makes the apps redraw, so follow the screen, not the mouse.
    if (!force && NOW - S->lastSize < std::chrono::milliseconds(7))
        return;
    S->lastSize      = NOW;
    const double GAP = S->cfg.gap->value(), SPAN = (n->horizontal ? n->box.w : n->box.h) - GAP;
    const double AT  = n->horizontal ? pos.x - n->box.x : pos.y - n->box.y;
    const double MIN = std::min(120.0, SPAN / 2);
    n->ratio         = std::clamp(AT - GAP / 2, MIN, SPAN - MIN) / SPAN;
    if (const auto G = groupOfNode(n))
        applyGroup(G, true);
}

static void onMouseMove(const Vector2D& pos, Event::SCallbackInfo& info) {
    if (const auto n = S->sizing.lock()) {
        moveDivider(n, pos, false);
        info.cancelled = true;
        return;
    }
    if (const auto g = S->barPress.lock()) {
        S->barPress.reset();
        S->barClicked.reset();
        S->barDrag = true;
        g_layoutManager->beginDragTarget(activeOf(g)->layoutTarget(), MBIND_MOVE);
        return;
    }
    if (S->groups.empty() || g_layoutManager->dragController()->target() || g_pInputManager->hasHeldButtons()) {
        if (S->hover.lock() || S->cursorSet)
            setHover(nullptr);
        setBarHover(nullptr, -1);
        return;
    }
    const auto g   = groupAt(pos);
    const bool BAR = onBar(g, pos);
    const auto n   = BAR ? nullptr : dividerAt(g, pos);
    if (n || S->hover.lock() || (S->cursorSet && !BAR))
        setHover(n);
    setBarHover(BAR ? g : nullptr, BAR ? buttonAt(g, pos) : -1);
    if (n || BAR)
        info.cancelled = true;
}

static void onMouseButton(const IPointer::SButtonEvent& e, Event::SCallbackInfo& info) {
    if (const auto n = S->sizing.lock()) {
        info.cancelled = true;
        if (e.state == WL_POINTER_BUTTON_STATE_RELEASED && e.button == 272) {
            moveDivider(n, g_pInputManager->getMouseCoordsInternal(), true);
            S->sizing.reset();
        }
        return;
    }
    if (e.state == WL_POINTER_BUTTON_STATE_RELEASED && e.button == 272 && (S->barTaken || S->barDrag)) {
        info.cancelled = true;
        S->barTaken    = false;
        S->barPress.reset();
        if (S->barDrag)
            g_layoutManager->endDragTarget();
        S->barDrag = false;
        return;
    }
    if (e.state != WL_POINTER_BUTTON_STATE_PRESSED || e.button != 272 || S->groups.empty())
        return;
    const auto POS  = g_pInputManager->getMouseCoordsInternal();
    const auto g    = groupAt(POS);
    const bool META = !!(g_pInputManager->getModsFromAllKBs() & Input::HL_MODIFIER_META);
    if (onBar(g, POS)) {
        info.cancelled = true;
        S->barTaken    = true;
        pressBar(g, POS, META);
        return;
    }
    if (META)
        return;
    if (const auto n = dividerAt(g, POS)) {
        S->sizing = n;
        setHover(n);
        if (const auto G = groupOfNode(n))
            for (auto& w : G->root->windows())
                Desktop::windowState()->raise(w);
        info.cancelled = true;
    }
}

// ---------------------------------------------------------------- group actions

using origSendClose = void (*)(Desktop::View::CWindow*);

static void hkSendClose(Desktop::View::CWindow* self) {
    const auto CALL = reinterpret_cast<origSendClose>(S->closeHook->m_original);
    const auto w    = self->m_self.lock();
    const auto G    = w && !S->closing && S->cfg.closeGroup->value() ? groupOf(w) : nullptr;
    if (!G) {
        CALL(self);
        return;
    }
    S->closing = true;
    for (auto& m : G->root->windows())
        CALL(m.get());
    S->closing = false;
}

static void onFullscreen(const PHLWINDOW& w) {
    if (S->busy)
        return;
    const auto G = groupOf(w);
    if (!G || Fullscreen::controller()->getFullscreenModes(w).internal != Fullscreen::FSMODE_MAXIMIZED)
        return;

    later([ref = PHLWINDOWREF{w}] {
        const auto w = ref.lock();
        const auto G = w ? groupOf(w) : nullptr;
        if (!G)
            return;
        SBusy b;
        Fullscreen::controller()->setFullscreenMode(w, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
        toggleMaximize(G);
    });
}

static void onMoveWorkspace(const PHLWINDOW& w, const PHLWORKSPACE& ws) {
    if (S->busy || !groupOf(w))
        return;

    later([ref = PHLWINDOWREF{w}, wsref = PHLWORKSPACEREF{ws}] {
        const auto w  = ref.lock();
        const auto ws = wsref.lock();
        const auto G  = w ? groupOf(w) : nullptr;
        if (!G || !ws || w->m_workspace != ws)
            return;
        SBusy b;

        G->minimized = ws->addressableName() == "special:minimized" ? ++S->minimizes : 0;

        // The dock finds its way back by a tag on each window.
        const std::string        PREFIX = "omarchy-minimized-from-";
        std::vector<std::string> tags;
        for (const auto& t : w->m_ruleApplicator->m_tagKeeper.getTags())
            if (t.starts_with(PREFIX))
                tags.push_back(t);

        for (auto& m : G->root->windows()) {
            if (m == w || m->m_workspace == ws)
                continue;
            const auto OLD = m->m_ruleApplicator->m_tagKeeper.getTags();
            for (const auto& t : OLD)
                if (t.starts_with(PREFIX))
                    m->m_ruleApplicator->m_tagKeeper.applyTag("-" + t);
            for (const auto& t : tags)
                m->m_ruleApplicator->m_tagKeeper.applyTag("+" + t);
            m->layoutTarget()->assignToSpace(ws->space());
        }

        // Another monitor puts the window at the same spot on it.
        if (const auto N = G->root->find(w)) {
            G->box.translate(goalBox(w).pos() - N->box.pos());
            if (ws->type() == Workspace::eWorkspaceType::NORMAL && S->dragged.lock() != w)
                fitTo(G->box, workArea(w));
        }
        applyGroup(G, false);
    });
}

// ---------------------------------------------------------------- frame tick

static CBox unite(const CBox& a, const CBox& b) {
    const double X = std::min(a.x, b.x), Y = std::min(a.y, b.y);
    return {X, Y, std::max(a.x + a.w, b.x + b.w) - X, std::max(a.y + a.h, b.y + b.h) - Y};
}

// p: 0 apart, about 0.6 touching, 1 the full width of the shared edge.
static void addBridge(SBlob& out, const CBox& A, const CBox& B, bool horizontal, double p, bool settled) {
    const double PAD = S->cfg.padding->value(), GAP = S->cfg.gap->value();
    double       m0 = horizontal ? A.x + A.w : A.y + A.h, m1 = horizontal ? B.x : B.y;
    const double c0 = horizontal ? std::max(A.y, B.y) : std::max(A.x, B.x);
    const double c1 = horizontal ? std::min(A.y + A.h, B.y + B.h) : std::min(A.x + A.w, B.x + B.w);
    if (c1 - c0 < 8)
        return;
    if (m1 < m0)
        std::swap(m0, m1);

    const double SPREAD = std::clamp((m1 - m0 - GAP) / 40.0, 0.0, 1.0);
    const double MID    = (c0 + c1) / 2;
    const double FULL   = (c1 - c0) / 2 + (settled ? PAD - 1.5 : 0);
    const double TOUCH  = 0.6;
    const double GROW   = std::clamp((p - TOUCH) / (1 - TOUCH), 0.0, 1.0);
    const double HALF   = FULL * (settled ? 1.0 : 0.30 + 0.62 * GROW);
    const double K      = settled ? 6 + 26 * SPREAD : 34;

    auto         push = [&](double lo, double hi, double half, double r) {
        const CBox BOX = horizontal ? CBox{lo, MID - half, hi - lo, 2 * half} : CBox{MID - half, lo, 2 * half, hi - lo};
        out.bridges.push_back({BOX, r, K});
    };

    if (!settled)
        out.pull = horizontal ? CBox{m0, MID - HALF, m1 - m0, 2 * HALF} : CBox{MID - HALF, m0, 2 * HALF, m1 - m0};

    if (settled || p >= TOUCH) {
        push(m0 - 3, m1 + 3, HALF, settled ? 2 : 6);
        return;
    }
    const double Q = std::max(p, 0.0) / TOUCH, REACH = PAD + Q * Q * std::max((m1 - m0) / 2 - PAD, 0.0);
    // A drop reaching out: narrower the further it goes.
    const double W = HALF * (1.0 - 0.45 * Q);
    push(m0 - 3, m0 + REACH, W, REACH * 0.8 + 3);
    push(m1 - REACH, m1 + 3, W, REACH * 0.8 + 3);
}

static void hashIn(size_t& h, double v) {
    h ^= std::hash<int>{}(static_cast<int>(std::lround(v * 4))) + 0x9e3779b9 + (h << 6) + (h >> 2);
}

static void hashIn(size_t& h, const SShape& s) {
    for (double v : {s.box.x, s.box.y, s.box.w, s.box.h, s.r, s.extra})
        hashIn(h, v);
}

static CBox currentBounds(SNode& n) {
    std::optional<CBox> out;
    n.each([&](SNode& l) {
        if (l.leaf())
            if (auto w = l.window.lock())
                out = out ? unite(*out, currentBox(w)) : currentBox(w);
    });
    return out.value_or(n.box);
}

// What a pull runs to, as it is on screen.
static CBox landing(const SPull& p) {
    const auto T = p.to.lock();
    const auto G = groupOf(T);
    if (const auto SPAN = spanOf(G, T, p.other.lock(), p.side)) {
        const CBox B = SPAN->whole ? currentBounds(*SPAN->run) : unite(currentBounds(*SPAN->items[SPAN->at]), currentBounds(*SPAN->items[SPAN->at + 1]));
        return SPAN->run->box.y <= inside(G).y + 1 ? withTop(B) : B;
    }
    return edged(T, currentBox(T));
}

// The line along the edge a drop would go to, in the glass.
static CBox landingEdge(const SPull& p) {
    const CBox   B   = landing(p);
    const double OUT = S->cfg.padding->value() / 2.0, AT = sideOf(B, p.side) + (p.side == eSide::LEFT || p.side == eSide::TOP ? -OUT : OUT), IN = 6;
    return sideHorizontal(p.side) ? CBox{AT - 2, B.y + IN, 4, B.h - 2 * IN} : CBox{B.x + IN, AT - 2, B.w - 2 * IN, 4};
}

static void buildBlobs() {
    std::vector<SBlob>                 blobs;
    std::map<Desktop::View::CWindow*, int> where;
    const auto                         FOCUSED = Desktop::focusState()->window();
    const double                       PAD = S->cfg.padding->value(), R = S->cfg.rounding->value();

    auto                               pane = [&](SBlob& b, const PHLWINDOW& w) {
        b.members.push_back(w);
        b.panes.push_back({currentBox(w), R, PAD * std::max(S->wins[w.get()].pad.x, 0.0)});
        where[w.get()] = blobs.size();
    };

    for (auto& g : S->groups) {
        const auto WINS = g->root->windows();
        if (WINS.empty() || std::ranges::any_of(WINS, [](const auto& w) { return !validMapped(w) || fullscreen(w); }))
            continue;
        SBlob b;
        for (auto& w : WINS)
            pane(b, w);
        g->root->each([&](SNode& n) {
            if (!n.leaf())
                addBridge(b, currentBounds(*n.a), currentBounds(*n.b), n.horizontal, 1, true);
        });
        if (barHeight() > 0) {
            const CBox   IN = currentBounds(*g->root);
            const CBox   AT = {IN.x, IN.y - barHeight(), IN.w, barHeight()};
            const double E  = PAD * std::clamp(S->wins[WINS[0].get()].pad.x, 0.0, 1.0);
            b.bars.push_back({AT, g->id, S->barHover.lock() == g ? S->barButton : -1, static_cast<int>(WINS.size()), S->dots[g->id], activeOf(g)->metadata().title()});
            // Glass under it, down behind the corners of the panes.
            b.bridges.insert(b.bridges.begin(), {CBox{AT.x - E, AT.y - E, AT.w + 2 * E, AT.h + 2 * (E + R)}, R + E, 0.01});
        }
        b.focus = S->groupFocus[g->id].x;
        if (const auto M = S->marks.find(g->id); M != S->marks.end() && b.focus > 0.01) {
            b.mark      = M->second.copy().translate(currentBounds(*g->root).pos());
            b.markAlpha = std::clamp(b.focus, 0.0, 1.0);
        }
        if (S->handle.x > 0.01 && S->handleBox.w > 0 && g->box.copy().expand(4).containsPoint(S->handleBox.middle())) {
            b.handle      = S->handleBox;
            b.handleAlpha = std::clamp(S->handle.x, 0.0, 1.0);
        }
        blobs.push_back(std::move(b));
    }

    if (S->cfg.single->value() || !S->pulls.empty())
        for (auto& [ptr, st] : S->wins) {
            const auto w = st.w.lock();
            if (!w || where.contains(ptr) || !liquid(w) || fullscreen(w) || st.pad.x < 0.01)
                continue;
            SBlob b;
            pane(b, w);
            b.focus = w == FOCUSED ? 1 : 0;
            blobs.push_back(std::move(b));
        }

    for (auto& p : S->pulls) {
        const auto F = p.from.lock(), T = p.to.lock();
        if (!F || !T || p.s.x < 0.01 || !where.contains(F.get()) || !where.contains(T.get()))
            continue;
        const int I = where[F.get()], J = where[T.get()];
        SBlob&    t = blobs[J];
        const auto G = groupOf(F);
        const CBox FB = G ? withTop(currentBounds(*G->root)) : currentBox(F), TB = landing(p);
        if (I != J) {
            SBlob f = std::move(blobs[I]);
            for (auto& m : f.members)
                where[m.get()] = J;
            blobs[I] = {};
            t.members.insert(t.members.end(), f.members.begin(), f.members.end());
            t.panes.insert(t.panes.end(), f.panes.begin(), f.panes.end());
            t.bridges.insert(t.bridges.end(), f.bridges.begin(), f.bridges.end());
            t.bars.insert(t.bars.end(), f.bars.begin(), f.bars.end());
            t.focus = std::max(t.focus, f.focus);
            if (f.mark && f.markAlpha > t.markAlpha) {
                t.mark      = f.mark;
                t.markAlpha = f.markAlpha;
            }
        }
        const bool FIRST = p.side == eSide::LEFT || p.side == eSide::TOP;
        addBridge(t, FIRST ? FB : TB, FIRST ? TB : FB, sideHorizontal(p.side), p.s.x, false);
        // Full once letting go would join them.
        if (const double A = std::clamp((p.s.x - 0.40) / 0.15, 0.0, 1.0); p.edge && A > t.dropAlpha) {
            t.drop      = p.edge;
            t.dropAlpha = A;
        }
    }

    std::erase_if(blobs, [](const SBlob& b) { return b.members.empty(); });

    for (auto& b : blobs) {
        if (b.panes.size() > MAX_PANES)
            b.panes.resize(MAX_PANES);
        if (b.bridges.size() > MAX_BRIDGES)
            b.bridges.resize(MAX_BRIDGES);
        b.bounds = b.panes[0].box;
        for (auto& s : b.panes) {
            b.bounds = unite(b.bounds, s.box);
            hashIn(b.hash, s);
        }
        for (auto& s : b.bridges)
            hashIn(b.hash, s);
        if (b.bars.size() > MAX_BARS)
            b.bars.resize(MAX_BARS);
        for (auto& t : b.bars) {
            b.bounds = unite(b.bounds, t.box);
            hashIn(b.hash, SShape{t.box});
            hashIn(b.hash, t.hover);
            hashIn(b.hash, t.windows);
            hashIn(b.hash, t.active * 32);
            hashIn(b.hash, static_cast<double>(std::hash<std::string>{}(t.title) % 100000007));
        }
        hashIn(b.hash, b.focus * 64);
        hashIn(b.hash, b.handleAlpha * 64);
        hashIn(b.hash, b.markAlpha * 64);
        if (b.mark)
            hashIn(b.hash, SShape{*b.mark});
        hashIn(b.hash, b.dropAlpha * 64);
        if (b.drop)
            hashIn(b.hash, SShape{*b.drop});
        if (b.handle)
            hashIn(b.hash, SShape{*b.handle});
        b.bounds.expand(PAD + SHADOW);
    }

    // Repaint what changed, where it was and where it is.
    auto has = [](const std::vector<SBlob>& in, size_t h) { return std::ranges::any_of(in, [h](const auto& b) { return b.hash == h; }); };
    for (auto& b : S->blobs)
        if (!has(blobs, b.hash))
            g_pHyprRenderer->damageBox(b.bounds);
    for (auto& b : blobs)
        if (!has(S->blobs, b.hash))
            g_pHyprRenderer->damageBox(b.bounds);

    S->blobs = std::move(blobs);
}

// A group stacks as one window: once a member is on top, so are the others.
static void keepTogether() {
    const auto Z = Desktop::windowState()->windows();
    if (Z.empty())
        return;
    for (auto& g : S->groups) {
        const auto WINS = g->root->windows();
        // Topmost of the floating windows that share its workspace.
        PHLWINDOW top;
        size_t    run = 0;
        bool      broken = false;
        for (auto it = Z.rbegin(); it != Z.rend(); ++it) {
            const auto& w = *it;
            if (!w->mapped() || w->isHidden() || !w->isFloating() || w->m_workspace != WINS[0]->m_workspace)
                continue;
            const bool MINE = std::ranges::contains(WINS, w);
            if (!top) {
                if (!MINE)
                    break;
                top = w;
            }
            if (MINE)
                run++;
            else if (run < WINS.size())
                broken = true;
            if (run == WINS.size())
                break;
        }
        if (!top || !broken)
            continue;
        for (auto& w : Z)
            if (w != top && std::ranges::contains(WINS, w))
                Desktop::windowState()->raise(w);
        Desktop::windowState()->raise(top);
    }
}

// Tells the bar when the groups, what is in them or where they are changed.
static void announce() {
    std::string now;
    for (auto& g : S->groups) {
        now += std::format("{}:{}:", g->id, g->minimized);
        for (auto& w : g->root->windows())
            now += std::format("{:x}@{:x},", reinterpret_cast<uintptr_t>(w.get()), reinterpret_cast<uintptr_t>(w->m_workspace.get()));
    }
    if (now == S->shelved)
        return;
    S->shelved = now;
    IPC::Socket2::sock()->postEvent({.event = "liquidgroups", .data = ""});
}

static void tick() {
    const auto   NOW = std::chrono::steady_clock::now();
    const double DT  = std::chrono::duration<double>(NOW - S->lastTick).count();
    S->lastTick      = NOW;

    // Members that closed, tiled or got pinned are out.
    for (bool again = true; again;) {
        again = false;
        for (auto& g : S->groups) {
            SNode* gone = nullptr;
            g->root->each([&](SNode& n) {
                if (n.leaf() && !eligible(n.window.lock()))
                    gone = &n;
            });
            if (!gone)
                continue;
            // By node: a destroyed window has no handle to look up.
            if (const auto w = gone->window.lock())
                removeWindow(w);
            else
                removeNode(PGroup{g}, gone);
            again = true;
            break;
        }
    }

    const auto FOCUSED = Desktop::focusState()->window();

    for (auto& w : Desktop::windowState()->windows()) {
        const bool ON = liquid(w);
        if (!ON && !S->wins.contains(w.get()))
            continue;
        auto& st    = S->wins[w.get()];
        st.w        = w;
        st.pad.goal = ON && (S->cfg.single->value() || groupOf(w) ||
                             std::ranges::any_of(S->pulls, [&](const auto& p) { return p.from.lock() == w || p.to.lock() == w; })) ?
                1 :
                0;
        st.pad.step(DT, 18, 0.62);
        style(w, ON && (st.pad.goal > 0 || st.pad.x > 0.05));
    }
    std::erase_if(S->wins, [](const auto& e) { return e.second.w.expired(); });

    // Moved or resized from outside. A drag reports for itself.
    if (S->dragged.expired())
        for (auto g : std::vector<PGroup>{S->groups}) {
            // Decorations that came or went are no move of the window.
            const auto WINS = g->root->windows();
            bool       back = false; // out of fullscreen: to its place, which may be another by now
            for (auto& w : WINS) {
                const bool FULL = fullscreen(w), WAS = std::exchange(S->wins[w.get()].full, FULL);
                back            = back || (WAS && !FULL);
            }
            if (back || std::ranges::any_of(WINS, [](const auto& w) { return S->wins[w.get()].reserved != reservedOf(w); })) {
                applyGroup(g, false);
                continue;
            }
            for (auto& w : WINS)
                adopt(w, false);
        }

    for (auto& p : S->pulls) {
        p.s.step(DT, 22, 0.5);
        if (p.from.expired() || p.to.expired())
            continue;
        const CBox TO = landingEdge(p);
        if (!p.edge)
            p.edge = TO;
        const double K = 1 - std::exp(-26 * std::min(DT, 0.05));
        for (auto [at, to] : {std::pair{&p.edge->x, TO.x}, {&p.edge->y, TO.y}, {&p.edge->w, TO.w}, {&p.edge->h, TO.h}})
            *at = std::abs(to - *at) < 0.3 ? to : *at + (to - *at) * K;
    }
    std::erase_if(S->pulls, [](const auto& p) { return p.from.expired() || p.to.expired() || (p.s.goal == 0 && std::abs(p.s.x) < 0.01 && std::abs(p.s.v) < 0.1); });

    for (auto& g : S->groups) {
        auto& f = S->groupFocus[g->id];
        if (FOCUSED && g->root->find(FOCUSED))
            g->active = FOCUSED;
        f.goal  = FOCUSED && g->root->find(FOCUSED) ? 1 : 0;
        f.step(DT, 20, 1);

        // Glides to the pane that is active now, or starts out on it.
        const auto TO = currentBox(activeOf(g)).translate(-currentBounds(*g->root).pos());
        const auto WINS  = g->root->windows();
        const auto INDEX = static_cast<double>(std::ranges::find(WINS, activeOf(g)) - WINS.begin());
        const auto IT    = S->marks.find(g->id);
        if (IT == S->marks.end() || f.x < 0.05) {
            S->marks[g->id] = TO;
            S->dots[g->id]  = INDEX;
        } else {
            const double K = 1 - std::exp(-24 * std::min(DT, 0.05));
            CBox&        m = IT->second;
            for (auto [at, to] : {std::pair{&m.x, TO.x}, {&m.y, TO.y}, {&m.w, TO.w}, {&m.h, TO.h}})
                *at = std::abs(to - *at) < 0.3 ? to : *at + (to - *at) * K;
            double& dot = S->dots[g->id];
            dot         = std::abs(INDEX - dot) < 0.02 ? INDEX : dot + (INDEX - dot) * K;
        }
    }

    if (const auto n = S->sizing.lock() ? S->sizing.lock() : S->hover.lock(); n && !n->leaf()) {
        const auto   B   = n->gapBox();
        const double LEN = std::min(44.0, (n->horizontal ? B.h : B.w) * 0.5);
        const auto   C   = B.middle();
        S->handleBox     = n->horizontal ? CBox{C.x - 2, C.y - LEN / 2, 4, LEN} : CBox{C.x - LEN / 2, C.y - 2, LEN, 4};
    }
    S->handle.step(DT, 28, 1);

    keepTogether();
    buildBlobs();
    announce();
}

// ---------------------------------------------------------------- drawing

static SP<CShader> makeShader(const char* vert, const std::string& frag) {
    auto s = makeShared<CShader>();
    if (!s->createProgram(vert, frag, true)) {
        HyprlandAPI::addNotification(PHANDLE, "[liquid] a shader did not compile", CHyprColor{1.0, 0.3, 0.3, 1.0}, 6000);
        return nullptr;
    }
    return s;
}

static GLint U(const SP<CShader>& s, const char* name) {
    static std::map<std::pair<GLuint, std::string>, GLint> cache;
    const auto                                             KEY = std::make_pair(s->program(), std::string{name});
    if (auto it = cache.find(KEY); it != cache.end())
        return it->second;
    return cache[KEY] = glGetUniformLocation(s->program(), name);
}

static void quad(const SP<CShader>& s) {
    glBindVertexArray(s->getUniformLocation(SHADER_SHADER_VAO));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}

// The wallpaper, small and soft. It is taken from the background layer rather
// than from the screen, so other windows never smear into the glass.
static SGlass* glassFor(PHLMONITOR mon) {
    SP<ITexture> src;
    const auto   WANT = S->cfg.wallpaper->value();
    for (auto& ref : mon->m_layerSurfaceLayers[0]) {
        const auto ls = ref.lock();
        if (!ls || !ls->mapped() || (!WANT.empty() && ls->m_namespace != WANT))
            continue;
        const auto SURF = ls->wlSurface() ? ls->wlSurface()->resource() : nullptr;
        if (SURF && SURF->m_current.texture && SURF->m_current.texture->ok() && SURF->m_current.texture->m_size.x > 64)
            src = SURF->m_current.texture;
    }

    auto& g = S->glass[mon->m_id];
    if (!src)
        return g.ready ? &g : nullptr;

    const auto NOW = std::chrono::steady_clock::now();
    if (g.ready && (g.source == src || NOW - g.at < std::chrono::milliseconds(33)))
        return &g;

    const bool EXT    = src->m_type == TEXTURE_EXTERNAL;
    auto&      SHADER = EXT ? S->downExt : S->down;
    if (!SHADER || !S->blur)
        return nullptr;

    CFramebufferBindingGuard guard(g_pHyprOpenGL);
    const bool               BLEND = g_pHyprOpenGL->blendEnabled();
    g_pHyprOpenGL->blend(false);
    g_pHyprOpenGL->disableScissor();
    g_pHyprOpenGL->setActiveTexture(GL_TEXTURE0);

    if (!g.tex[0]) {
        g.w = 160;
        g.h = std::max(16, static_cast<int>(std::lround(160.0 * mon->m_transformedSize.y / std::max(mon->m_transformedSize.x, 1.0))));
        glGenTextures(2, g.tex);
        glGenFramebuffers(2, g.fbo);
        for (int i = 0; i < 2; i++) {
            glBindTexture(GL_TEXTURE_2D, g.tex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g.w, g.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            g_pHyprOpenGL->bindFramebuffer(GL_FRAMEBUFFER, g.fbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g.tex[i], 0);
        }
    }

    g_pHyprOpenGL->setViewport(0, 0, g.w, g.h);

    g_pHyprOpenGL->bindFramebuffer(GL_FRAMEBUFFER, g.fbo[0]);
    g_pHyprOpenGL->useShader(SHADER);
    src->bind();
    src->setTexParameter(GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glUniform1i(U(SHADER, "uTex"), 0);
    glUniform2f(U(SHADER, "uPixel"), 1.F / g.w, 1.F / g.h);
    quad(SHADER);
    src->unbind();

    g_pHyprOpenGL->useShader(S->blur);
    glUniform1i(U(S->blur, "uTex"), 0);
    for (int i = 0; i < 4; i++) {
        g_pHyprOpenGL->bindFramebuffer(GL_FRAMEBUFFER, g.fbo[1 - i % 2]);
        glBindTexture(GL_TEXTURE_2D, g.tex[i % 2]);
        glUniform2f(U(S->blur, "uStep"), i % 2 ? 0.F : 1.F / g.w, i % 2 ? 1.F / g.h : 0.F);
        quad(S->blur);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    g_pHyprOpenGL->blend(BLEND);

    g.source = src;
    g.at     = NOW;
    g.ready  = true;
    return &g;
}

class CLiquidPassElement : public IPassElement {
  public:
    CLiquidPassElement(SBlob blob, float alpha) : m_blob(std::move(blob)), m_alpha(alpha) {
        m_blob.members.clear();
    }

    std::vector<UP<IPassElement>> draw(CRenderContext& ctx) override {
        const auto MON = ctx.m_data.pMonitor.lock();
        if (!S || !MON || ctx.m_data.damage.empty())
            return {};
        if (!S->liquid) {
            S->liquid  = makeShader(LIQUID_VERT, LIQUID_FRAG);
            S->down    = makeShader(COPY_VERT, std::string{"#version 300 es\n#define SAMPLER sampler2D\n"} + DOWN_FRAG);
            S->downExt = makeShader(COPY_VERT, std::string{"#version 300 es\n#extension GL_OES_EGL_image_external_essl3 : require\n#define SAMPLER samplerExternalOES\n"} + DOWN_FRAG);
            S->blur    = makeShader(COPY_VERT, BLUR_FRAG);
        }
        const auto SH = S->liquid;
        if (!SH)
            return {};

        const auto  GLASS = glassFor(MON);
        const float SC    = MON->m_scale;
        auto        local = [&](const CBox& b) { return b.copy().translate(-MON->m_position).scale(SC); };

        CBox        box = local(m_blob.bounds).round();
        ctx.m_data.renderModif.applyToBox(box);
        const auto MATRIX = g_pHyprRenderer->projectBoxToTarget(ctx, box);

        g_pHyprOpenGL->useShader(SH);
        SH->setUniformMatrix3fv(SHADER_PROJ, 1, GL_TRUE, MATRIX.getMatrix());

        std::vector<float> pane, paneP, bridge, bridgeP;
        auto               put = [&](std::vector<float>& a, std::vector<float>& p, const SShape& s) {
            const auto B = local(s.box);
            a.insert(a.end(), {(float)B.middle().x, (float)B.middle().y, (float)B.w / 2, (float)B.h / 2});
            p.insert(p.end(), {(float)s.r * SC, (float)s.extra * SC});
        };
        for (auto& s : m_blob.panes)
            put(pane, paneP, s);
        for (auto& s : m_blob.bridges)
            put(bridge, bridgeP, s);

        const auto TINT = CHyprColor(static_cast<uint64_t>(S->cfg.tint->value()));

        glUniform2f(U(SH, "uOrigin"), box.x, box.y);
        glUniform2f(U(SH, "uSize"), box.w, box.h);
        glUniform2f(U(SH, "uMonitor"), MON->m_transformedSize.x, MON->m_transformedSize.y);
        glUniform1f(U(SH, "uScale"), SC);
        glUniform1f(U(SH, "uAlpha"), m_alpha);
        glUniform1f(U(SH, "uFocus"), std::clamp(m_blob.focus, 0.0, 1.0));
        glUniform1f(U(SH, "uOpacity"), S->cfg.opacity->value());
        glUniform3f(U(SH, "uTint"), TINT.r, TINT.g, TINT.b);
        glUniform1f(U(SH, "uHasGlass"), GLASS ? 1.F : 0.F);
        glUniform1i(U(SH, "uPaneN"), m_blob.panes.size());
        glUniform4fv(U(SH, "uPane"), m_blob.panes.size(), pane.data());
        glUniform2fv(U(SH, "uPaneP"), m_blob.panes.size(), paneP.data());
        glUniform1i(U(SH, "uBridgeN"), m_blob.bridges.size());
        if (!bridge.empty()) {
            glUniform4fv(U(SH, "uBridge"), m_blob.bridges.size(), bridge.data());
            glUniform2fv(U(SH, "uBridgeP"), m_blob.bridges.size(), bridgeP.data());
        }
        const auto P = local(m_blob.pull.value_or(CBox{}));
        glUniform4f(U(SH, "uPull"), P.middle().x, P.middle().y, m_blob.pull ? std::max(P.w / 2, 1.0) : 0, P.h / 2);
        const auto H = local(m_blob.handle.value_or(CBox{}));
        glUniform4f(U(SH, "uHandle"), H.middle().x, H.middle().y, H.w / 2, H.h / 2);
        glUniform1f(U(SH, "uHandleA"), m_blob.handle ? m_blob.handleAlpha : 0);
        const auto E = local(m_blob.drop.value_or(CBox{}));
        glUniform4f(U(SH, "uDrop"), E.middle().x, E.middle().y, E.w / 2, E.h / 2);
        glUniform1f(U(SH, "uDropA"), m_blob.drop ? m_blob.dropAlpha : 0);
        const auto K = local(m_blob.mark.value_or(CBox{}));
        glUniform4f(U(SH, "uMark"), K.middle().x, K.middle().y, K.w / 2, K.h / 2);
        glUniform2f(U(SH, "uMarkP"), S->cfg.rounding->value() * SC, m_blob.mark ? m_blob.markAlpha : 0);

        std::vector<float> bars, hover, dots;
        for (auto& t : m_blob.bars) {
            const auto B = local(t.box);
            bars.insert(bars.end(), {(float)B.middle().x, (float)B.middle().y, (float)B.w / 2, (float)B.h / 2});
            hover.push_back(t.hover);
            dots.insert(dots.end(), {(float)t.windows, (float)t.active});
        }
        const auto FACE = CHyprColor(static_cast<uint64_t>(S->cfg.barColor->value())), INK = CHyprColor(static_cast<uint64_t>(S->cfg.barText->value()));
        glUniform1i(U(SH, "uBarN"), m_blob.bars.size());
        if (!bars.empty()) {
            glUniform4fv(U(SH, "uBar"), m_blob.bars.size(), bars.data());
            glUniform1fv(U(SH, "uBarHover"), m_blob.bars.size(), hover.data());
            glUniform2fv(U(SH, "uBarDots"), m_blob.bars.size(), dots.data());
        }
        glUniform4f(U(SH, "uBarColor"), FACE.r, FACE.g, FACE.b, FACE.a);
        glUniform3f(U(SH, "uInk"), INK.r, INK.g, INK.b);

        g_pHyprOpenGL->setActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, GLASS ? GLASS->tex[0] : 0);
        glUniform1i(U(SH, "uGlass"), 0);

        const bool BLEND = g_pHyprOpenGL->blendEnabled();
        g_pHyprOpenGL->blend(true);
        glBindVertexArray(SH->getUniformLocation(SHADER_SHADER_VAO));
        ctx.m_data.damage.copy().intersect(box).forEachRect([&](const auto& RECT) {
            g_pHyprOpenGL->scissor(ctx, &RECT, ctx.m_data.transformDamage);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
        glBindVertexArray(0);
        g_pHyprOpenGL->disableScissor();
        g_pHyprOpenGL->blend(BLEND);
        glBindTexture(GL_TEXTURE_2D, 0);

        for (auto& t : m_blob.bars) {
            // In the middle, clear of the dots and the buttons.
            const double SIDE  = std::max(14.0 + 28 * BUTTONS, 26.0 + 10 * t.windows + 10) + 10;
            const int    WIDTH = std::lround((t.box.w - 2 * SIDE) * SC);
            if (WIDTH < 40 || t.title.empty())
                continue;
            const std::string KEY = std::format("{} {} {:x} {}", WIDTH, SC, static_cast<uint64_t>(S->cfg.barText->value()), t.title);
            auto&             c   = S->titles[t.group];
            if (c.first != KEY || !c.second)
                c = {KEY, g_pHyprRenderer->renderText(t.title, INK, std::lround(S->cfg.barTextSize->value() * SC), false, S->cfg.barFont->value(), WIDTH)};
            if (!c.second || !c.second->ok())
                continue;
            const auto B = local(t.box);
            CBox       at{B.x + (B.w - c.second->m_size.x) / 2, B.y + (B.h - c.second->m_size.y) / 2, c.second->m_size.x, c.second->m_size.y};
            g_pHyprOpenGL->renderTexture(ctx, c.second, at.round(), {.a = m_alpha * static_cast<float>(0.6 + 0.4 * std::clamp(m_blob.focus, 0.0, 1.0))});
        }
        return {};
    }

    bool needsLiveBlur(CRenderContext&) override {
        return false;
    }
    bool needsPrecomputeBlur(CRenderContext&) override {
        return false;
    }
    const char* passName() override {
        return "CLiquidPassElement";
    }
    ePassElementType type() override {
        return EK_CUSTOM;
    }
    std::optional<CBox> boundingBox(CRenderContext& ctx) override {
        return m_blob.bounds.copy().translate(-ctx.m_data.pMonitor->m_position);
    }

  private:
    SBlob m_blob;
    float m_alpha;
};

// The frame hangs on the lowest member, so it lies under all of them.
static void drawFor(CRenderContext& ctx, const PHLWINDOW& w, const PHLMONITOR& mon, float a) {
    if (ctx.m_renderingSnapshot)
        return;
    for (auto& b : S->blobs) {
        if (!std::ranges::contains(b.members, w))
            continue;
        for (auto& o : Desktop::windowState()->windows()) {
            if (!std::ranges::contains(b.members, o) || !g_pHyprRenderer->shouldRenderWindow(o, mon))
                continue;
            if (o == w)
                g_pHyprRenderer->addPassElement(ctx, makeUnique<CLiquidPassElement>(b, a));
            return;
        }
        return;
    }
}

class CLiquidDecoration : public IHyprWindowDecoration {
  public:
    CLiquidDecoration(PHLWINDOW w) : IHyprWindowDecoration(w), m_window(w) {}

    SDecorationPositioningInfo getPositioningInfo() override {
        SDecorationPositioningInfo info;
        info.policy = DECORATION_POSITION_ABSOLUTE;
        info.edges  = DECORATION_EDGE_BOTTOM | DECORATION_EDGE_LEFT | DECORATION_EDGE_RIGHT | DECORATION_EDGE_TOP;
        return info;
    }
    void onPositioningReply(const SDecorationPositioningReply&) override {}
    void draw(CRenderContext& ctx, PHLMONITOR mon, float const& a, const SWindowRenderPresentation&) override {
        if (const auto w = m_window.lock(); S && w)
            drawFor(ctx, w, mon, a);
    }
    eDecorationType getDecorationType() override {
        return DECORATION_CUSTOM;
    }
    void updateWindow(PHLWINDOW) override {}
    void damageEntire() override {}
    eDecorationLayer getDecorationLayer() override {
        return DECORATION_LAYER_BOTTOM;
    }
    uint64_t getDecorationFlags() override {
        return DECORATION_NON_SOLID;
    }
    std::string getDisplayName() override {
        return "Liquid";
    }

  private:
    PHLWINDOWREF m_window;
};

static void decorate(const PHLWINDOW& w) {
    if (!std::ranges::any_of(w->presentation().decorations(), [](const auto& d) { return d->getDisplayName() == "Liquid"; }))
        HyprlandAPI::addWindowDecoration(PHANDLE, w, makeShared<CLiquidDecoration>(w));
}

// ---------------------------------------------------------------- lua and hyprctl

static PGroup groupById(lua_State* L) {
    const auto ID = luaL_checkinteger(L, 1);
    for (auto& g : S->groups)
        if (g->id == ID)
            return g;
    return nullptr;
}

// Whether the focused window is one that groups.
static int luaCan(lua_State* L) {
    const auto W = Desktop::focusState()->window();
    lua_pushboolean(L, W && liquid(W));
    return 1;
}

// The address of the window in front in the group with this id, or nil.
static int luaMember(lua_State* L) {
    if (const auto G = groupById(L))
        lua_pushstring(L, std::format("0x{:x}", reinterpret_cast<uintptr_t>(activeOf(G).get())).c_str());
    else
        lua_pushnil(L);
    return 1;
}

static int luaUngroup(lua_State* L) {
    if (const auto G = groupById(L))
        dropGroup(G);
    return 0;
}

static int luaClose(lua_State* L) {
    if (const auto G = groupById(L)) {
        S->closing = true;
        for (auto& m : G->root->windows())
            m->sendClose();
        S->closing = false;
    }
    return 0;
}

static int luaGrouped(lua_State* L) {
    const auto W = Desktop::focusState()->window();
    lua_pushboolean(L, W && groupOf(W));
    return 1;
}

static int luaMerge(lua_State* L) {
    const std::string D = luaL_checkstring(L, 1);
    const auto        W = Desktop::focusState()->window();
    // Pushing left lands on the right side of what is there.
    const eSide SIDE = D == "l" ? eSide::RIGHT : D == "r" ? eSide::LEFT : D == "u" ? eSide::BOTTOM : eSide::TOP;
    bool        ok   = false;
    if (W && liquid(W)) {
        const auto G = groupOf(W);
        const CBox B = G ? G->box : goalBox(W);
        const auto N = nearest(W, B, B.middle(), 4000, SIDE);
        ok           = N.to && merge(W, N.to, SIDE);
    }
    lua_pushboolean(L, ok);
    return 1;
}

static int luaEject(lua_State* L) {
    const auto W = Desktop::focusState()->window();
    lua_pushboolean(L, W && eject(W));
    return 1;
}

static int luaSplit(lua_State* L) {
    const auto W = Desktop::focusState()->window();
    lua_pushboolean(L, W && toggleSplit(W));
    return 1;
}

static int luaClosePane(lua_State* L) {
    if (const auto W = Desktop::focusState()->window()) {
        S->closing = true;
        W->sendClose();
        S->closing = false;
    }
    return 0;
}

// The minimized groups, last one first: { { id, address of a member }, ... }
static int luaMinimized(lua_State* L) {
    std::vector<PGroup> all;
    for (auto& g : S->groups)
        if (g->minimized && !g->root->windows().empty())
            all.push_back(g);
    std::ranges::sort(all, [](const auto& a, const auto& b) { return a->minimized > b->minimized; });
    lua_newtable(L);
    for (int i = 0; auto& g : all) {
        lua_newtable(L);
        lua_pushinteger(L, g->id);
        lua_setfield(L, -2, "id");
        lua_pushstring(L, std::format("0x{:x}", reinterpret_cast<uintptr_t>(g->root->windows()[0].get())).c_str());
        lua_setfield(L, -2, "address");
        lua_rawseti(L, -2, ++i);
    }
    return 1;
}

// The number of a group's workspace, 0 for any without one.
static int64_t workspaceOf(const PGroup& g) {
    const auto WS = activeOf(g)->m_workspace;
    return WS && WS->numberedID() ? *WS->numberedID() : 0;
}

static std::string dump() {
    std::string out = "{\"build\":\"" LIQUID_BUILD "\",\"groups\":[";
    for (bool first = true; auto& g : S->groups) {
        out += std::format("{}{{\"id\":{},\"box\":[{},{},{},{}],\"maximized\":{},\"minimized\":{},\"workspace\":{},\"active\":\"0x{:x}\",\"windows\":[", first ? "" : ",", g->id, g->box.x, g->box.y, g->box.w, g->box.h, g->restore.has_value(), g->minimized,
                           workspaceOf(g), reinterpret_cast<uintptr_t>(activeOf(g).get()));
        for (bool f = true; auto& w : g->root->windows()) {
            const auto B = goalBox(w);
            out += std::format("{}{{\"address\":\"0x{:x}\",\"pane\":[{},{},{},{}]}}", f ? "" : ",", reinterpret_cast<uintptr_t>(w.get()), B.x, B.y, B.w, B.h);
            f = false;
        }
        out += "]}";
        first = false;
    }
    return out + std::format("],\"pulls\":{},\"blobs\":{}}}\n", S->pulls.size(), S->blobs.size());
}

// ---------------------------------------------------------------- plugin

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    PHANDLE = handle;

    if (std::string{__hyprland_api_get_hash()} != __hyprland_api_get_client_hash()) {
        HyprlandAPI::addNotification(PHANDLE, "[liquid] built for another Hyprland version, run its build again", CHyprColor{1.0, 0.3, 0.3, 1.0}, 8000);
        throw std::runtime_error("[liquid] version mismatch");
    }

    S = std::make_unique<SState>();

    using namespace Config::Values;
    auto& c      = S->cfg;
    c.padding    = makeShared<CIntValue>("plugin:liquid:padding", "Thickness of the glass around windows", 7);
    c.gap        = makeShared<CIntValue>("plugin:liquid:gap", "Space between windows in a group", 8);
    c.rounding   = makeShared<CIntValue>("plugin:liquid:rounding", "Corner radius of windows in glass", 11);
    c.snap       = makeShared<CIntValue>("plugin:liquid:snap", "Distance at which glass starts to reach out", 90);
    c.opacity    = makeShared<CFloatValue>("plugin:liquid:opacity", "Opacity of the glass", 0.94F);
    c.tint       = makeShared<CColorValue>("plugin:liquid:tint", "Accent color of the glass", 0xffffffff);
    c.closeGroup = makeShared<CBoolValue>("plugin:liquid:close_group", "Closing a window closes its group", true);
    c.single     = makeShared<CBoolValue>("plugin:liquid:single", "Frame windows that are not in a group too", true);
    c.bar        = makeShared<CIntValue>("plugin:liquid:bar", "Height of a group's titlebar, 0 to leave windows their own", 30);
    c.barColor   = makeShared<CColorValue>("plugin:liquid:bar_color", "Color of a group's titlebar over the glass", 0xcc222222);
    c.barText    = makeShared<CColorValue>("plugin:liquid:bar_text", "Color of its title and buttons", 0xffffffff);
    c.barTextSize = makeShared<CIntValue>("plugin:liquid:bar_text_size", "Size of its title", 12);
    c.barFont    = makeShared<CStringValue>("plugin:liquid:bar_font", "Font of its title", "monospace");
    c.wallpaper  = makeShared<CStringValue>("plugin:liquid:wallpaper", "Namespace of the wallpaper layer, empty for the topmost", "");

    HyprlandAPI::addConfigValueV2(PHANDLE, c.padding);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.gap);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.rounding);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.snap);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.opacity);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.tint);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.closeGroup);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.single);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.bar);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.barColor);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.barText);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.barTextSize);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.barFont);
    HyprlandAPI::addConfigValueV2(PHANDLE, c.wallpaper);

    HyprlandAPI::addLuaFunction(PHANDLE, "liquid", "can", ::luaCan);
    HyprlandAPI::addLuaFunction(PHANDLE, "liquid", "member", ::luaMember);
    HyprlandAPI::addLuaFunction(PHANDLE, "liquid", "ungroup", ::luaUngroup);
    HyprlandAPI::addLuaFunction(PHANDLE, "liquid", "close", ::luaClose);
    HyprlandAPI::addLuaFunction(PHANDLE, "liquid", "grouped", ::luaGrouped);
    HyprlandAPI::addLuaFunction(PHANDLE, "liquid", "merge", ::luaMerge);
    HyprlandAPI::addLuaFunction(PHANDLE, "liquid", "eject", ::luaEject);
    HyprlandAPI::addLuaFunction(PHANDLE, "liquid", "toggle_split", ::luaSplit);
    HyprlandAPI::addLuaFunction(PHANDLE, "liquid", "close_pane", ::luaClosePane);
    HyprlandAPI::addLuaFunction(PHANDLE, "liquid", "minimized", ::luaMinimized);

    S->command = HyprlandAPI::registerHyprCtlCommand(PHANDLE, {.name = "liquid", .handler = [](const IPC::Socket1::SRequest&) { return IPC::Socket1::SResponse{dump()}; }});

    auto& E = Event::bus()->m_events;
    auto& L = S->listeners;
    L.push_back(E.window.open.listen([](PHLWINDOW w) { decorate(w); }));
    // The frame that starts the line around it on its way.
    L.push_back(E.window.active.listen([](PHLWINDOW w, Desktop::eFocusReason) {
        for (auto& b : S->blobs)
            if (b.mark || std::ranges::contains(b.members, w))
                g_pHyprRenderer->damageBox(b.bounds);
    }));
    L.push_back(E.window.close.listen([](PHLWINDOW w) { removeWindow(w); }));
    L.push_back(E.window.fullscreen.listen([](PHLWINDOW w) { onFullscreen(w); }));
    L.push_back(E.window.moveToWorkspace.listen([](PHLWINDOW w, PHLWORKSPACE ws) { onMoveWorkspace(w, ws); }));
    L.push_back(E.input.mouse.move.listen([](Vector2D p, Event::SCallbackInfo& i) { onMouseMove(p, i); }));
    L.push_back(E.input.mouse.button.listen([](IPointer::SButtonEvent e, Event::SCallbackInfo& i) { onMouseButton(e, i); }));
    L.push_back(E.render.pre.listen([](PHLMONITOR) { tick(); }));
    L.push_back(E.monitor.removed.listen([](PHLMONITOR m) {
        if (auto it = S->glass.find(m->m_id); it != S->glass.end()) {
            g_pHyprOpenGL->makeEGLCurrent();
            for (auto f : it->second.fbo)
                g_pHyprOpenGL->onFramebufferDeleted(f);
            glDeleteFramebuffers(2, it->second.fbo);
            glDeleteTextures(2, it->second.tex);
            S->glass.erase(it);
        }
    }));
    L.push_back(g_layoutManager->dragController()->m_events.motion.listen([] { onDragMotion(); }));
    L.push_back(g_layoutManager->dragController()->m_events.ended.listen([] { onDragEnd(); }));

    for (const auto& f : HyprlandAPI::findFunctionsByName(PHANDLE, "sendClose"))
        if (f.demangled.contains("Desktop::View::CWindow::sendClose"))
            S->closeHook = HyprlandAPI::createFunctionHook(PHANDLE, f.address, reinterpret_cast<void*>(&hkSendClose));
    if (S->closeHook && !S->closeHook->hook())
        S->closeHook = nullptr;
    if (!S->closeHook)
        HyprlandAPI::addNotification(PHANDLE, "[liquid] closing a whole group is not available", CHyprColor{1.0, 0.7, 0.2, 1.0}, 5000);

    for (auto& w : Desktop::windowState()->windows())
        if (validMapped(w))
            decorate(w);

    HyprlandAPI::reloadConfig();
    return {"liquid-groups", "Floating windows that fuse into groups.", "liquid-groups", "1.0"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    if (!S)
        return;
    S->listeners.clear();
    S->laterLock.reset();
    for (auto g : std::vector<PGroup>{S->groups})
        dropGroup(g);
    if (S->cursorSet)
        Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE);
    for (auto& [ptr, st] : S->wins)
        if (const auto w = st.w.lock())
            style(w, false);

    g_pHyprRenderer->context().m_pass.removeAllOfType("CLiquidPassElement");

    g_pHyprOpenGL->makeEGLCurrent();
    for (auto& [id, g] : S->glass) {
        for (auto f : g.fbo)
            g_pHyprOpenGL->onFramebufferDeleted(f);
        glDeleteFramebuffers(2, g.fbo);
        glDeleteTextures(2, g.tex);
    }
    S->titles.clear();
    S.reset();
    for (auto& m : State::monitorState()->monitors())
        g_pHyprRenderer->damageMonitor(m);
}
