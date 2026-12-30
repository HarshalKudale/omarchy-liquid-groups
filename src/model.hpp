#pragma once

#include <hyprland/src/desktop/DesktopTypes.hpp>
#include <hyprland/src/helpers/math/Math.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

enum class eSide { LEFT, RIGHT, TOP, BOTTOM };

inline bool sideHorizontal(eSide s) {
    return s == eSide::LEFT || s == eSide::RIGHT;
}

// A group is a binary tree of splits, like dwindle's, but owned by a container
// that floats. Boxes are layout coordinates and include the titlebar.
struct SNode {
    PHLWINDOWREF           window; // leaves only
    std::shared_ptr<SNode> a, b;
    SNode*                 parent     = nullptr;
    bool                   horizontal = true; // side by side
    double                 ratio      = 0.5;
    CBox                   box;
    Vector2D               least; // what the windows in it can't go below

    bool leaf() const {
        return !a;
    }

    CBox gapBox() const {
        return horizontal ? CBox{a->box.x + a->box.w, box.y, b->box.x - a->box.x - a->box.w, box.h} :
                            CBox{box.x, a->box.y + a->box.h, box.w, b->box.y - a->box.y - a->box.h};
    }

    void each(const std::function<void(SNode&)>& fn) {
        fn(*this);
        if (!leaf()) {
            a->each(fn);
            b->each(fn);
        }
    }

    SNode* find(const PHLWINDOW& w) {
        if (leaf())
            return window.lock() == w ? this : nullptr;
        auto r = a->find(w);
        return r ? r : b->find(w);
    }

    std::vector<PHLWINDOW> windows() {
        std::vector<PHLWINDOW> out;
        each([&](SNode& n) {
            if (n.leaf())
                if (auto w = n.window.lock())
                    out.push_back(w);
        });
        return out;
    }

    void layout(const CBox& to, double gap) {
        box = to;
        if (leaf())
            return;
        const double SPAN  = (horizontal ? to.w : to.h) - gap;
        const double LOW = horizontal ? a->least.x : a->least.y, HIGH = SPAN - (horizontal ? b->least.x : b->least.y);
        const double FIRST = LOW <= HIGH ? std::clamp(std::round(SPAN * ratio), LOW, HIGH) : std::round(SPAN * ratio);
        if (horizontal) {
            a->layout({to.x, to.y, FIRST, to.h}, gap);
            b->layout({to.x + FIRST + gap, to.y, SPAN - FIRST, to.h}, gap);
        } else {
            a->layout({to.x, to.y, to.w, FIRST}, gap);
            b->layout({to.x, to.y + FIRST + gap, to.w, SPAN - FIRST}, gap);
        }
    }
};

using PNode = std::shared_ptr<SNode>;

struct SGroup {
    int                 id = 0;
    PNode               root;
    CBox                box;
    std::optional<CBox> restore; // set while maximized
    PHLWINDOWREF        active; // last member in focus, named in the titlebar
    int                 minimized = 0; // counts up, so the last one minimized is the highest
};

using PGroup = std::shared_ptr<SGroup>;

// Damped spring, integrated in small steps so a long frame can't blow it up.
struct SSpring {
    double x = 0, v = 0, goal = 0;

    bool   step(double dt, double omega, double zeta) {
        if (std::abs(goal - x) < 0.002 && std::abs(v) < 0.02) {
            x = goal;
            v = 0;
            return false;
        }
        for (double left = std::min(dt, 0.05); left > 0; left -= 0.002) {
            const double H = std::min(left, 0.002);
            v += (omega * omega * (goal - x) - 2 * zeta * omega * v) * H;
            x += v * H;
        }
        return true;
    }
};
