#pragma once
#include "Session.h"

namespace df {
// Feed WGC updates in FIFO order. The screen compositor and our 60/30 Hz
// output clock are independent. A fixed poll once per output slot can lose
// a perfectly good frame when two screen updates straddle the same poll.
struct FrameClock {
    static void accept(Session& session,Renderer& renderer,ComPtr<ID3D11Texture2D>& safe,
                       ID3D11Texture2D* raw,int64_t timestampUs) {
        const auto period=1000000/session.fps;
        auto next=session.timeAt(session.frames);
        if(safe && timestampUs < next-period*3/4) return; // higher refresh rate
        if(timestampUs-next>1500000) throw std::runtime_error("Encoder fell behind. Try 30 fps.");
        // Fill genuine gaps from the old protected image, before reusing the
        // render target. Never repeat a newly arrived image into earlier slots.
        while(safe && timestampUs>next+period*9/10) {
            session.append(safe.Get());
            next=session.timeAt(session.frames);
        }
        safe=renderer.protect(raw,session.masks,session.width,session.height);
        session.append(safe.Get());
    }
    static void idle(Session& session,ID3D11Texture2D* safe,int64_t elapsed,bool finish=false) {
        if(!safe) return;
        if(elapsed-session.timeAt(session.frames)>1500000)
            throw std::runtime_error("Encoder fell behind. Try 30 fps.");
        const int64_t grace=finish?0:2000000/session.fps;
        while(session.timeAt(session.frames)+grace<elapsed) session.append(safe);
    }
};
}
