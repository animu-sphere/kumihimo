#include <kumihimo/snapshot/snapshot_bundle.hpp>
#include <iostream>

int main() {
    // The installed tooling library: a PNG round trip of one pixel.
    kumihimo::CapturedImage image;
    image.extent = {1, 1};
    image.pixels = {12, 34, 56, 255};
    const auto png = kumihimo::encode_png(image);
    if (!png) return 1;
    const auto decoded = kumihimo::decode_png(*png.value);
    if (!decoded || *decoded.value != image) return 2;
    std::cout << "Installed tools consumer: PNG round trip.\n";
    return 0;
}
