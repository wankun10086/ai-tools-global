#pragma once
#include "../Model.h"
#include <algorithm>
#include <cmath>

namespace df {
struct Motion {
    float centerX = .5f, centerY = .5f, width = 1.f, height = 1.f, zoom = 1.f;
    float cursorX = -1.f, cursorY = -1.f;
    float clickX = 0.f, clickY = 0.f, clickAge = 1.f;
    int button = 0;
};

// Cache zoom intervals, sparse pan targets and path breaks. All rendering is indexed by session time, so
// seeking backwards or rendering at a different frame rate gives the same view.
class MotionTrack {
    static constexpr int64_t lead = 100'000, rise = 420'000, hold = 2'000'000, fall = 600'000;
    static constexpr int64_t ripple = 320'000;
    static constexpr float safe = .30f; // Half of the central 60% of the visible area.
    struct Run { int64_t begin, last; float startLevel; };
    struct Path { size_t first, last; };
    struct Focus { float x, y, vx = 0, vy = 0; };
    struct Pan {
        int64_t begin;
        Focus from;
        float x, y;

        // Exact critically damped spring. Preserve velocity when changing
        // direction, with no frame-by-frame integration or dependence on FPS.
        Focus at(int64_t us) const {
            constexpr float omega = 24.f;
            const float dt = float(us-begin)*.000001f;
            if (dt >= .6f) return {x,y};
            const float decay = std::exp(-omega*dt);
            const float dx = from.x-x, dy = from.y-y;
            const float ax = from.vx+omega*dx, ay = from.vy+omega*dy;
            return {x+(dx+ax*dt)*decay, y+(dy+ay*dt)*decay,
                    (from.vx-omega*ax*dt)*decay, (from.vy-omega*ay*dt)*decay};
        }
    };
    std::vector<Run> runs_;
    std::vector<Path> paths_;
    std::vector<Pan> pans_;
    float spanX_ = 1.f, spanY_ = 1.f, maxZoom_ = 1.f;
    const Pointer* data_ = nullptr;
    size_t count_ = 0;
    Pointer last_{0, 0.f, 0.f, -1};
    bool active_ = false;

    static float ease(float t) {
        t = std::clamp(t, 0.f, 1.f);
        return t*t*(3.f - 2.f*t);
    }
    static float level(const Run& run, int64_t us) {
        const float in = ease(float(us - run.begin) / rise);
        const float out = ease(float(us - run.last - hold) / fall);
        return (run.startLevel + (1.f-run.startLevel)*in) * (1.f-out);
    }
    static bool visible(const Pointer& p) {
        return p.buttons >= 0 && p.x >= 0.f && p.x <= 1.f && p.y >= 0.f && p.y <= 1.f;
    }
    using It = std::vector<Pointer>::const_iterator;
    static It after(It first, It end, int64_t t) {
        return std::upper_bound(first, end, t,
            [](int64_t time, const Pointer& p) { return time < p.us; });
    }
    // Interpolate only within a continuous visible segment. No extrapolation
    // across a pause, a hidden interval, or a long stationary period.
    static Pointer position(It first, It end, int64_t t) {
        const auto next = after(first, end, t);
        if (next == first) return {t, 0.f, 0.f, -1};
        auto p = *(next - 1);
        if (next != end && visible(p) && visible(*next) && next->us - p.us < 100'000) {
            const float k = float(t - p.us) / float(next->us - p.us);
            p.x += (next->x - p.x)*k;
            p.y += (next->y - p.y)*k;
        }
        return p;
    }
    void aim(const Pointer& p, int64_t begin, bool reframe) {
        if (pans_.empty()) {
            pans_.push_back({begin,{p.x,p.y},p.x,p.y});
            return;
        }
        const auto& prev = pans_.back();
        // Keep each axis still while the action stays inside the safe area.
        // A second click within the same shot only extends its duration.
        const float x = reframe || std::abs(p.x-prev.x) > safe*spanX_ ? p.x : prev.x;
        const float y = reframe || std::abs(p.y-prev.y) > safe*spanY_ ? p.y : prev.y;
        if (x == prev.x && y == prev.y) return;
        begin = (std::max)(prev.begin,begin);
        pans_.push_back({begin,prev.at(begin),x,y});
    }
    void index(const std::vector<Pointer>& events, float spanX, float spanY, float maxZoom) {
        // The session's event list is sorted, append-only, and immutable during export.
        if (events.data() != data_ || events.size() < count_ || spanX != spanX_ ||
            spanY != spanY_ || maxZoom != maxZoom_ ||
            (count_ && (events[count_-1].us != last_.us || events[count_-1].buttons != last_.buttons ||
                        events[count_-1].x != last_.x || events[count_-1].y != last_.y))) {
            runs_.clear();
            paths_.clear();
            pans_.clear();
            spanX_ = spanX;
            spanY_ = spanY;
            maxZoom_ = maxZoom;
            active_ = false;
            count_ = 0;
            data_ = events.data();
        }
        for (; count_ < events.size(); ++count_) {
            const auto& p = events[count_];
            if (!visible(p)) {
                if (count_ && visible(last_)) {
                    // Stop the spring on the last visible path. Do not read
                    // hidden coordinates or predict through a private region.
                    auto focus = pans_.back().at(p.us);
                    if (paths_.size() == 1 || p.us-events[paths_.back().first].us >= 300'000) {
                        // The previous frame may have used the safety clamp
                        // before the spring caught up with a quick movement.
                        const float z = runs_.empty() ? 1.f : 1.f+(maxZoom-1.f)*level(runs_.back(),p.us);
                        const float pad = safe*maxZoom/z;
                        focus.x = std::clamp(focus.x,last_.x-pad*spanX,last_.x+pad*spanX);
                        focus.y = std::clamp(focus.y,last_.y-pad*spanY,last_.y+pad*spanY);
                    }
                    pans_.push_back({p.us,{focus.x,focus.y},focus.x,focus.y});
                }
                active_ = false;
            } else {
                if (count_ == 0 || !visible(last_)) paths_.push_back({count_,count_});
                paths_.back().last = count_;
                if (active_ && p.us - runs_.back().last > hold) active_ = false;
                const bool newShot = maxZoom > 1.f && p.buttons > 0 && !active_;
                int64_t start = p.us;
                if (newShot) {
                    const size_t first = paths_.back().first;
                    start = (std::max)(p.us-lead,first ? events[first].us : int64_t{0});
                    runs_.push_back({start, p.us, runs_.empty() ? 0.f : level(runs_.back(),start)});
                    active_ = true;
                }
                aim(p,start,newShot);
                if (active_ && (p.buttons > 0 || p.x != last_.x || p.y != last_.y))
                    runs_.back().last = p.us;
            }
            last_ = p;
        }
    }
public:
    Motion sample(const std::vector<Pointer>& events, int64_t us, const Style& style,
                  float sourceAspect, float targetAspect) {
        const bool zooming = style.zoom && !(style.portrait && style.fill);
        const float maxZoom = zooming ? std::clamp(style.zoomScale,1.f,2.f) : 1.f;
        const float baseWidth = style.fill ? (std::min)(1.f,targetAspect/sourceAspect) : 1.f;
        const float baseHeight = style.fill ? (std::min)(1.f,sourceAspect/targetAspect) : 1.f;
        index(events,baseWidth/maxZoom,baseHeight/maxZoom,maxZoom);
        Motion m;
        const auto now = after(events.begin(), events.end(), us);
        const size_t count = static_cast<size_t>(now-events.begin());
        auto path = std::lower_bound(paths_.begin(), paths_.end(), count,
            [](const Path& p, size_t offset) { return p.first < offset; });
        bool returning = false;
        if (path != paths_.begin()) {
            --path;
            const auto first = events.begin()+path->first;
            const auto end = events.begin()+path->last+1;
            const bool hidden = now > end;
            returning = path != paths_.begin() && us-first->us < 300'000;
            const auto point = position(first, end, us);
            // A short trailing filter on the arrow is independent of the camera.
            // Snap exactly onto a click so the visual hotspot matches the action.
            m.cursorX = point.x;
            m.cursorY = point.y;
            for (int i = 1; i <= 3; ++i) {
                auto past = position(first, end, us - i * 8'000);
                if (!visible(past)) break;
                m.cursorX += (past.x - m.cursorX) / float(i+1);
                m.cursorY += (past.y - m.cursorY) / float(i+1);
            }
            if (hidden) {
                // Hold at the last safe location. A hidden point carries no
                // coordinates and must never steer the camera or draw a ring.
                m.cursorX = m.cursorY = -1.f;
            }
            for (auto it = now; !hidden && it != first;) {
                const auto& e = *--it;
                if (us - e.us >= ripple || !visible(e)) break;
                if (e.buttons > 0) {
                    m.button = e.buttons;
                    m.clickAge = float(us-e.us) / ripple;
                    m.clickX = e.x;
                    m.clickY = e.y;
                    const float snap = ease(float(us-e.us) / 36'000.f);
                    m.cursorX = e.x + (m.cursorX-e.x)*snap;
                    m.cursorY = e.y + (m.cursorY-e.y)*snap;
                    break;
                }
            }
        }
        auto run = std::upper_bound(runs_.begin(), runs_.end(), us,
            [](int64_t t, const Run& r) { return t < r.begin; });
        if (run != runs_.begin()) m.zoom += (maxZoom-1.f)*level(*--run,us);
        m.width = baseWidth/m.zoom;
        m.height = baseHeight/m.zoom;
        auto pan = std::upper_bound(pans_.begin(), pans_.end(), us,
            [](int64_t t, const Pan& p) { return t < p.begin; });
        const auto focus = pan == pans_.begin() ? Focus{.5f,.5f} : (--pan)->at(us);
        auto axis = [returning](float center, float cursor, float span) {
            if (cursor >= 0.f && !returning)
                center = std::clamp(center, cursor-safe*span, cursor+safe*span);
            return std::clamp(center, .5f*span, 1.f-.5f*span);
        };
        m.centerX = axis(focus.x, m.cursorX, m.width);
        m.centerY = axis(focus.y, m.cursorY, m.height);
        // A distant re-entry must not teleport the viewport or draw a trail
        // across the hidden gap. Reveal the new cursor once it is in frame.
        if (returning && (std::abs(m.centerX-m.cursorX) > .5f*m.width ||
                          std::abs(m.centerY-m.cursorY) > .5f*m.height)) {
            m.cursorX = m.cursorY = -1.f;
            m.button = 0;
        }
        return m;
    }
};

inline Motion motionAt(const std::vector<Pointer>& events, int64_t us, const Style& style,
                       float sourceAspect, float targetAspect) {
    return MotionTrack{}.sample(events, us, style, sourceAspect, targetAspect);
}
}
