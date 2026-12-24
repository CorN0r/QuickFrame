#pragma once

#include "core.hpp"
#include <wincodec.h>

namespace qf {
class GifEncoder {
public:
    bool open(const fs::path& file);
    bool add(const Image& image, uint64_t delayCentiseconds);
    bool finish();

private:
    bool frame(const Image& image, uint16_t delayCentiseconds);
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory_;
    Microsoft::WRL::ComPtr<IWICStream> stream_;
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder_;
};

bool publishGif(const fs::path& temporary, const fs::path& destination);
}
