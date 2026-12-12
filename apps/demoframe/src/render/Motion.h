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

// Cache zoom intervals and path breaks. All rendering is indexed by session time, so
// seeking backwards or rendering at a different frame rate gives the same view.
class MotionTrack {
    static constexpr int64_t hold = 2'000'000, rise = 320'000, fall = 450'000;
    struct Run { int64_t begin, last; float startLevel; };
    struct Path { size_t first, last; };
    std::vector<Run> runs_;
    std::vector<Path> paths_;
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
    void index(const std::vector<Pointer>& events) {
        // The session's event list is sorted, append-only, and immutable during export.
        if (events.data() != data_ || events.size() < count_ ||
            (count_ && (events[count_-1].us != last_.us || events[count_-1].buttons != last_.buttons ||
                        events[count_-1].x != last_.x || events[count_-1].y != last_.y))) {
            runs_.clear();
            paths_.clear();
            active_ = false;
            count_ = 0;
            data_ = events.data();
        }
        for (; count_ < events.size(); ++count_) {
            const auto& p = events[count_];
            if (!visible(p)) {
                active_ = false;
            } else {
                if (count_ == 0 || !visible(last_)) paths_.push_back({count_,count_});
                paths_.back().last = count_;
                if (active_ && p.us - runs_.back().last > hold) active_ = false;
                if (p.buttons > 0 && !active_) {
                    runs_.push_back({p.us, p.us, runs_.empty() ? 0.f : level(runs_.back(),p.us)});
                    active_ = true;
                }
                if (active_ && (p.buttons > 0 || p.x != last_.x || p.y != last_.y))
                    runs_.back().last = p.us;
            }
            last_ = p;
        }
    }
public:
    Motion sample(const std::vector<Pointer>& events, int64_t us, const Style& style,
                  float sourceAspect, float targetAspect) {
        index(events);
        Motion m;
        const auto now = after(events.begin(), events.end(), us);
        const size_t count = static_cast<size_t>(now-events.begin());
        auto path = std::lower_bound(paths_.begin(), paths_.end(), count,
            [](const Path& p, size_t offset) { return p.first < offset; });
        float focusX = .5f, focusY = .5f;
        if (path != paths_.begin()) {
            --path;
            const auto first = events.begin()+path->first;
            const auto end = events.begin()+path->last+1;
            const bool hidden = now > end;
            const auto point = position(first, end, us);
            // Short trailing filter for the arrow, longer for the camera.
            // Snap exactly onto a click so the visual hotspot matches the action.
            m.cursorX = point.x;
            m.cursorY = point.y;
            focusX = point.x;
            focusY = point.y;
            for (int i = 1; i <= 6; ++i) {
                auto past = position(first, end, us - i * 32'000);
                if (!visible(past)) break;
                focusX += (past.x-focusX) / float(i+1);
                focusY += (past.y-focusY) / float(i+1);
            }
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
                if (us - e.us >= 420'000 || !visible(e)) break;
                if (e.buttons > 0) {
                    m.button = e.buttons;
                    m.clickAge = float(us-e.us) / 420'000.f;
                    m.clickX = e.x;
                    m.clickY = e.y;
                    const float snap = ease(float(us-e.us) / 36'000.f);
                    m.cursorX = e.x + (m.cursorX-e.x)*snap;
                    m.cursorY = e.y + (m.cursorY-e.y)*snap;
                    break;
                }
            }
            auto run = std::upper_bound(runs_.begin(), runs_.end(), us,
                [](int64_t t, const Run& r) { return t < r.begin; });
            if (style.zoom && run != runs_.begin()) {
                --run;
                m.zoom += (std::clamp(style.zoomScale, 1.f, 2.f)-1.f)*level(*run,us);
            }
        }
        m.width = m.height = 1.f/m.zoom;
        if (style.fill) {
            m.width *= (std::min)(1.f, targetAspect/sourceAspect);
            m.height *= (std::min)(1.f, sourceAspect/targetAspect);
        }
        auto axis = [](float focus, float cursor, float span) {
            // Keep the cursor inside the central 76% on a fast cross-screen move.
            if (cursor >= 0.f)
                focus = std::clamp(focus, cursor - .38f*span, cursor + .38f*span);
            return std::clamp(focus, .5f*span, 1.f-.5f*span);
        };
        m.centerX = axis(focusX, m.cursorX, m.width);
        m.centerY = axis(focusY, m.cursorY, m.height);
        return m;
    }
};

inline Motion motionAt(const std::vector<Pointer>& events, int64_t us, const Style& style,
                       float sourceAspect, float targetAspect) {
    return MotionTrack{}.sample(events, us, style, sourceAspect, targetAspect);
}
}
