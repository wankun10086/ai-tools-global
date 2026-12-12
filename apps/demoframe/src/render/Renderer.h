#pragma once
#include "../Model.h"
#include <memory>

namespace df {

// Use on the owner thread of the immediate D3D11 context. Consume or copy
// the result before calling the same method again (targets are pooled).
class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void init(ID3D11Device*);
    Microsoft::WRL::ComPtr<ID3D11Texture2D> protect(
        ID3D11Texture2D* source, const std::vector<Mask>& masks, int width, int height);
    Microsoft::WRL::ComPtr<ID3D11Texture2D> compose(
        ID3D11Texture2D* safe, const std::vector<Pointer>& events,
        int64_t us, const Style& style, int width, int height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
