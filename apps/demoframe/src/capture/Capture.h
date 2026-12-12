#pragma once

#include "../Model.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace df {

std::vector<Source> sources(HWND exclude);

// All methods run on the thread owning the D3D11 immediate context.
class Capture {
public:
    Capture();
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    void start(ID3D11Device* device, const Source& source);
    // Preserve the original capture item and geometry, discard all queued frames.
    void restart();
    bool validate();
    void stop();
    // Independent of the WGC pool, reused on the next poll. Protect or copy
    // the returned pixels on this thread before requesting another frame.
    // A false result with a nonempty problem() requires a new capture session.
    bool poll(Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture, int64_t& qpcUs, bool latest=true);
    std::wstring problem() const;
    int width() const;
    int height() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

class Mouse {
public:
    Mouse() = default;
    ~Mouse();
    Mouse(const Mouse&) = delete;
    Mouse& operator=(const Mouse&) = delete;

    void start(HWND receiver);
    void stop();
    int onInput(LPARAM lp);
    Pointer sampleAt(const Source&, const std::vector<Mask>&, int64_t us, int buttons, POINT pt) const;
    Pointer sample(const Source& source, const std::vector<Mask>& masks,
                   int64_t us, int buttons = 0) const;

private:
    bool active_ = false;
};

} // namespace df
